#pragma once
// Native eight-layer Combinator. Each layer owns an independent engine
// instance from a preallocated pool (created on the message thread, published
// to the audio thread through an atomic pointer so the realtime path never
// locks or frees). Layers get key/velocity zones, gain, pan, transpose, a
// resonant filter and reverb/delay sends; eight macros modulate layer or
// master targets; an A/B morph crossfades captured snapshots; the arpeggiator
// runs inside the audio engine.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

#include "../Dsp.h"
#include "../Engine.h"
#include "../Json.h"

namespace ss {

class CombinatorEngine : public Engine {
  public:
    enum class MacroTarget {
        none, gain, pan, tune, cutoff, resonance,
        reverbSend, delaySend, masterReverb, masterDelay, drive, masterGain
    };

    CombinatorEngine() = default;
    ~CombinatorEngine() override = default;

    const char* getName() const override { return "Combinator 8-Layer"; }

    // The plugin supplies the engine factory (the combinator cannot include
    // every engine that it can host).
    void setEngineFactory(EngineFactoryFn factory) { factory_ = factory; }

    void prepare(const EngineContext& ctx) override {
        Engine::prepare(ctx);
        engineContext = ctx;

        const int block = std::max(32, ctx.maxBlockSize);
        scratch.setSize(2, block);
        reverbSend.setSize(2, block);
        delaySend.setSize(2, block);

        const ProcessSpec spec{ctx.sampleRate, static_cast<std::uint32_t>(block), 2};
        for (auto& rt : runtime) {
            if (auto* eng = rt.active.load()) eng->prepare(ctx);
            rt.filter.prepare(spec);
            rt.filter.reset();
            rt.ladder.prepare(spec);
            rt.ladder.setMode(LadderFilter::Mode::lpf24);
            rt.ladder.reset();
            rt.combL.prepare(spec);
            rt.combR.prepare(spec);
            rt.combL.setMaximumDelayInSamples(8192);
            rt.combR.setMaximumDelayInSamples(8192);
            rt.combL.reset();
            rt.combR.reset();
            rt.combFbL = rt.combFbR = 0.0f;
            rt.uniL.prepare(spec);
            rt.uniR.prepare(spec);
            rt.uniL.setMaximumDelayInSamples(4096);
            rt.uniR.setMaximumDelayInSamples(4096);
            rt.uniL.reset();
            rt.uniR.reset();
            rt.uniPhase = 0.0f;
            for (auto& f : rt.formants) {
                f.prepare(spec);
                f.reset();
            }
            rt.notchX1L = rt.notchX2L = rt.notchY1L = rt.notchY2L = 0.0f;
            rt.notchX1R = rt.notchX2R = rt.notchY1R = rt.notchY2R = 0.0f;
            rt.notchLastCut = rt.notchLastRes = -1.0f;
            rt.filterType = -1;
        }

        reverb.setSampleRate(ctx.sampleRate);
        reverb.reset();
        delayL.setMaximumDelayInSamples(static_cast<int>(ctx.sampleRate * 2.0));
        delayR.setMaximumDelayInSamples(static_cast<int>(ctx.sampleRate * 2.0));
        delayL.prepare(spec);
        delayR.prepare(spec);
        delayL.reset();
        delayR.reset();
        delayLpL = delayLpR = 0.0f;
        lastMasterGain = -1.0f;
        lastRevWet = -1.0f;

        prepared = true;
        reset();
    }

    void releaseResources() override {
        for (auto& rt : runtime)
            for (auto& engine : rt.pool)
                if (engine) engine->releaseResources();
        reverb.reset();
        delayL.reset();
        delayR.reset();
    }

    void reset() override {
        for (auto& rt : runtime) {
            if (auto* eng = rt.active.load()) eng->reset();
            rt.filter.reset();
        }
        heldNotes.clear();
        physicalNotes.clear();
        arpNoteScratch.clear();
        heldNotes.reserve(128);
        physicalNotes.reserve(128);
        arpNoteScratch.reserve(128);
        arpStep = 0;
        arpCurrentNote = -1;
        arpGateRemaining = 0;
        arpPhase = 0.0;
        arpAlternate = false;
        arpWasRunning = false;
        lastMasterGain = -1.0f;
        lastRevWet = -1.0f;
        for (auto& rt : runtime) rt.smoothInit = false;
    }

    String getStatus() const override {
        int loaded = 0;
        for (const auto& rt : runtime)
            if (rt.active.load() != nullptr) ++loaded;
        return "Combinator: " + String(loaded) + "/8 layer engines loaded";
    }

    // ------------------------------------------------------------ state ----
    void setStateFromJson(const String& json) {
        const JsonValue parsed = JsonValue::parse(json.str());
        if (!parsed.isObject()) return;

        auto next = std::make_shared<State>();

        auto readLayer = [](const JsonValue& v, Layer& out) {
            out.enabled = v.boolOr("enabled", out.enabled);
            out.mute = v.boolOr("mute", out.mute);
            out.solo = v.boolOr("solo", out.solo);
            out.engineIndex = v.intOr("engineIndex", out.engineIndex);
            out.program = v.intOr("program", out.program);
            out.gain = clampValue(0.0f, 1.5f, v.floatOr("gain", out.gain));
            out.pan = clampValue(-1.0f, 1.0f, v.floatOr("pan", out.pan));
            out.transpose = clampValue(-48, 48, v.intOr("transpose", out.transpose));
            out.lowKey = clampValue(0, 127, v.intOr("lowKey", out.lowKey));
            out.highKey = clampValue(0, 127, v.intOr("highKey", out.highKey));
            out.lowVel = clampValue(1, 127, v.intOr("lowVel", out.lowVel));
            out.highVel = clampValue(1, 127, v.intOr("highVel", out.highVel));
            out.cutoff = clampValue(20.0f, 20000.0f, v.floatOr("cutoff", out.cutoff));
            out.resonance = clampValue(0.1f, 20.0f, v.floatOr("resonance", out.resonance));
            out.reverbSend = clamp01(v.floatOr("reverbSend", out.reverbSend));
            out.delaySend = clamp01(v.floatOr("delaySend", out.delaySend));
            out.filterEnabled = v.boolOr("filterEnabled", out.filterEnabled);
            {
                const String ft = String(v.stringOr("filterType")).toLowerCase();
                if (ft == "lowpass") out.filterType = 0;
                else if (ft == "highpass") out.filterType = 1;
                else if (ft == "bandpass") out.filterType = 2;
                else if (ft == "notch") out.filterType = 3;
                else if (ft == "ladder") out.filterType = 4;
                else if (ft == "svf") out.filterType = 5;
                else if (ft == "comb") out.filterType = 6;
                else if (ft == "formant") out.filterType = 7;
                else out.filterType = v.intOr("filterType", out.filterType);
            }
            out.filterDrive = clamp01(v.floatOr("filterDrive", out.filterDrive));
            out.formantMorph = clampValue(0.0f, 4.0f, v.floatOr("formantMorph", out.formantMorph));
            out.formantMix = clamp01(v.floatOr("formantMix", out.formantMix));
            const JsonValue& unison = v.get("unison");
            if (unison.isObject()) {
                out.unisonEnabled = unison.boolOr("enabled", out.unisonEnabled);
                out.unisonVoices = clampValue(1, 8, unison.intOr("voices", out.unisonVoices));
                out.unisonDetune = clamp01(unison.floatOr("detune", out.unisonDetune));
                out.unisonSpread = clamp01(unison.floatOr("spread", out.unisonSpread));
                out.unisonBlend = clamp01(unison.floatOr("blend", out.unisonBlend));
            }
        };

        const JsonValue& channels = parsed.get("channels");
        if (channels.isArray()) {
            for (int i = 0; i < std::min(8, static_cast<int>(channels.size())); ++i)
                readLayer(channels[static_cast<std::size_t>(i)], next->layers[static_cast<std::size_t>(i)]);
        }

        const JsonValue& macros = parsed.get("macros");
        if (macros.isArray()) {
            for (int i = 0; i < std::min(8, static_cast<int>(macros.size())); ++i) {
                const JsonValue& mv = macros[static_cast<std::size_t>(i)];
                auto& macro = next->macros[static_cast<std::size_t>(i)];
                macro.value = clamp01(mv.floatOr("value", 0.0f));
                const JsonValue& assignments = mv.get("assignments");
                if (assignments.isArray()) {
                    for (int a = 0; a < std::min(4, static_cast<int>(assignments.size())); ++a) {
                        const JsonValue& av = assignments[static_cast<std::size_t>(a)];
                        auto& dst = macro.assignments[static_cast<std::size_t>(a)];
                        dst.enabled = av.boolOr("enabled", false);
                        dst.target = parseTarget(String(av.stringOr("target")));
                        dst.layer = av.intOr("layer", -1);
                        dst.min = av.floatOr("min", 0.0f);
                        dst.max = av.floatOr("max", 1.0f);
                    }
                }
            }
        }

        const JsonValue& morphValue = parsed.get("morph");
        if (morphValue.isObject()) {
            next->morph.enabled = morphValue.boolOr("enabled", false);
            next->morph.amount = clamp01(morphValue.floatOr("amount", 0.0f));
            const JsonValue& a = morphValue.get("a");
            if (a.isArray()) {
                next->morph.hasA = a.size() > 0;
                for (int i = 0; i < std::min(8, static_cast<int>(a.size())); ++i)
                    readLayer(a[static_cast<std::size_t>(i)], next->morph.a[static_cast<std::size_t>(i)]);
            }
            const JsonValue& b = morphValue.get("b");
            if (b.isArray()) {
                next->morph.hasB = b.size() > 0;
                for (int i = 0; i < std::min(8, static_cast<int>(b.size())); ++i)
                    readLayer(b[static_cast<std::size_t>(i)], next->morph.b[static_cast<std::size_t>(i)]);
            }
        }

        const JsonValue& arpValue = parsed.get("arp");
        if (arpValue.isObject()) {
            next->arp.enabled = arpValue.boolOr("enabled", false);
            next->arp.bpm = clampValue(30.0f, 300.0f, arpValue.floatOr("bpm", 110.0f));
            next->arp.rate = clampValue(1, 16, arpValue.intOr("rate", 4));
            next->arp.pattern = clampValue(0, 6, arpValue.intOr("pattern", 0));
            next->arp.octaves = clampValue(1, 4, arpValue.intOr("octaves", 1));
            next->arp.gate = clampValue(0.05f, 1.0f, arpValue.floatOr("gate", 0.6f));
            next->arp.latch = arpValue.boolOr("latch", false);
            next->arp.swing = clampValue(0.0f, 0.75f, arpValue.floatOr("swing", 0.0f));
            const JsonValue& phrase = arpValue.get("phrase");
            if (phrase.isArray()) {
                for (int i = 0; i < std::min(16, static_cast<int>(phrase.size())); ++i)
                    next->arp.phrase[static_cast<std::size_t>(i)] =
                        clampValue(-128, 127, phrase[static_cast<std::size_t>(i)].toInt());
            }
            next->arp.scaleLock = arpValue.boolOr("scaleLock", next->arp.scaleLock);
            next->arp.scaleRoot = clampValue(0, 11, arpValue.intOr("scaleRoot", next->arp.scaleRoot));
            {
                const String sm = String(arpValue.stringOr("scaleMode")).toLowerCase();
                if (sm == "major") next->arp.scaleMode = 0;
                else if (sm == "minor") next->arp.scaleMode = 1;
                else if (sm == "dorian") next->arp.scaleMode = 2;
                else if (sm == "mixolydian") next->arp.scaleMode = 3;
                else if (sm == "pentatonic") next->arp.scaleMode = 4;
            }
            next->arp.chordHold = arpValue.boolOr("chordHold", next->arp.chordHold);
            next->arp.strumMs = clampValue(0.0f, 120.0f, arpValue.floatOr("strumMs", next->arp.strumMs));
            next->arp.humanizeMs = clampValue(0.0f, 60.0f, arpValue.floatOr("humanizeMs", next->arp.humanizeMs));
            next->arp.humanizeVel = clampValue(0.0f, 0.5f, arpValue.floatOr("humanizeVel", next->arp.humanizeVel));
            next->arp.ratchet = clampValue(1, 4, arpValue.intOr("ratchet", next->arp.ratchet));
            next->arp.euclideanSteps = clampValue(1, 32, arpValue.intOr("euclideanSteps", next->arp.euclideanSteps));
            next->arp.euclideanHits = clampValue(0, 32, arpValue.intOr("euclideanHits", next->arp.euclideanHits));
            next->arp.euclideanRotate = clampValue(0, 31, arpValue.intOr("euclideanRotate", next->arp.euclideanRotate));
        }

        next->masterReverb = clamp01(parsed.floatOr("masterReverb", next->masterReverb));
        next->masterDelay = clamp01(parsed.floatOr("masterDelay", next->masterDelay));
        next->delayTime = clampValue(0.02f, 1.5f, parsed.floatOr("delayTime", next->delayTime));
        next->delayFeedback = clampValue(0.0f, 0.85f, parsed.floatOr("delayFeedback", next->delayFeedback));
        next->drive = clamp01(parsed.floatOr("drive", next->drive));
        next->masterGain = clampValue(0.0f, 1.5f, parsed.floatOr("masterGain", next->masterGain));

        rebuildRuntime(*next);
        publishState(*next);
    }

    String getStateAsJson() const {
        const State& s = currentState();
        auto layerToJson = [](const Layer& l) {
            JsonValue d = JsonValue::makeObject();
            d.set("enabled", JsonValue(l.enabled));
            d.set("mute", JsonValue(l.mute));
            d.set("solo", JsonValue(l.solo));
            d.set("engineIndex", JsonValue(l.engineIndex));
            d.set("program", JsonValue(l.program));
            d.set("gain", JsonValue(l.gain));
            d.set("pan", JsonValue(l.pan));
            d.set("transpose", JsonValue(l.transpose));
            d.set("lowKey", JsonValue(l.lowKey));
            d.set("highKey", JsonValue(l.highKey));
            d.set("lowVel", JsonValue(l.lowVel));
            d.set("highVel", JsonValue(l.highVel));
            d.set("cutoff", JsonValue(l.cutoff));
            d.set("resonance", JsonValue(l.resonance));
            d.set("reverbSend", JsonValue(l.reverbSend));
            d.set("delaySend", JsonValue(l.delaySend));
            d.set("filterEnabled", JsonValue(l.filterEnabled));
            static const char* filterNames[] = {"lowpass", "highpass", "bandpass", "notch",
                                                "ladder", "svf", "comb", "formant"};
            d.set("filterType", JsonValue(String(filterNames[clampValue(0, 7, l.filterType)])));
            d.set("filterDrive", JsonValue(l.filterDrive));
            d.set("formantMorph", JsonValue(l.formantMorph));
            d.set("formantMix", JsonValue(l.formantMix));
            JsonValue un = JsonValue::makeObject();
            un.set("enabled", JsonValue(l.unisonEnabled));
            un.set("voices", JsonValue(l.unisonVoices));
            un.set("detune", JsonValue(l.unisonDetune));
            un.set("spread", JsonValue(l.unisonSpread));
            un.set("blend", JsonValue(l.unisonBlend));
            d.set("unison", std::move(un));
            return d;
        };

        JsonValue root = JsonValue::makeObject();
        JsonValue channels = JsonValue::makeArray();
        for (const auto& l : s.layers) channels.add(layerToJson(l));
        root.set("channels", std::move(channels));

        JsonValue macros = JsonValue::makeArray();
        for (const auto& m : s.macros) {
            JsonValue md = JsonValue::makeObject();
            md.set("value", JsonValue(m.value));
            JsonValue assigns = JsonValue::makeArray();
            for (const auto& a : m.assignments) {
                JsonValue ad = JsonValue::makeObject();
                ad.set("enabled", JsonValue(a.enabled));
                const char* tname = "none";
                switch (a.target) {
                    case MacroTarget::gain: tname = "gain"; break;
                    case MacroTarget::pan: tname = "pan"; break;
                    case MacroTarget::tune: tname = "tune"; break;
                    case MacroTarget::cutoff: tname = "cutoff"; break;
                    case MacroTarget::resonance: tname = "resonance"; break;
                    case MacroTarget::reverbSend: tname = "reverbSend"; break;
                    case MacroTarget::delaySend: tname = "delaySend"; break;
                    case MacroTarget::masterReverb: tname = "masterReverb"; break;
                    case MacroTarget::masterDelay: tname = "masterDelay"; break;
                    case MacroTarget::drive: tname = "drive"; break;
                    case MacroTarget::masterGain: tname = "masterGain"; break;
                    default: break;
                }
                ad.set("target", JsonValue(String(tname)));
                ad.set("layer", JsonValue(a.layer));
                ad.set("min", JsonValue(a.min));
                ad.set("max", JsonValue(a.max));
                assigns.add(std::move(ad));
            }
            md.set("assignments", std::move(assigns));
            macros.add(std::move(md));
        }
        root.set("macros", std::move(macros));

        JsonValue morph = JsonValue::makeObject();
        morph.set("enabled", JsonValue(s.morph.enabled));
        morph.set("amount", JsonValue(s.morph.amount));
        JsonValue aArr = JsonValue::makeArray();
        JsonValue bArr = JsonValue::makeArray();
        for (const auto& l : s.morph.a) aArr.add(layerToJson(l));
        for (const auto& l : s.morph.b) bArr.add(layerToJson(l));
        morph.set("a", std::move(aArr));
        morph.set("b", std::move(bArr));
        root.set("morph", std::move(morph));

        JsonValue arp = JsonValue::makeObject();
        arp.set("enabled", JsonValue(s.arp.enabled));
        arp.set("bpm", JsonValue(s.arp.bpm));
        arp.set("rate", JsonValue(s.arp.rate));
        arp.set("pattern", JsonValue(s.arp.pattern));
        arp.set("octaves", JsonValue(s.arp.octaves));
        arp.set("gate", JsonValue(s.arp.gate));
        arp.set("latch", JsonValue(s.arp.latch));
        arp.set("swing", JsonValue(s.arp.swing));
        JsonValue phrase = JsonValue::makeArray();
        for (int p : s.arp.phrase) phrase.add(JsonValue(p));
        arp.set("phrase", std::move(phrase));
        arp.set("scaleLock", JsonValue(s.arp.scaleLock));
        arp.set("scaleRoot", JsonValue(s.arp.scaleRoot));
        static const char* scaleModes[] = {"major", "minor", "dorian", "mixolydian", "pentatonic"};
        arp.set("scaleMode", JsonValue(String(scaleModes[clampValue(0, 4, s.arp.scaleMode)])));
        arp.set("chordHold", JsonValue(s.arp.chordHold));
        arp.set("strumMs", JsonValue(s.arp.strumMs));
        arp.set("humanizeMs", JsonValue(s.arp.humanizeMs));
        arp.set("humanizeVel", JsonValue(s.arp.humanizeVel));
        arp.set("ratchet", JsonValue(s.arp.ratchet));
        arp.set("euclideanSteps", JsonValue(s.arp.euclideanSteps));
        arp.set("euclideanHits", JsonValue(s.arp.euclideanHits));
        arp.set("euclideanRotate", JsonValue(s.arp.euclideanRotate));
        root.set("arp", std::move(arp));

        root.set("masterReverb", JsonValue(s.masterReverb));
        root.set("masterDelay", JsonValue(s.masterDelay));
        root.set("delayTime", JsonValue(s.delayTime));
        root.set("delayFeedback", JsonValue(s.delayFeedback));
        root.set("drive", JsonValue(s.drive));
        root.set("masterGain", JsonValue(s.masterGain));

        return String(root.serialize());
    }

    void getState(MemoryBlock& dest) const override {
        const String json = getStateAsJson();
        dest.append(json.toRawUTF8(), json.getNumBytesAsUTF8());
    }

    void setState(const void* data, int size) override {
        if (data == nullptr || size <= 0) return;
        setStateFromJson(String::fromUTF8(static_cast<const char*>(data), size));
    }

    bool handlesJsonState() const override { return true; }

    // ---------------------------------------------------------- processing ----
    void process(AudioBuffer& buffer, MidiBuffer& midi) override {
        buffer.clear();
        const State s = currentState();
        const int n = buffer.getNumSamples();
        if (n <= 0 || buffer.getNumChannels() <= 0) return;

        if (scratch.getNumSamples() < n) scratch.setSize(2, n, false, false, true);
        if (reverbSend.getNumSamples() < n) reverbSend.setSize(2, n, false, false, true);
        if (delaySend.getNumSamples() < n) delaySend.setSize(2, n, false, false, true);

        const auto layers = buildEffectiveLayers(s);
        bool hasSolo = false;
        for (const auto& l : layers)
            if (l.enabled && !l.mute && l.solo) {
                hasSolo = true;
                break;
            }

        for (auto& m : layerMidi) m.clear();
        for (const auto& meta : midi)
            handleMessage(meta.getMessage(), s, layers, hasSolo, layerMidi);

        updateArp(n, s, layers, hasSolo, layerMidi);

        float masterReverb = s.masterReverb;
        float masterDelay = s.masterDelay;
        float drive = s.drive;
        float masterGain = s.masterGain;

        for (const auto& macro : s.macros) {
            const float t = clamp01(macro.value);
            for (const auto& a : macro.assignments) {
                if (!a.enabled) continue;
                const float value = a.min + (a.max - a.min) * t;
                switch (a.target) {
                    case MacroTarget::masterReverb: masterReverb = clamp01(value); break;
                    case MacroTarget::masterDelay: masterDelay = clamp01(value); break;
                    case MacroTarget::drive: drive = clamp01(value); break;
                    case MacroTarget::masterGain: masterGain = clampValue(0.0f, 1.5f, value); break;
                    default: break;
                }
            }
        }

        reverbSend.clear();
        delaySend.clear();

        auto* outL = buffer.getWritePointer(0);
        auto* outR = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;

        for (int i = 0; i < 8; ++i) {
            auto& rt = runtime[static_cast<std::size_t>(i)];
            Engine* eng = rt.active.load(std::memory_order_acquire);
            if (eng != rt.processEngine) {
                rt.processEngine = eng;
                rt.filter.reset();
                rt.ladder.reset();
                rt.combL.reset();
                rt.combR.reset();
                rt.combFbL = rt.combFbR = 0.0f;
                rt.uniL.reset();
                rt.uniR.reset();
                rt.uniPhase = 0.0f;
                for (auto& f : rt.formants) f.reset();
                rt.notchX1L = rt.notchX2L = rt.notchY1L = rt.notchY2L = 0.0f;
                rt.notchX1R = rt.notchX2R = rt.notchY1R = rt.notchY2R = 0.0f;
                rt.notchLastCut = rt.notchLastRes = -1.0f;
                rt.filterType = -1;
                rt.smoothInit = false;
            }
            if (!eng) continue;

            float* scratchChannels[2] = {scratch.getWritePointer(0), scratch.getWritePointer(1)};
            AudioBuffer layerBuf(scratchChannels, 2, n);
            layerBuf.clear();
            eng->process(layerBuf, layerMidi[static_cast<std::size_t>(i)]);

            const auto& l = layers[static_cast<std::size_t>(i)];
            if (l.filterEnabled) {
                const float cut = clampValue(20.0f, 20000.0f, l.cutoff);
                const float res = clampValue(0.1f, 20.0f, l.resonance);
                if (l.filterType == 4) {
                    if (rt.filterType != 4) {
                        rt.ladder.reset();
                        rt.filterType = 4;
                    }
                    rt.ladder.setMode(LadderFilter::Mode::lpf24);
                    rt.ladder.setCutoffFrequencyHz(cut);
                    rt.ladder.setResonance(clampValue(0.0f, 1.0f, res / 20.0f));
                    rt.ladder.setDrive(1.0f + clampValue(0.0f, 1.0f, l.filterDrive) * 4.0f);
                    // The ladder runs over the whole layer block, like the
                    // original juce::dsp::LadderFilter process context.
                    for (int sampleIndex = 0; sampleIndex < n; ++sampleIndex) {
                        layerBuf.setSample(0, sampleIndex, rt.ladder.processSample(0, layerBuf.getSample(0, sampleIndex)));
                        layerBuf.setSample(1, sampleIndex, rt.ladder.processSample(1, layerBuf.getSample(1, sampleIndex)));
                    }
                } else if (l.filterType == 6) {
                    if (rt.filterType != 6) {
                        rt.combL.reset();
                        rt.combR.reset();
                        rt.combFbL = rt.combFbR = 0.0f;
                        rt.filterType = 6;
                    }
                } else if (l.filterType == 3) {
                    // True biquad notch (RBJ)
                    if (std::abs(cut - rt.notchLastCut) > 0.01f || std::abs(res - rt.notchLastRes) > 0.01f) {
                        const float w0 = kTwoPi * cut / static_cast<float>(engineContext.sampleRate);
                        const float cosw = std::cos(w0);
                        const float alpha = std::sin(w0) / (2.0f * std::max(0.1f, res));
                        const float a0 = 1.0f + alpha;
                        rt.notchB0 = 1.0f / a0;
                        rt.notchB1 = -2.0f * cosw / a0;
                        rt.notchB2 = 1.0f / a0;
                        rt.notchA1 = -2.0f * cosw / a0;
                        rt.notchA2 = (1.0f - alpha) / a0;
                        rt.notchLastCut = cut;
                        rt.notchLastRes = res;
                    }
                    if (rt.filterType != 3) {
                        rt.filterType = 3;
                        rt.notchX1L = rt.notchX2L = rt.notchY1L = rt.notchY2L = 0.0f;
                        rt.notchX1R = rt.notchX2R = rt.notchY1R = rt.notchY2R = 0.0f;
                    }
                } else if (l.filterType == 7) {
                    if (rt.filterType != 7) {
                        rt.filterType = 7;
                        for (auto& f : rt.formants) f.reset();
                    }
                    static const float vowels[5][3] = {
                        {700.0f, 1220.0f, 2600.0f}, {530.0f, 1840.0f, 2480.0f},
                        {400.0f, 1990.0f, 2550.0f}, {570.0f, 840.0f, 2410.0f},
                        {440.0f, 1020.0f, 2240.0f}};
                    const float morph = clampValue(0.0f, 4.0f, l.formantMorph);
                    int vi = static_cast<int>(std::floor(morph));
                    const float frac = morph - static_cast<float>(vi);
                    vi = clampValue(0, 3, vi);
                    const float fscale = clampValue(0.5f, 2.5f, 0.5f + (cut / 20000.0f) * 2.0f);
                    const float fq = clampValue(0.5f, 20.0f, 4.0f + res * 0.4f);
                    for (int k = 0; k < 3; ++k) {
                        auto& f = rt.formants[static_cast<std::size_t>(k)];
                        f.setType(FilterType::bandPass);
                        const float freq =
                            (vowels[vi][k] + (vowels[vi + 1][k] - vowels[vi][k]) * frac) * fscale;
                        f.setCutoffFrequency(clampValue(20.0f, 20000.0f, freq));
                        f.setResonance(fq);
                    }
                } else {
                    auto type = FilterType::lowPass;
                    if (l.filterType == 1) type = FilterType::highPass;
                    else if (l.filterType == 2) type = FilterType::bandPass;
                    if (rt.filterType != l.filterType) {
                        rt.filter.reset();
                        rt.filterType = l.filterType;
                    }
                    rt.filter.setType(type);
                    rt.filter.setCutoffFrequency(cut);
                    rt.filter.setResonance(res);
                }
            }

            const bool audible = l.enabled && !l.mute && (!hasSolo || l.solo);
            const float gain = clampValue(0.0f, 1.5f, l.gain);
            const float pan = clampValue(-1.0f, 1.0f, l.pan);
            const float panL = std::cos((pan + 1.0f) * kPi * 0.25f);
            const float panR = std::sin((pan + 1.0f) * kPi * 0.25f);
            const float targetGainL = audible ? gain * panL : 0.0f;
            const float targetGainR = audible ? gain * panR : 0.0f;
            if (!rt.smoothInit) {
                rt.smoothGainL = targetGainL;
                rt.smoothGainR = targetGainR;
                rt.smoothInit = true;
            }
            const float gainSmoothCoef = 0.004f;
            const float revAmt = audible ? clamp01(l.reverbSend) : 0.0f;
            const float delAmt = audible ? clamp01(l.delaySend) : 0.0f;

            auto* srcL = layerBuf.getReadPointer(0);
            auto* srcR = layerBuf.getReadPointer(1);
            auto* revL = reverbSend.getWritePointer(0);
            auto* revR = reverbSend.getWritePointer(1);
            auto* delL = delaySend.getWritePointer(0);
            auto* delR = delaySend.getWritePointer(1);

            for (int sample = 0; sample < n; ++sample) {
                float lOut = srcL[sample];
                float rOut = srcR[sample];

                if (l.filterEnabled && l.filterType == 3) {
                    auto notch = [&](float x, float& x1, float& x2, float& y1, float& y2) {
                        const float y = rt.notchB0 * x + rt.notchB1 * x1 + rt.notchB2 * x2 -
                                        rt.notchA1 * y1 - rt.notchA2 * y2;
                        x2 = x1;
                        x1 = x;
                        y2 = y1;
                        y1 = y;
                        return y;
                    };
                    lOut = notch(lOut, rt.notchX1L, rt.notchX2L, rt.notchY1L, rt.notchY2L);
                    rOut = notch(rOut, rt.notchX1R, rt.notchX2R, rt.notchY1R, rt.notchY2R);
                } else if (l.filterEnabled && l.filterType == 7) {
                    float sumL = 0.0f, sumR = 0.0f;
                    for (auto& f : rt.formants) {
                        sumL += f.processSample(0, lOut);
                        sumR += f.processSample(1, rOut);
                    }
                    const float mix = clampValue(0.0f, 1.0f, l.formantMix);
                    lOut = lOut * (1.0f - mix) + (sumL / 3.0f) * mix;
                    rOut = rOut * (1.0f - mix) + (sumR / 3.0f) * mix;
                } else if (l.filterEnabled && l.filterType != 4 && l.filterType != 6) {
                    lOut = rt.filter.processSample(0, lOut);
                    rOut = rt.filter.processSample(1, rOut);
                } else if (l.filterEnabled && l.filterType == 6) {
                    const float hz = clampValue(20.0f, 8000.0f, l.cutoff);
                    const float delaySamp = clampValue(1.0f, 8000.0f, static_cast<float>(engineContext.sampleRate) / hz);
                    const float fb = clampValue(0.0f, 0.95f, 0.2f + clampValue(0.1f, 20.0f, l.resonance) / 22.0f);
                    const auto dl = rt.combL.popSample(0, delaySamp, true);
                    const auto dr = rt.combR.popSample(0, delaySamp, true);
                    rt.combFbL = dl;
                    rt.combFbR = dr;
                    rt.combL.pushSample(0, lOut + dl * fb);
                    rt.combR.pushSample(0, rOut + dr * fb);
                    const float wet = 0.5f + clampValue(0.0f, 1.0f, l.filterDrive) * 0.5f;
                    lOut = lOut * (1.0f - wet) + dl * wet;
                    rOut = rOut * (1.0f - wet) + dr * wet;
                }

                if (l.unisonEnabled && l.unisonVoices > 1) {
                    const int vCount = clampValue(1, 8, l.unisonVoices);
                    const float det = clampValue(0.0f, 1.0f, l.unisonDetune);
                    const float spr = clampValue(0.0f, 1.0f, l.unisonSpread);
                    const float blend = clampValue(0.0f, 1.0f, l.unisonBlend);
                    rt.uniPhase += 0.25f / std::max(1.0f, static_cast<float>(engineContext.sampleRate));
                    if (rt.uniPhase > 1.0f) rt.uniPhase -= 1.0f;
                    const float mod = std::sin(kTwoPi * rt.uniPhase);
                    const float baseD = 8.0f + det * 18.0f;
                    const float d1 = clampValue(1.0f, 2000.0f, baseD + mod * det * 6.0f);
                    const float d2 = clampValue(1.0f, 2000.0f, baseD * 1.7f - mod * det * 5.0f);
                    rt.uniL.pushSample(0, lOut);
                    rt.uniR.pushSample(0, rOut);
                    const float uL1 = rt.uniL.popSample(0, d1, true);
                    const float uR1 = rt.uniR.popSample(0, d2, true);
                    const float uL2 = rt.uniL.popSample(0, d2 * 1.3f, true);
                    const float uR2 = rt.uniR.popSample(0, d1 * 1.2f, true);
                    const float spreadL = (uL1 * (1.0f - spr * 0.5f) + uL2 * spr * 0.5f);
                    const float spreadR = (uR1 * (1.0f - spr * 0.5f) + uR2 * spr * 0.5f);
                    const float wetAmt = blend * clampValue(0.0f, 1.0f, (vCount - 1) / 7.0f);
                    lOut = lOut * (1.0f - wetAmt * 0.5f) + spreadL * wetAmt;
                    rOut = rOut * (1.0f - wetAmt * 0.5f) + spreadR * wetAmt;
                }

                rt.smoothGainL += gainSmoothCoef * (targetGainL - rt.smoothGainL);
                rt.smoothGainR += gainSmoothCoef * (targetGainR - rt.smoothGainR);
                lOut *= rt.smoothGainL;
                rOut *= rt.smoothGainR;

                if (audible) {
                    outL[sample] += lOut;
                    if (outR != nullptr) outR[sample] += rOut;
                }
                if (revAmt > 0.0f) {
                    revL[sample] += lOut * revAmt;
                    revR[sample] += rOut * revAmt;
                }
                if (delAmt > 0.0f) {
                    delL[sample] += lOut * delAmt;
                    delR[sample] += rOut * delAmt;
                }
            }
        }

        if (masterReverb > 0.001f) {
            const float wetLevel = clampValue(0.0f, 1.0f, masterReverb);
            if (std::abs(wetLevel - lastRevWet) > 0.0005f) {
                Reverb::Parameters rp;
                rp.roomSize = 0.62f;
                rp.damping = 0.42f;
                rp.wetLevel = wetLevel;
                rp.dryLevel = 0.0f;
                rp.width = 1.0f;
                rp.freezeMode = 0.0f;
                reverb.setParameters(rp);
                lastRevWet = wetLevel;
            }
            reverb.processStereo(reverbSend.getWritePointer(0), reverbSend.getWritePointer(1), n);
            for (int sample = 0; sample < n; ++sample) {
                outL[sample] += reverbSend.getReadPointer(0)[sample];
                if (outR != nullptr) outR[sample] += reverbSend.getReadPointer(1)[sample];
            }
        }

        if (masterDelay > 0.001f && s.delayTime > 0.001f) {
            const int delaySamples = clampValue(
                1, static_cast<int>(engineContext.sampleRate * 2.0) - 1,
                static_cast<int>(std::lround(s.delayTime * engineContext.sampleRate)));
            delayL.setDelay(static_cast<float>(delaySamples));
            delayR.setDelay(static_cast<float>(delaySamples));
            auto* delL = delaySend.getWritePointer(0);
            auto* delR = delaySend.getWritePointer(1);
            for (int sample = 0; sample < n; ++sample) {
                const float dl = delayL.popSample(0);
                const float dr = delayR.popSample(1);
                delayLpL += 0.18f * (dl - delayLpL);
                delayLpR += 0.18f * (dr - delayLpR);
                delayL.pushSample(0, delL[sample] + delayLpR * s.delayFeedback);
                delayR.pushSample(1, delR[sample] + delayLpL * s.delayFeedback);
                outL[sample] += delayLpL * masterDelay;
                if (outR != nullptr) outR[sample] += delayLpR * masterDelay;
            }
        }

        const float driveAmount = 1.0f + drive * 6.0f;
        if (drive > 0.001f) {
            const float norm = std::tanh(driveAmount);
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch) {
                auto* d = buffer.getWritePointer(ch);
                for (int sample = 0; sample < n; ++sample)
                    d[sample] = std::tanh(d[sample] * driveAmount) / norm;
            }
        }

        const float targetMasterGain = clampValue(0.0f, 1.5f, masterGain);
        const float startMasterGain = lastMasterGain < 0.0f ? targetMasterGain : lastMasterGain;
        buffer.applyGainRamp(0, n, startMasterGain, targetMasterGain);
        lastMasterGain = targetMasterGain;
    }

  private:
    struct Assignment {
        bool enabled = false;
        MacroTarget target = MacroTarget::none;
        int layer = -1;
        float min = 0.0f;
        float max = 1.0f;
    };

    struct Layer {
        bool enabled = false;
        bool mute = false;
        bool solo = false;
        int engineIndex = -1;
        int program = 0;
        float gain = 0.8f;
        float pan = 0.0f;
        int transpose = 0;
        int lowKey = 0;
        int highKey = 127;
        int lowVel = 1;
        int highVel = 127;
        float cutoff = 12000.0f;
        float resonance = 0.7f;
        float reverbSend = 0.0f;
        float delaySend = 0.0f;
        bool filterEnabled = false;
        int filterType = 0;
        float filterDrive = 0.0f;
        float formantMorph = 0.0f;
        float formantMix = 0.5f;
        bool unisonEnabled = false;
        int unisonVoices = 1;
        float unisonDetune = 0.15f;
        float unisonSpread = 0.5f;
        float unisonBlend = 1.0f;
    };

    struct Macro {
        float value = 0.0f;
        std::array<Assignment, 4> assignments{};
    };

    struct Arp {
        bool enabled = false;
        float bpm = 110.0f;
        int rate = 4;
        int pattern = 0;
        int octaves = 1;
        float gate = 0.6f;
        bool latch = false;
        float swing = 0.0f;
        std::array<int, 16> phrase{0, 0, 7, 12, 0, 7, 12, 7, 0, 0, 5, 7, 0, 5, 7, 5};
        bool scaleLock = false;
        int scaleRoot = 0;
        int scaleMode = 0;
        bool chordHold = false;
        float strumMs = 0.0f;
        float humanizeMs = 0.0f;
        float humanizeVel = 0.0f;
        int ratchet = 1;
        int euclideanSteps = 16;
        int euclideanHits = 8;
        int euclideanRotate = 0;
    };

    struct Morph {
        bool enabled = false;
        bool hasA = false;
        bool hasB = false;
        float amount = 0.0f;
        std::array<Layer, 8> a{};
        std::array<Layer, 8> b{};
    };

    struct State {
        std::array<Layer, 8> layers{};
        std::array<Macro, 8> macros{};
        Arp arp;
        Morph morph;
        float masterReverb = 0.25f;
        float masterDelay = 0.15f;
        float delayTime = 0.32f;
        float delayFeedback = 0.32f;
        float drive = 0.0f;
        float masterGain = 0.85f;
    };

    struct LayerRuntime {
        std::array<std::unique_ptr<Engine>, 8> pool;
        std::atomic<Engine*> active{nullptr};
        int engineIndex = -1; // message thread only (rebuild diffing)
        int program = -999;   // message thread only (rebuild diffing)
        Engine* processEngine = nullptr; // audio thread only
        StateVariableTPTFilter filter;
        LadderFilter ladder;
        DelayLine<float> combL;
        DelayLine<float> combR;
        float combFbL = 0.0f, combFbR = 0.0f;
        DelayLine<float> uniL;
        DelayLine<float> uniR;
        float uniPhase = 0.0f;
        float notchB0 = 1.0f, notchB1 = 0.0f, notchB2 = 0.0f, notchA1 = 0.0f, notchA2 = 0.0f;
        float notchX1L = 0.0f, notchX2L = 0.0f, notchY1L = 0.0f, notchY2L = 0.0f;
        float notchX1R = 0.0f, notchX2R = 0.0f, notchY1R = 0.0f, notchY2R = 0.0f;
        float notchLastCut = -1.0f, notchLastRes = -1.0f;
        std::array<StateVariableTPTFilter, 3> formants;
        int filterType = -1;
        float smoothGainL = 0.0f, smoothGainR = 0.0f;
        bool smoothInit = false;
    };

    static constexpr int kStateSlots = 8;

    static float clamp01(float v) { return clampValue(0.0f, 1.0f, v); }
    static float lerp(float a, float b, float t) { return a + (b - a) * t; }
    static int lerpInt(int a, int b, float t) { return static_cast<int>(std::lround(lerp(static_cast<float>(a), static_cast<float>(b), t))); }

    static MacroTarget parseTarget(const String& raw) {
        const String s = raw.toLowerCase();
        if (s == "gain") return MacroTarget::gain;
        if (s == "pan") return MacroTarget::pan;
        if (s == "tune" || s == "transpose") return MacroTarget::tune;
        if (s == "cutoff" || s == "filter") return MacroTarget::cutoff;
        if (s == "resonance" || s == "reso") return MacroTarget::resonance;
        if (s == "reverbsend" || s == "reverb_send") return MacroTarget::reverbSend;
        if (s == "delaysend" || s == "delay_send") return MacroTarget::delaySend;
        if (s == "masterreverb" || s == "master_reverb") return MacroTarget::masterReverb;
        if (s == "masterdelay" || s == "master_delay") return MacroTarget::masterDelay;
        if (s == "drive") return MacroTarget::drive;
        if (s == "mastergain" || s == "master_gain") return MacroTarget::masterGain;
        return MacroTarget::none;
    }

    void publishState(const State& next) {
        const int latest = stateIndex.load(std::memory_order_acquire);
        const int target = (latest + 2) % kStateSlots;
        stateSlots[static_cast<std::size_t>(target)] = next;
        stateIndex.store(target, std::memory_order_release);
    }
    State currentState() const {
        const int index = stateIndex.load(std::memory_order_acquire);
        return stateSlots[static_cast<std::size_t>(index)];
    }

    void rebuildRuntime(const State& next) {
        for (int i = 0; i < 8; ++i) {
            auto& rt = runtime[static_cast<std::size_t>(i)];
            const auto& cfg = next.layers[static_cast<std::size_t>(i)];
            const int safeEngine = clampValue(0, 7, cfg.engineIndex);

            if (rt.engineIndex != safeEngine || rt.active.load() == nullptr) {
                auto& slot = rt.pool[static_cast<std::size_t>(safeEngine)];
                if (!slot && factory_ != nullptr) {
                    slot = factory_(safeEngine);
                    if (slot && prepared.load()) slot->prepare(engineContext);
                }
                if (slot) {
                    slot->setProgram(cfg.program);
                    slot->reset();
                    rt.active.store(slot.get(), std::memory_order_release);
                }
                rt.engineIndex = safeEngine;
                rt.program = cfg.program;
            } else if (rt.program != cfg.program) {
                if (auto* eng = rt.active.load()) eng->setProgram(cfg.program);
                rt.program = cfg.program;
            }
        }
    }

    std::array<Layer, 8> buildEffectiveLayers(const State& s) const {
        std::array<Layer, 8> out{};
        const float morphT = clamp01(s.morph.amount);

        for (int i = 0; i < 8; ++i) {
            Layer l = s.layers[static_cast<std::size_t>(i)];
            if (s.morph.enabled && s.morph.hasA && s.morph.hasB) {
                const auto& a = s.morph.a[static_cast<std::size_t>(i)];
                const auto& b = s.morph.b[static_cast<std::size_t>(i)];
                l.gain = lerp(a.gain, b.gain, morphT);
                l.pan = lerp(a.pan, b.pan, morphT);
                l.transpose = lerpInt(a.transpose, b.transpose, morphT);
                l.lowKey = lerpInt(a.lowKey, b.lowKey, morphT);
                l.highKey = lerpInt(a.highKey, b.highKey, morphT);
                l.lowVel = lerpInt(a.lowVel, b.lowVel, morphT);
                l.highVel = lerpInt(a.highVel, b.highVel, morphT);
                l.cutoff = lerp(a.cutoff, b.cutoff, morphT);
                l.resonance = lerp(a.resonance, b.resonance, morphT);
                l.reverbSend = lerp(a.reverbSend, b.reverbSend, morphT);
                l.delaySend = lerp(a.delaySend, b.delaySend, morphT);
                l.filterEnabled = morphT < 0.5f ? a.filterEnabled : b.filterEnabled;
                l.filterType = morphT < 0.5f ? a.filterType : b.filterType;
                l.filterDrive = lerp(a.filterDrive, b.filterDrive, morphT);
                l.formantMorph = lerp(a.formantMorph, b.formantMorph, morphT);
                l.formantMix = lerp(a.formantMix, b.formantMix, morphT);
                l.unisonEnabled = morphT < 0.5f ? a.unisonEnabled : b.unisonEnabled;
                l.unisonVoices = morphT < 0.5f ? a.unisonVoices : b.unisonVoices;
                l.unisonDetune = lerp(a.unisonDetune, b.unisonDetune, morphT);
                l.unisonSpread = lerp(a.unisonSpread, b.unisonSpread, morphT);
                l.unisonBlend = lerp(a.unisonBlend, b.unisonBlend, morphT);
                l.enabled = morphT < 0.5f ? a.enabled : b.enabled;
                l.mute = morphT < 0.5f ? a.mute : b.mute;
                l.solo = morphT < 0.5f ? a.solo : b.solo;
            }
            out[static_cast<std::size_t>(i)] = l;
        }

        for (const auto& macro : s.macros) {
            const float t = clamp01(macro.value);
            for (const auto& a : macro.assignments) {
                if (!a.enabled || a.target == MacroTarget::none) continue;
                const float value = a.min + (a.max - a.min) * t;
                switch (a.target) {
                    case MacroTarget::masterReverb:
                    case MacroTarget::masterDelay:
                    case MacroTarget::drive:
                    case MacroTarget::masterGain:
                        break;
                    default: {
                        const int first = a.layer < 0 ? 0 : clampValue(0, 7, a.layer);
                        const int last = a.layer < 0 ? 7 : first;
                        for (int i = first; i <= last; ++i) {
                            auto& l = out[static_cast<std::size_t>(i)];
                            switch (a.target) {
                                case MacroTarget::gain: l.gain = clampValue(0.0f, 1.5f, value); break;
                                case MacroTarget::pan: l.pan = clampValue(-1.0f, 1.0f, value); break;
                                case MacroTarget::tune:
                                    l.transpose = clampValue(-48, 48, static_cast<int>(std::lround(value)));
                                    break;
                                case MacroTarget::cutoff:
                                    l.cutoff = clampValue(20.0f, 20000.0f, value);
                                    l.filterEnabled = true;
                                    break;
                                case MacroTarget::resonance:
                                    l.resonance = clampValue(0.1f, 20.0f, value);
                                    l.filterEnabled = true;
                                    break;
                                case MacroTarget::reverbSend: l.reverbSend = clamp01(value); break;
                                case MacroTarget::delaySend: l.delaySend = clamp01(value); break;
                                default: break;
                            }
                        }
                        break;
                    }
                }
            }
        }
        return out;
    }

    static bool contains(const std::vector<int>& v, int value) {
        return std::find(v.begin(), v.end(), value) != v.end();
    }

    void triggerLayers(int note, float velocity, const std::array<Layer, 8>& layers, bool hasSolo,
                       std::array<MidiBuffer, 8>& midiOut) {
        const int v127 = static_cast<int>(std::lround(velocity * 127.0f));
        for (int i = 0; i < 8; ++i) {
            const auto& l = layers[static_cast<std::size_t>(i)];
            if (!l.enabled || l.mute) continue;
            if (hasSolo && !l.solo) continue;
            if (note < l.lowKey || note > l.highKey) continue;
            if (v127 < l.lowVel || v127 > l.highVel) continue;
            const int played = clampValue(0, 127, note + l.transpose);
            midiOut[static_cast<std::size_t>(i)].addEvent(
                MidiMessage::noteOn(1, played, clampValue(0.05f, 1.0f, velocity)), 0);
        }
    }

    void releaseLayers(int note, const std::array<Layer, 8>& layers,
                       std::array<MidiBuffer, 8>& midiOut) {
        for (int i = 0; i < 8; ++i) {
            const auto& l = layers[static_cast<std::size_t>(i)];
            if (!l.enabled || l.mute) continue;
            if (note < l.lowKey || note > l.highKey) continue;
            const int played = clampValue(0, 127, note + l.transpose);
            midiOut[static_cast<std::size_t>(i)].addEvent(MidiMessage::noteOff(1, played), 0);
        }
    }

    void allNotesOff(std::array<MidiBuffer, 8>& midiOut) {
        for (auto& m : midiOut) {
            m.addEvent(MidiMessage::allNotesOff(1), 0);
            m.addEvent(MidiMessage::allSoundOff(1), 0);
        }
    }

    void handleMessage(const MidiMessage& msg, const State& s, const std::array<Layer, 8>& layers,
                       bool hasSolo, std::array<MidiBuffer, 8>& midiOut) {
        if (msg.isNoteOn()) {
            const int note = msg.getNoteNumber();
            if (s.arp.enabled) {
                if (s.arp.latch && physicalNotes.empty()) heldNotes.clear();
                if (!contains(heldNotes, note)) heldNotes.push_back(note);
                if (!contains(physicalNotes, note)) physicalNotes.push_back(note);
                if (!arpWasRunning) {
                    arpStep = 0;
                    arpPhase = 0.0;
                    arpWasRunning = true;
                }
            } else {
                triggerLayers(note, msg.getFloatVelocity(), layers, hasSolo, midiOut);
            }
            return;
        }

        if (msg.isNoteOff()) {
            const int note = msg.getNoteNumber();
            physicalNotes.erase(std::remove(physicalNotes.begin(), physicalNotes.end(), note),
                                physicalNotes.end());
            if (s.arp.enabled) {
                if (!s.arp.latch && !s.arp.chordHold) {
                    heldNotes.erase(std::remove(heldNotes.begin(), heldNotes.end(), note),
                                    heldNotes.end());
                    if (heldNotes.empty()) {
                        if (arpCurrentNote >= 0) {
                            releaseLayers(arpCurrentNote, layers, midiOut);
                            arpCurrentNote = -1;
                        }
                        arpGateRemaining = 0;
                        arpWasRunning = false;
                    }
                }
            } else {
                releaseLayers(note, layers, midiOut);
            }
            return;
        }

        if (msg.isAllNotesOff() || msg.isAllSoundOff()) {
            heldNotes.clear();
            physicalNotes.clear();
            if (arpCurrentNote >= 0) {
                releaseLayers(arpCurrentNote, layers, midiOut);
                arpCurrentNote = -1;
            }
            arpGateRemaining = 0;
            arpWasRunning = false;
            allNotesOff(midiOut);
            return;
        }

        for (auto& m : midiOut) m.addEvent(msg, 0);
    }

    static int scaleLockNote(int note, int root, int mode) {
        static const int major[] = {0, 2, 4, 5, 7, 9, 11};
        static const int minor[] = {0, 2, 3, 5, 7, 8, 10};
        static const int dorian[] = {0, 2, 3, 5, 7, 9, 10};
        static const int mixo[] = {0, 2, 4, 5, 7, 9, 10};
        static const int pent[] = {0, 3, 5, 7, 10};
        const int* sc = major;
        int n = 7;
        if (mode == 1) {
            sc = minor;
            n = 7;
        } else if (mode == 2) {
            sc = dorian;
            n = 7;
        } else if (mode == 3) {
            sc = mixo;
            n = 7;
        } else if (mode == 4) {
            sc = pent;
            n = 5;
        }
        int best = note, bestDist = 999;
        for (int oct = -1; oct <= 1; ++oct) {
            for (int i = 0; i < n; ++i) {
                const int cand = (note / 12 + oct) * 12 + root + sc[i];
                const int d = std::abs(cand - note);
                if (d < bestDist) {
                    bestDist = d;
                    best = cand;
                }
            }
        }
        return clampValue(0, 127, best);
    }

    static bool euclideanHit(int step, int steps, int hits, int rot) {
        steps = std::max(1, steps);
        hits = clampValue(0, steps, hits);
        if (hits <= 0) return false;
        if (hits >= steps) return true;
        const int s = (step + rot) % steps;
        return ((s * hits) % steps) < hits;
    }

    int noteIndexForPattern(const State& s, int step, int count, int total, int pattern) {
        (void)s;
        if (total <= 0 || count <= 0) return 0;
        switch (pattern) {
            case 1: return (total - 1) - (step % total);
            case 2: {
                const int period = std::max(1, 2 * total - 2);
                const int pos = step % period;
                return pos < total ? pos : period - pos;
            }
            case 3: return random.nextInt(total);
            case 4: return step % total;
            case 6: return step % total;
            case 0:
            default: return step % total;
        }
    }

    void fireArpStep(const State& s, const std::array<Layer, 8>& layers, bool hasSolo,
                     double stepSamples, std::array<MidiBuffer, 8>& midiOut, int sampleOffset,
                     int blockNumSamples) {
        const int maxSample = std::max(0, blockNumSamples - 1);
        if (heldNotes.empty()) return;

        if (arpCurrentNote >= 0) {
            releaseLayers(arpCurrentNote, layers, midiOut);
            arpCurrentNote = -1;
        }

        if (s.arp.humanizeMs > 0.0f) {
            const int maxJitter =
                static_cast<int>(std::lround(s.arp.humanizeMs * 0.001f * static_cast<float>(engineContext.sampleRate)));
            if (maxJitter > 0) sampleOffset += random.nextInt(std::max(1, maxJitter + 1));
            sampleOffset = clampValue(0, maxSample, sampleOffset);
        }

        const int ratchet = clampValue(1, 4, s.arp.ratchet);
        const int baseStep = arpStep;

        if (s.arp.pattern == 6 &&
            !euclideanHit(baseStep, s.arp.euclideanSteps, s.arp.euclideanHits, s.arp.euclideanRotate)) {
            ++arpStep;
            arpGateRemaining = 0;
            return;
        }

        auto emitNote = [&](int note, int off, float vel) {
            if (s.arp.scaleLock) note = scaleLockNote(note, s.arp.scaleRoot, s.arp.scaleMode);
            note = clampValue(0, 127, note);
            const int v127 = clampValue(
                1, 127,
                static_cast<int>(std::lround(vel * 127.0f *
                                             (1.0f - s.arp.humanizeVel * 0.5f + random.nextFloat() * s.arp.humanizeVel))));
            const float v = clampValue(0.05f, 1.0f, static_cast<float>(v127) / 127.0f);
            for (int i = 0; i < 8; ++i) {
                const auto& l = layers[static_cast<std::size_t>(i)];
                if (!l.enabled || l.mute) continue;
                if (hasSolo && !l.solo) continue;
                if (note < l.lowKey || note > l.highKey) continue;
                const int played = clampValue(0, 127, note + l.transpose);
                midiOut[static_cast<std::size_t>(i)].addEvent(MidiMessage::noteOn(1, played, v), off);
            }
            arpCurrentNote = note;
        };

        if (s.arp.pattern == 5) {
            const int root = *std::min_element(heldNotes.begin(), heldNotes.end());
            const int offset = s.arp.phrase[static_cast<std::size_t>(baseStep % 16)];
            ++arpStep;
            if (offset <= -128) {
                arpGateRemaining = 0;
                return;
            }
            const int note = clampValue(0, 127, root + offset);
            const int ratStep = std::max(1, static_cast<int>(std::lround(stepSamples / ratchet)));
            const int ratGate = std::max(1, static_cast<int>(std::lround(ratStep * s.arp.gate)));
            for (int r = 0; r < ratchet; ++r) {
                const int off = clampValue(0, maxSample, sampleOffset + ratStep * r);
                if (r > 0) releaseLayers(arpCurrentNote, layers, midiOut);
                emitNote(note, off, 0.85f);
                if (r < ratchet - 1) {
                    const int offRel = clampValue(0, maxSample, off + ratGate);
                    for (int i = 0; i < 8; ++i) {
                        const auto& l = layers[static_cast<std::size_t>(i)];
                        if (!l.enabled || l.mute) continue;
                        if (hasSolo && !l.solo) continue;
                        const int played = clampValue(0, 127, note + l.transpose);
                        midiOut[static_cast<std::size_t>(i)].addEvent(MidiMessage::noteOff(1, played), offRel);
                    }
                }
            }
            arpGateRemaining = ratGate;
            return;
        }

        arpNoteScratch = heldNotes;
        if (s.arp.pattern != 4) std::sort(arpNoteScratch.begin(), arpNoteScratch.end());

        const int count = static_cast<int>(arpNoteScratch.size());
        const int total = count * std::max(1, s.arp.octaves);
        const int idx = noteIndexForPattern(s, baseStep, count, total, s.arp.pattern);
        const int octave = idx / std::max(1, count);
        const int note = clampValue(0, 127,
                                    arpNoteScratch[static_cast<std::size_t>(idx % count)] + octave * 12);

        const double strumSamples = (s.arp.strumMs / 1000.0) * engineContext.sampleRate;
        const int ratStep = std::max(1, static_cast<int>(std::lround(stepSamples / ratchet)));
        const int ratGate = std::max(1, static_cast<int>(std::lround(ratStep * s.arp.gate)));
        for (int r = 0; r < ratchet; ++r) {
            const int ratOff = ratStep * r;
            const int strumOff =
                static_cast<int>(std::lround(strumSamples * (r / static_cast<double>(std::max(1, ratchet)))));
            const int off = clampValue(0, maxSample, sampleOffset + ratOff + strumOff);
            if (r > 0) releaseLayers(arpCurrentNote, layers, midiOut);
            emitNote(note, off, 0.85f);
            if (r < ratchet - 1) {
                const int offRel = clampValue(0, maxSample, off + ratGate);
                for (int i = 0; i < 8; ++i) {
                    const auto& l = layers[static_cast<std::size_t>(i)];
                    if (!l.enabled || l.mute) continue;
                    if (hasSolo && !l.solo) continue;
                    const int played = clampValue(0, 127, note + l.transpose);
                    midiOut[static_cast<std::size_t>(i)].addEvent(MidiMessage::noteOff(1, played), offRel);
                }
            }
        }
        arpGateRemaining = ratGate;
        ++arpStep;
    }

    void updateArp(int numSamples, const State& s, const std::array<Layer, 8>& layers, bool hasSolo,
                   std::array<MidiBuffer, 8>& midiOut) {
        if (!s.arp.enabled || heldNotes.empty()) {
            if (arpCurrentNote >= 0) {
                releaseLayers(arpCurrentNote, layers, midiOut);
                arpCurrentNote = -1;
            }
            arpGateRemaining = 0;
            arpWasRunning = false;
            return;
        }

        if (arpGateRemaining > 0) {
            arpGateRemaining -= numSamples;
            if (arpGateRemaining <= 0 && arpCurrentNote >= 0) {
                releaseLayers(arpCurrentNote, layers, midiOut);
                arpCurrentNote = -1;
            }
        }

        const double beatSamples =
            (60.0 / std::max(20.0, static_cast<double>(s.arp.bpm))) * engineContext.sampleRate;
        const double baseStep = beatSamples / static_cast<double>(std::max(1, s.arp.rate));

        auto lengthFor = [&](bool alternate) {
            return baseStep * (alternate ? (1.0 + s.arp.swing) : (1.0 - s.arp.swing));
        };

        double step = lengthFor(arpAlternate);
        arpPhase += static_cast<double>(numSamples);
        int guard = 0;
        while (arpPhase >= step && !heldNotes.empty() && guard++ < 64) {
            arpPhase -= step;
            fireArpStep(s, layers, hasSolo, step, midiOut, 0, numSamples);
            arpAlternate = !arpAlternate;
            step = lengthFor(arpAlternate);
        }
    }

    EngineFactoryFn factory_ = nullptr;
    std::array<State, kStateSlots> stateSlots{};
    std::atomic<int> stateIndex{0};
    EngineContext engineContext;
    std::atomic<bool> prepared{false};
    std::array<LayerRuntime, 8> runtime;
    std::array<MidiBuffer, 8> layerMidi;
    AudioBuffer scratch;
    AudioBuffer reverbSend;
    AudioBuffer delaySend;

    Reverb reverb;
    DelayLine<float> delayL;
    DelayLine<float> delayR;
    float delayLpL = 0.0f;
    float delayLpR = 0.0f;
    float lastMasterGain = -1.0f;
    float lastRevWet = -1.0f;

    std::vector<int> heldNotes;
    std::vector<int> physicalNotes;
    std::vector<int> arpNoteScratch;
    int arpStep = 0;
    int arpCurrentNote = -1;
    int arpGateRemaining = 0;
    double arpPhase = 0.0;
    bool arpAlternate = false;
    bool arpWasRunning = false;
    Random random{0x5eedu};
};

} // namespace ss
