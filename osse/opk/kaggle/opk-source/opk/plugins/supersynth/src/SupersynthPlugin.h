#pragma once

// SuperSynth on OPK - a 46-engine multitimbral synthesizer ported from the
// JUCE plugin at E:\VST PLUGINS\SuperSynth\plugin.
//
// The parameter set, engine choices, modulation engine, macro routing, master
// gain/limiter and state model mirror the original processor. The engine DSP
// lives under src/supersynth/engines, framework-free.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>
#include <opk/spsc_queue.h>

#include "opk_params.generated.h"

#include "supersynth/Dsp.h"
#include "supersynth/Engine.h"
#include "supersynth/Json.h"
#include "supersynth/Keymap.h"
#include "supersynth/Modulation.h"
#include "supersynth/RomPaths.h"
#include "supersynth/Support.h"
#include "supersynth/WavFile.h"
#include "supersynth/engines/CleanRoomFm.h"
#include "supersynth/engines/Combinator.h"
#include "supersynth/engines/Dwgs.h"
#include "supersynth/engines/Dx7.h"
#include "supersynth/engines/EngineFactory.h"
#include "supersynth/engines/Linn.h"
#include "supersynth/engines/Model.h"
#include "supersynth/engines/PcmEngines.h"
#include "supersynth/engines/Ppg.h"
#include "supersynth/engines/SampleWavDrum.h"
#include "supersynth/engines/WavetableGranular.h"

namespace opk::plugins {

using namespace ss;

class SupersynthPlugin final : public Plugin {
  public:
    // Parameter order is the order in plugins/supersynth/params.json.
    enum Param : int {
        kEngine = 0,
        kGain,
        kDx7Voice,

        kLinnBase,
        kLinnEnd = kLinnBase + 40, // 10 slots x (on, gain, tune, pan)

        kSynthBase = kLinnEnd,
        kSynthCutoff = kSynthBase,
        kSynthResonance,
        kSynthEnvAmount,
        kSynthAttack,
        kSynthDecay,
        kSynthSustain,
        kSynthRelease,
        kSynthLfoRate,
        kSynthLfoDepth,
        kSynthWave,
        kSynthDrive,
        kSynthKeytrack,
        kSynthGlide,
        kSynthSpread,

        kModLfoBase = kSynthBase + 14, // 2 LFOs x (rate, depth, shape)
        kModEnvBase = kModLfoBase + 6, // 2 envs x (attack, decay, sustain, release, amount)
        kModSlotBase = kModEnvBase + 10, // 8 slots x (src, dst, amt, on)
        kNumParams = kModSlotBase + 32,
    };

    enum LinnField : int { kLinnOn = 0, kLinnGain, kLinnTune, kLinnPan };
    enum ModLfoField : int { kLfoRate = 0, kLfoDepth, kLfoShape };
    enum ModEnvField : int { kEnvAttack = 0, kEnvDecay, kEnvSustain, kEnvRelease, kEnvAmount };
    enum ModSlotField : int { kSlotSrc = 0, kSlotDst, kSlotAmt, kSlotOn };

    static constexpr int linnParam(int slot, int field) noexcept {
        return kLinnBase + slot * 4 + field;
    }
    static constexpr int modLfoParam(int lfo, int field) noexcept {
        return kModLfoBase + lfo * 3 + field;
    }
    static constexpr int modEnvParam(int env, int field) noexcept {
        return kModEnvBase + env * 5 + field;
    }
    static constexpr int modSlotParam(int slot, int field) noexcept {
        return kModSlotBase + slot * 4 + field;
    }

    SupersynthPlugin() noexcept {
        static_assert(opk::generated::kSupersynthParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerSupersynthParams(params_);
        opk::generated::registerSupersynthMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
        buildEngines();
        selectEngine(0);
    }

    const PluginInfo& info() const noexcept override {
        static const PluginInfo kInfo{opk::generated::kPluginName, opk::generated::kPluginVendor,
                                      opk::generated::kPluginVersion,
                                      opk::generated::kPluginUniqueId, true};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlock_ = std::max(32, context.maxBlockSize);
        const EngineContext engineContext{sampleRate_, maxBlock_};
        for (auto& engine : engines_) engine->prepare(engineContext);
        modEngine_.prepare(sampleRate_);
        limiter_.prepare(sampleRate_, maxBlock_, 2);
        limiter_.setThreshold(-1.0f);
        limiter_.setRelease(50.0f);
        mixL_.assign(static_cast<std::size_t>(maxBlock_), 0.0f);
        mixR_.assign(static_cast<std::size_t>(maxBlock_), 0.0f);
        smoothGain_ = target(kGain);
        reset();
    }

    void reset() override {
        for (auto& engine : engines_) engine->reset();
        modEngine_.reset();
        limiter_.reset();
        smoothGain_ = target(kGain);
        pendingCount_ = 0;
        audioRunning_.store(false, std::memory_order_release);
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
        uiPeak_.store(0.0f);
        uiRms_.store(0.0f);
        uiVoices_.store(0);
    }

    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;
        audioRunning_.store(true, std::memory_order_release);

        // A UI engine-state edit asks the audio thread to stand down for one
        // block; the handshake is atomics only, so this path never locks.
        if (uiGate_.load(std::memory_order_acquire)) {
            audioStanding_.store(true, std::memory_order_release);
            for (int ch = 0; ch < audio.numChannels; ++ch)
                std::fill_n(audio.channels[ch], audio.numFrames, 0.0f);
            return;
        }
        audioStanding_.store(false, std::memory_order_release);

        const int numFrames = audio.numFrames;
        if (numFrames <= 0) return;
        if (numFrames > maxBlock_) {
            // The host violated the prepare contract; stay silent rather than
            // touching unallocated storage.
            for (int ch = 0; ch < audio.numChannels; ++ch)
                std::fill_n(audio.channels[ch], audio.numFrames, 0.0f);
            return;
        }
        (void)context;

        // 1. Host events -> MIDI buffer + parameter targets.
        midiIn_.clear();
        for (const Event& event : events) {
            switch (event.type) {
                case EventType::ParamValue:
                    if (event.param >= 0 && event.param < kNumParams)
                        targets_[static_cast<std::size_t>(event.param)].store(
                            params_.denormalise(event.param, event.value),
                            std::memory_order_relaxed);
                    break;
                case EventType::NoteOn:
                    midiIn_.addEvent(MidiMessage::noteOn(1, event.note, event.value),
                                     event.sampleOffset);
                    break;
                case EventType::NoteOff:
                    midiIn_.addEvent(MidiMessage::noteOff(1, event.note), event.sampleOffset);
                    break;
                case EventType::Midi:
                    midiIn_.addEvent(MidiMessage(event.midi[0], event.midi[1], event.midi[2]),
                                     event.sampleOffset);
                    break;
                case EventType::Transport: break;
            }
        }

        // 2. Notes queued from the web UI (message thread producer).
        {
            MidiMessage message;
            while (uiMidi_.pop(message)) midiIn_.addEvent(message, 0);
        }

        // 3. Timed note-offs scheduled from the UI.
        {
            PendingNoteOff pending;
            while (pendingQueue_.pop(pending) && pendingCount_ < kMaxPending) {
                if (pending.note < 0) {
                    pendingCount_ = 0;
                    continue;
                }
                pendingNotes_[static_cast<std::size_t>(pendingCount_++)] = pending;
            }
            for (int i = pendingCount_; i-- > 0;) {
                auto& entry = pendingNotes_[static_cast<std::size_t>(i)];
                entry.samplesRemaining -= numFrames;
                if (entry.samplesRemaining <= 0) {
                    midiIn_.addEvent(MidiMessage::noteOff(1, entry.note), numFrames - 1);
                    pendingNotes_[static_cast<std::size_t>(i)] = pendingNotes_[static_cast<std::size_t>(--pendingCount_)];
                }
            }
        }

        // 4. Pull block parameters into the engines.
        const int engineIdx = clampValue(0, static_cast<int>(engines_.size()) - 1,
                                         static_cast<int>(std::lround(target(kEngine))));
        if (engineIdx != currentEngine_) selectEngine(engineIdx);
        if (dx7Engine_ != nullptr && engineIdx == 2)
            dx7Engine_->selectVoice(static_cast<int>(std::lround(target(kDx7Voice))));
        if (linnEngine_ != nullptr) {
            for (int i = 0; i < 10; ++i) {
                LinnRomEngine::SlotParams slot;
                slot.on = target(linnParam(i, kLinnOn)) > 0.5f;
                slot.gain = target(linnParam(i, kLinnGain));
                slot.tuneSemitones = target(linnParam(i, kLinnTune));
                slot.pan = target(linnParam(i, kLinnPan));
                linnEngine_->setSlotParams(i, slot);
            }
        }

        // 5. Modulation: sync base values, consume MIDI sources, self-modulate,
        //    advance, then apply to the active engine.
        syncModParamsFromTargets();
        for (const auto& meta : midiIn_) {
            const MidiMessage message = meta.getMessage();
            if (message.isNoteOn()) modEngine_.noteOn(message.getFloatVelocity());
            else if (message.isNoteOff()) modEngine_.noteOff();
            else if (message.isPitchWheel())
                modEngine_.pitchBend = clampValue(-1.0f, 1.0f,
                                                 static_cast<float>(message.getPitchWheelValue() - 8192) / 8192.0f);
            else if (message.isChannelPressure())
                modEngine_.aftertouch = clampValue(0.0f, 1.0f, static_cast<float>(message.getChannelPressureValue()) / 127.0f);
            else if (message.isAftertouch())
                modEngine_.aftertouch = clampValue(0.0f, 1.0f, static_cast<float>(message.getAfterTouchValue()) / 127.0f);
            else if (message.isController() && message.getControllerNumber() == 1)
                modEngine_.modWheel = clampValue(0.0f, 1.0f, static_cast<float>(message.getControllerValue()) / 127.0f);
            else if (message.isController() && message.getControllerNumber() == 74)
                modEngine_.aftertouch = clampValue(0.0f, 1.0f, static_cast<float>(message.getControllerValue()) / 127.0f);
            else if (message.isAllNotesOff() || message.isAllSoundOff())
                modEngine_.allNotesOff();
        }
        applyModMatrixToModEngine();
        modEngine_.advance(numFrames);
        publishModDisplay();

        // 6. Engine render.
        float* mixChannels[2] = {mixL_.data(), mixR_.data()};
        AudioBuffer mix(mixChannels, 2, numFrames);
        mix.clear();

        float modulatedGain = target(kGain);
        if (Engine* engine = currentEnginePtr()) {
            applyModulationToEngine(engine, modulatedGain, modulatedGain);
            engine->process(mix, midiIn_);
        }

        // 7. Block-rate gain smoothing, master safety limiter and clamp.
        {
            const float dt = static_cast<float>(numFrames) / static_cast<float>(sampleRate_);
            const float coeff = 1.0f - std::exp(-dt / 0.02f); // ~20 ms
            smoothGain_ += (modulatedGain - smoothGain_) * coeff;
        }
        mix.applyGain(smoothGain_);
        limiter_.process(mix);
        for (int ch = 0; ch < 2; ++ch) {
            float* data = mix.getWritePointer(ch);
            for (int i = 0; i < numFrames; ++i) data[i] = clampValue(-0.98f, 0.98f, data[i]);
        }

        // 8. Meters, scope and copy to the host.
        float peakL = 0.0f;
        float peakR = 0.0f;
        double sumSquares = 0.0;
        for (int i = 0; i < numFrames; ++i) {
            const float l = mix.getReadPointer(0)[i];
            const float r = mix.getReadPointer(1)[i];
            peakL = std::max(peakL, std::fabs(l));
            peakR = std::max(peakR, std::fabs(r));
            sumSquares += static_cast<double>(l) * l + static_cast<double>(r) * r;
            scope_.write(l, r);
        }
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1e-6f)));
        uiPeak_.store(std::max(peakL, peakR), std::memory_order_relaxed);
        uiRms_.store(static_cast<float>(
                         std::sqrt(sumSquares / static_cast<double>(std::max(1, numFrames * 2)))),
                     std::memory_order_relaxed);
        uiVoices_.store(std::max(peakL, peakR) > 0.0005f ? 1 : 0, std::memory_order_relaxed);

        for (int ch = 0; ch < audio.numChannels; ++ch) {
            const float* source = mix.getReadPointer(ch < 2 ? ch : 1);
            std::copy_n(source, numFrames, audio.channels[ch]);
        }
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(plainValue, std::memory_order_relaxed);
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    void saveState(StateWriter& writer) const override {
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(params_.normalise(
                i, targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
        }
        writer.writeU32(static_cast<std::uint32_t>(engines_.size()));
        for (int i = 0; i < static_cast<int>(engines_.size()); ++i) {
            MemoryBlock engineState;
            engines_[static_cast<std::size_t>(i)]->getState(engineState);
            writer.writeU32(static_cast<std::uint32_t>(i));
            writer.writeU32(static_cast<std::uint32_t>(engines_[static_cast<std::size_t>(i)]->getProgram()));
            writer.writeU32(static_cast<std::uint32_t>(engineState.getSize()));
            if (engineState.getSize() > 0)
                writer.writeBytes(engineState.getData(), engineState.getSize());
        }
        writer.writeU32(static_cast<std::uint32_t>(currentProgram_));
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t count = 0;
        if (!reader.readU32(count)) return false;
        if (count > static_cast<std::uint32_t>(kMaxParams)) return false;
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float normalised = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(normalised)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam)
                targets_[static_cast<std::size_t>(index)].store(
                    params_.denormalise(index, normalised), std::memory_order_relaxed);
        }

        std::uint32_t engineStates = 0;
        if (reader.readU32(engineStates)) {
            for (std::uint32_t n = 0; n < engineStates; ++n) {
                std::uint32_t index = 0, program = 0, size = 0;
                if (!reader.readU32(index) || !reader.readU32(program) || !reader.readU32(size))
                    return false;
                if (index < engines_.size()) {
                    engines_[index]->setProgram(static_cast<int>(program));
                    if (size > 0) {
                        if (size > reader.remaining()) return false;
                        std::vector<std::uint8_t> bytes(size);
                        if (!reader.readBytes(bytes.data(), size)) return false;
                        engines_[index]->setState(bytes.data(), static_cast<int>(size));
                    }
                } else if (size > 0) {
                    if (!reader.skip(size)) return false;
                }
            }
        }
        std::uint32_t program = 0;
        if (reader.readU32(program)) currentProgram_ = static_cast<int>(program);
        return true;
    }

    // ------------------------------------------------------------ programs --
    int numPrograms() const override { return 5; }
    const char* programName(int index) const override {
        static constexpr const char* kNames[] = {"Init", "Warm MemoryMoog Pad", "Juno Chorus Pad",
                                                 "DX7 Bright Pluck", "Wavestation Ambient"};
        if (index < 0 || index >= 5) return nullptr;
        return kNames[index];
    }
    int currentProgram() const override { return currentProgram_; }
    void setProgram(int index) override {
        if (index < 0 || index >= numPrograms()) return;
        currentProgram_ = index;
        for (int i = 0; i < kNumParams; ++i)
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        for (const auto& kv : programValues(index)) {
            const ParamIndex p = params_.find(kv.first);
            if (p != kInvalidParam)
                targets_[static_cast<std::size_t>(p)].store(kv.second, std::memory_order_relaxed);
        }
    }

    // ---------------------------------------------------------------- UI ----
    std::string uiStateJson() override {
        const int engineIdx = clampValue(0, static_cast<int>(engines_.size()) - 1,
                                         static_cast<int>(std::lround(target(kEngine))));
        Engine* engine = engines_[static_cast<std::size_t>(engineIdx)].get();

        JsonValue root = JsonValue::makeObject();
        root.set("engine", JsonValue(engineIdx));
        root.set("engineName", JsonValue(String(engine != nullptr ? engine->getName() : "")));
        root.set("status", JsonValue(engine != nullptr ? engine->getStatus() : String()));
        root.set("gain", JsonValue(target(kGain)));
        root.set("dx7Voice", JsonValue(static_cast<int>(std::lround(target(kDx7Voice)))));
        root.set("peak", JsonValue(uiPeak_.load(std::memory_order_relaxed)));
        root.set("rms", JsonValue(uiRms_.load(std::memory_order_relaxed)));
        root.set("voices", JsonValue(uiVoices_.load(std::memory_order_relaxed)));

        JsonValue linn = JsonValue::makeArray();
        for (int i = 0; i < 10; ++i) {
            JsonValue slot = JsonValue::makeObject();
            slot.set("on", JsonValue(target(linnParam(i, kLinnOn)) > 0.5f));
            slot.set("gain", JsonValue(target(linnParam(i, kLinnGain))));
            slot.set("tune", JsonValue(target(linnParam(i, kLinnTune))));
            slot.set("pan", JsonValue(target(linnParam(i, kLinnPan))));
            linn.add(std::move(slot));
        }
        root.set("linn", std::move(linn));

        JsonValue mod = JsonValue::makeObject();
        JsonValue lfos = JsonValue::makeArray();
        for (int i = 0; i < ssmod::kNumLfos; ++i) {
            JsonValue o = JsonValue::makeObject();
            o.set("rate", JsonValue(target(modLfoParam(i, kLfoRate))));
            o.set("depth", JsonValue(target(modLfoParam(i, kLfoDepth))));
            o.set("shape", JsonValue(static_cast<int>(std::lround(target(modLfoParam(i, kLfoShape))))));
            o.set("value", JsonValue(modDisplayLfo_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
            lfos.add(std::move(o));
        }
        JsonValue envs = JsonValue::makeArray();
        for (int i = 0; i < ssmod::kNumEnvs; ++i) {
            JsonValue o = JsonValue::makeObject();
            o.set("attack", JsonValue(target(modEnvParam(i, kEnvAttack))));
            o.set("decay", JsonValue(target(modEnvParam(i, kEnvDecay))));
            o.set("sustain", JsonValue(target(modEnvParam(i, kEnvSustain))));
            o.set("release", JsonValue(target(modEnvParam(i, kEnvRelease))));
            o.set("amount", JsonValue(target(modEnvParam(i, kEnvAmount))));
            o.set("value", JsonValue(modDisplayEnv_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
            envs.add(std::move(o));
        }
        JsonValue slots = JsonValue::makeArray();
        for (int i = 0; i < ssmod::kNumSlots; ++i) {
            JsonValue o = JsonValue::makeObject();
            o.set("src", JsonValue(static_cast<int>(std::lround(target(modSlotParam(i, kSlotSrc))))));
            o.set("dst", JsonValue(static_cast<int>(std::lround(target(modSlotParam(i, kSlotDst))))));
            o.set("amt", JsonValue(target(modSlotParam(i, kSlotAmt))));
            o.set("on", JsonValue(target(modSlotParam(i, kSlotOn)) > 0.5f));
            slots.add(std::move(o));
        }
        mod.set("lfos", std::move(lfos));
        mod.set("envs", std::move(envs));
        mod.set("slots", std::move(slots));
        mod.set("modWheel", JsonValue(modDisplayWheel_.load(std::memory_order_relaxed)));
        mod.set("aftertouch", JsonValue(modDisplayAftertouch_.load(std::memory_order_relaxed)));
        mod.set("pitchBend", JsonValue(modDisplayPitchBend_.load(std::memory_order_relaxed)));
        root.set("mod", std::move(mod));

        JsonValue descriptors = JsonValue::makeArray();
        const auto desc = engine != nullptr ? engine->getControlDescriptors()
                                            : std::vector<EngineControlDescriptor>{};
        if (desc.empty()) {
            for (const auto& d : ssmod::kDefaultDescriptors) {
                JsonValue o = JsonValue::makeObject();
                o.set("id", JsonValue(d.id));
                o.set("name", JsonValue(String(d.name)));
                o.set("group", JsonValue(String(d.group)));
                o.set("defaultNorm", JsonValue(d.defaultNorm));
                descriptors.add(std::move(o));
            }
        } else {
            for (const auto& d : desc) {
                JsonValue o = JsonValue::makeObject();
                o.set("id", JsonValue(d.id));
                o.set("name", JsonValue(String(d.name != nullptr ? d.name : "")));
                o.set("group", JsonValue(String(d.group != nullptr ? d.group : "")));
                o.set("defaultNorm", JsonValue(d.defaultNorm));
                descriptors.add(std::move(o));
            }
        }
        root.set("controlDescriptors", std::move(descriptors));

        JsonValue macros = JsonValue::makeObject();
        macros.set("drive", JsonValue(target(kSynthDrive)));
        macros.set("keytrack", JsonValue(target(kSynthKeytrack)));
        macros.set("glide", JsonValue(target(kSynthGlide)));
        macros.set("spread", JsonValue(target(kSynthSpread)));
        macros.set("cutoff", JsonValue(target(kSynthCutoff)));
        macros.set("resonance", JsonValue(target(kSynthResonance)));
        macros.set("envAmount", JsonValue(target(kSynthEnvAmount)));
        root.set("macros", std::move(macros));

        return root.serialize();
    }

    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        if (actionId == "setEngineState") {
            const std::size_t separator = payload.find('|');
            if (separator == std::string_view::npos) return {};
            const int engineIndex = std::atoi(std::string(payload.substr(0, separator)).c_str());
            const std::string json(payload.substr(separator + 1));
            withAudioGate([this, engineIndex, &json] {
                if (engineIndex < 0 || engineIndex >= static_cast<int>(engines_.size())) return;
                Engine* engine = engines_[static_cast<std::size_t>(engineIndex)].get();
                if (engine == nullptr) return;
                const JsonValue parsed = JsonValue::parse(json);
                if (parsed.isObject() && parsed.has("program"))
                    engine->setProgram(parsed.get("program").toInt());
                if (engine->handlesJsonState())
                    engine->setState(json.data(), static_cast<int>(json.size()));
            });
            return uiStateJson();
        }
        if (actionId == "noteOn") {
            const std::string text(payload);
            const std::size_t separator = text.find('|');
            const int note = std::atoi(text.substr(0, separator).c_str());
            const float velocity =
                separator == std::string::npos
                    ? 0.8f
                    : static_cast<float>(std::atof(text.substr(separator + 1).c_str()));
            pushUiMidi(MidiMessage::noteOn(1, note, clampValue(0.0f, 1.0f, velocity)));
            return {};
        }
        if (actionId == "noteOff") {
            pushUiMidi(MidiMessage::noteOff(1, std::atoi(std::string(payload).c_str())));
            return {};
        }
        if (actionId == "combiNote") {
            // payload: "note|velocity|durationMs"
            const std::string text(payload);
            int note = 60;
            float velocity = 0.8f;
            double durationMs = 800.0;
            std::size_t start = 0;
            int field = 0;
            while (start <= text.size() && field < 3) {
                const std::size_t end = text.find('|', start);
                const std::string token = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
                if (field == 0) note = std::atoi(token.c_str());
                else if (field == 1) velocity = static_cast<float>(std::atof(token.c_str()));
                else durationMs = std::atof(token.c_str());
                ++field;
                if (end == std::string::npos) break;
                start = end + 1;
            }
            pushUiMidi(MidiMessage::noteOn(1, note, velocity));
            PendingNoteOff pending;
            pending.note = note;
            pending.samplesRemaining = static_cast<int>(
                std::max(30.0, durationMs) * 0.001 * sampleRate_);
            pendingQueue_.push(pending);
            return {};
        }
        if (actionId == "pitchBend") {
            const float norm = clampValue(-1.0f, 1.0f, static_cast<float>(std::atof(std::string(payload).c_str())));
            const int v14 = clampValue(0, 16383, static_cast<int>(std::lround((norm + 1.0f) * 0.5f * 16383.0f)));
            pushUiMidi(MidiMessage::pitchWheel(1, v14));
            return {};
        }
        if (actionId == "aftertouch") {
            const int value = clampValue(
                0, 127, static_cast<int>(std::lround(clampValue(0.0f, 1.0f, static_cast<float>(std::atof(std::string(payload).c_str()))) * 127.0f)));
            pushUiMidi(MidiMessage::channelPressureChange(1, value));
            return {};
        }
        if (actionId == "cc") {
            // payload: "cc|value"
            const std::string text(payload);
            const std::size_t separator = text.find('|');
            const int cc = std::atoi(text.substr(0, separator).c_str());
            const int value = separator == std::string::npos ? 0 : std::atoi(text.substr(separator + 1).c_str());
            pushUiMidi(MidiMessage::controllerEvent(1, cc, value));
            return {};
        }
        if (actionId == "panic") {
            pushUiMidi(MidiMessage::allNotesOff(1));
            pushUiMidi(MidiMessage::allSoundOff(1));
            PendingNoteOff clearAll;
            clearAll.note = -1;
            pendingQueue_.push(clearAll);
            return {};
        }
        return {};
    }

    // ------------------------------------------------------------ accessors --
    // Used by the tests and by the UI bridge.
    int engineCount() const noexcept { return static_cast<int>(engines_.size()); }
    Engine* engineAt(int index) noexcept {
        if (index < 0 || index >= static_cast<int>(engines_.size())) return nullptr;
        return engines_[static_cast<std::size_t>(index)].get();
    }
    int currentEngineIndex() const noexcept { return currentEngine_; }
    ssmod::ModEngine& modEngine() noexcept { return modEngine_; }
    float meterDb(int index) const noexcept { return meters_.value(index); }

    // Message-thread helper used by setEngineState actions.
    void setEngineStateNow(int engineIndex, const std::string& json) {
        if (engineIndex < 0 || engineIndex >= static_cast<int>(engines_.size())) return;
        Engine* engine = engines_[static_cast<std::size_t>(engineIndex)].get();
        if (engine == nullptr) return;
        const JsonValue parsed = JsonValue::parse(json);
        if (parsed.isObject() && parsed.has("program")) engine->setProgram(parsed.get("program").toInt());
        if (engine->handlesJsonState()) engine->setState(json.data(), static_cast<int>(json.size()));
    }

  private:
    static constexpr int kMaxPending = 128;
    struct PendingNoteOff {
        int note = -1;
        int samplesRemaining = 0;
    };

    float target(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    void pushUiMidi(const MidiMessage& message) noexcept {
        uiMidi_.push(message);
    }

    // Audio thread stands down for one block while the message thread edits
    // engine state. Both sides use atomics only.
    template <typename Fn> void withAudioGate(Fn&& fn) {
        if (!audioRunning_.load(std::memory_order_acquire)) {
            fn();
            return;
        }
        uiGate_.store(true, std::memory_order_release);
        for (int i = 0; i < 500 && !audioStanding_.load(std::memory_order_acquire); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        fn();
        uiGate_.store(false, std::memory_order_release);
    }

    void selectEngine(int index) {
        if (engines_.empty()) return;
        const int clamped = clampValue(0, static_cast<int>(engines_.size()) - 1, index);
        if (currentEngine_ == clamped) return;
        if (currentEngine_ >= 0 && currentEngine_ < static_cast<int>(engines_.size()))
            engines_[static_cast<std::size_t>(currentEngine_)]->reset();
        currentEngine_ = clamped;
    }

    Engine* currentEnginePtr() const noexcept {
        if (engines_.empty()) return nullptr;
        const int index = clampValue(0, static_cast<int>(engines_.size()) - 1, currentEngine_);
        return engines_[static_cast<std::size_t>(index)].get();
    }

    void publishModDisplay() noexcept {
        for (int i = 0; i < ssmod::kNumLfos; ++i)
            modDisplayLfo_[static_cast<std::size_t>(i)].store(modEngine_.lfoValue[static_cast<std::size_t>(i)],
                                                             std::memory_order_relaxed);
        for (int i = 0; i < ssmod::kNumEnvs; ++i)
            modDisplayEnv_[static_cast<std::size_t>(i)].store(modEngine_.envValue[static_cast<std::size_t>(i)],
                                                             std::memory_order_relaxed);
        modDisplayWheel_.store(modEngine_.modWheel, std::memory_order_relaxed);
        modDisplayAftertouch_.store(modEngine_.aftertouch, std::memory_order_relaxed);
        modDisplayPitchBend_.store(modEngine_.pitchBend, std::memory_order_relaxed);
    }

    void syncModParamsFromTargets() noexcept {
        for (int i = 0; i < ssmod::kNumLfos; ++i) {
            auto& l = modEngine_.lfos[static_cast<std::size_t>(i)];
            l.rateHz = target(modLfoParam(i, kLfoRate));
            l.depth = target(modLfoParam(i, kLfoDepth));
            l.shape = static_cast<int>(std::lround(target(modLfoParam(i, kLfoShape))));
        }
        for (int i = 0; i < ssmod::kNumEnvs; ++i) {
            auto& e = modEngine_.envs[static_cast<std::size_t>(i)];
            e.attack = target(modEnvParam(i, kEnvAttack));
            e.decay = target(modEnvParam(i, kEnvDecay));
            e.sustain = target(modEnvParam(i, kEnvSustain));
            e.release = target(modEnvParam(i, kEnvRelease));
            e.amount = target(modEnvParam(i, kEnvAmount));
        }
        for (int i = 0; i < ssmod::kNumSlots; ++i) {
            auto& s = modEngine_.slots[static_cast<std::size_t>(i)];
            s.src = static_cast<int>(std::lround(target(modSlotParam(i, kSlotSrc))));
            s.dst = static_cast<int>(std::lround(target(modSlotParam(i, kSlotDst))));
            s.amt = target(modSlotParam(i, kSlotAmt));
            s.enabled = target(modSlotParam(i, kSlotOn)) > 0.5f;
        }
    }

    void applyModMatrixToModEngine() noexcept {
        const auto m = [this](int dst, float baseNorm) -> float {
            return ssmod::clamp01(baseNorm + modEngine_.modSumForDest(dst));
        };
        modEngine_.lfos[0].rateHz = clampValue(
            0.01f, 20.0f,
            m(static_cast<int>(ssmod::Dest::Lfo1Rate),
              clampValue(0.0f, 1.0f, (target(modLfoParam(0, kLfoRate)) - 0.01f) / 19.99f)) *
                    19.99f + 0.01f);
        modEngine_.lfos[0].depth = m(static_cast<int>(ssmod::Dest::Lfo1Depth), target(modLfoParam(0, kLfoDepth)));
        modEngine_.lfos[1].rateHz = clampValue(
            0.01f, 20.0f,
            m(static_cast<int>(ssmod::Dest::Lfo2Rate),
              clampValue(0.0f, 1.0f, (target(modLfoParam(1, kLfoRate)) - 0.01f) / 19.99f)) *
                    19.99f + 0.01f);
        modEngine_.lfos[1].depth = m(static_cast<int>(ssmod::Dest::Lfo2Depth), target(modLfoParam(1, kLfoDepth)));
        modEngine_.envs[0].amount = m(static_cast<int>(ssmod::Dest::Env1Amount), target(modEnvParam(0, kEnvAmount)));
        modEngine_.envs[1].amount = m(static_cast<int>(ssmod::Dest::Env2Amount), target(modEnvParam(1, kEnvAmount)));
    }

    void applyModulationToEngine(Engine* engine, float baseGain, float& modulatedGain) noexcept {
        const auto m = [this](int dst, float baseNorm) -> float {
            return ssmod::clamp01(baseNorm + modEngine_.modSumForDest(dst));
        };
        const auto norm = [](float value, float lo, float hi) {
            return clampValue(0.0f, 1.0f, (value - lo) / (hi - lo));
        };
        if (engine != nullptr) {
            engine->setNormalizedControl(1, m(static_cast<int>(ssmod::Dest::Cutoff), norm(target(kSynthCutoff), 20.0f, 20000.0f)));
            engine->setNormalizedControl(2, m(static_cast<int>(ssmod::Dest::Resonance), norm(target(kSynthResonance), 0.1f, 12.0f)));
            engine->setNormalizedControl(3, m(static_cast<int>(ssmod::Dest::EnvAmount), target(kSynthEnvAmount)));
            engine->setNormalizedControl(4, m(static_cast<int>(ssmod::Dest::Attack), norm(target(kSynthAttack), 0.001f, 5.0f)));
            engine->setNormalizedControl(5, m(static_cast<int>(ssmod::Dest::Decay), norm(target(kSynthDecay), 0.01f, 8.0f)));
            engine->setNormalizedControl(6, m(static_cast<int>(ssmod::Dest::Sustain), target(kSynthSustain)));
            engine->setNormalizedControl(7, m(static_cast<int>(ssmod::Dest::Release), norm(target(kSynthRelease), 0.01f, 10.0f)));
            engine->setNormalizedControl(10, m(static_cast<int>(ssmod::Dest::WavePosition), target(kSynthWave)));
            engine->setNormalizedControl(11, m(static_cast<int>(ssmod::Dest::Drive), target(kSynthDrive)));
            engine->setNormalizedControl(12, m(static_cast<int>(ssmod::Dest::Keytrack), target(kSynthKeytrack)));
            engine->setNormalizedControl(13, m(static_cast<int>(ssmod::Dest::Glide), norm(target(kSynthGlide), 0.0f, 2.0f)));
            engine->setNormalizedControl(14, m(static_cast<int>(ssmod::Dest::Spread), target(kSynthSpread)));
            engine->setLfoRate(modEngine_.lfos[0].rateHz);
            engine->setLfoDepth(modEngine_.lfos[0].depth);
        }
        modulatedGain = ssmod::clamp01(baseGain + modEngine_.modSumForDest(static_cast<int>(ssmod::Dest::MasterGain)));
    }

    static std::vector<std::pair<std::string, float>> programValues(int index) {
        switch (index) {
            case 1: // Warm MemoryMoog Pad
                return {{"engine", 23.f}, {"gain", 0.78f}, {"synth.cutoff", 2200.f},
                        {"synth.resonance", 1.8f}, {"synth.envamount", 0.35f},
                        {"synth.attack", 0.35f}, {"synth.decay", 0.9f}, {"synth.sustain", 0.82f},
                        {"synth.release", 1.4f}, {"synth.lforate", 0.35f}, {"synth.lfodepth", 0.18f},
                        {"synth.spread", 0.35f}};
            case 2: // Juno Chorus Pad
                return {{"engine", 31.f}, {"gain", 0.8f}, {"synth.cutoff", 4200.f},
                        {"synth.resonance", 1.2f}, {"synth.envamount", 0.28f},
                        {"synth.attack", 0.18f}, {"synth.decay", 0.7f}, {"synth.sustain", 0.78f},
                        {"synth.release", 1.1f}, {"synth.lforate", 0.6f}, {"synth.lfodepth", 0.12f},
                        {"synth.spread", 0.25f}};
            case 3: // DX7 Bright Pluck
                return {{"engine", 2.f}, {"gain", 0.82f}, {"dx7.voice", 7.f},
                        {"synth.cutoff", 9000.f}, {"synth.resonance", 0.8f},
                        {"synth.envamount", 0.55f}, {"synth.attack", 0.001f},
                        {"synth.decay", 0.35f}, {"synth.sustain", 0.35f}, {"synth.release", 0.25f}};
            case 4: // Wavestation Ambient
                return {{"engine", 16.f}, {"gain", 0.76f}, {"synth.cutoff", 3500.f},
                        {"synth.resonance", 1.0f}, {"synth.envamount", 0.22f},
                        {"synth.attack", 0.9f}, {"synth.decay", 1.8f}, {"synth.sustain", 0.9f},
                        {"synth.release", 2.8f}, {"synth.lforate", 0.12f},
                        {"synth.lfodepth", 0.22f}, {"synth.wave", 0.65f},
                        {"synth.spread", 0.4f}};
            default: return {};
        }
    }

    // ------------------------------------------------------------ engines ----
    void buildEngines() {
        engines_.reserve(46);

        // 0: Linn 9000 ROM drums.
        {
            auto engine = std::make_unique<LinnRomEngine>();
            File dir = RomPaths::findDir("extracted/Linn 9000  roms 1");
            if (!dir.isDirectory()) dir = RomPaths::findDir("roms/linn9000");
            if (dir.isDirectory()) engine->loadFromDirectory(dir);
            linnEngine_ = engine.get();
            engines_.push_back(std::move(engine));
        }

        // 1: Triton EXB-PCM01.
        {
            auto engine = std::make_unique<TritonPcmEngine>();
            File file = RomPaths::findFile("build/previews/exbpcm01_deinterleaved.bin");
            if (!file.existsAsFile()) file = RomPaths::findFile("exbpcm01chip_interleaved.bin");
            if (file.existsAsFile()) {
                const bool deinterleave = file.getFileName().containsIgnoreCase("interleaved") &&
                                          !file.getFileName().containsIgnoreCase("deinterleaved");
                if (engine->loadRaw16(file, deinterleave)) {
                    File keymap = file.getParentDirectory().getChildFile("keymap.json");
                    if (!keymap.existsAsFile())
                        keymap = RomPaths::findFile("build/slices/exbpcm01_fixed/keymap.json");
                    if (keymap.existsAsFile()) engine->loadKeymap(keymap);
                }
            }
            engines_.push_back(std::move(engine));
        }

        // 2: DX7 Voice ROM2.
        {
            auto engine = std::make_unique<Dx7Engine>();
            dx7Engine_ = engine.get();
            const File file = RomPaths::findFile("extracted/DX7_Voice_Rom2/DX7_Voice_Rom2.BIN");
            if (file.existsAsFile()) engine->loadBank(file);
            engines_.push_back(std::move(engine));
        }

        // 3: Korg M1 AI.
        {
            auto engine = std::make_unique<M1PcmEngine>();
            const File file = RomPaths::findFile("build/previews/korg_m1_pcm.bin");
            if (file.existsAsFile()) {
                engine->loadRaw16(file);
                engine->loadKeymap(RomPaths::findFile("build/previews/korg_m1_keymap.json"));
            }
            engines_.push_back(std::move(engine));
        }

        // 4: E-MU Proteus.
        {
            auto engine = std::make_unique<ProteusPcmEngine>();
            const File file = RomPaths::findFile("build/previews/proteus_protologic.bin");
            if (file.existsAsFile()) {
                engine->loadRaw16(file);
                engine->loadKeymap(RomPaths::findFile("build/previews/proteus_protologic_keymap.json"));
            }
            engines_.push_back(std::move(engine));
        }

        // 5: Kurzweil.
        {
            auto engine = std::make_unique<KurzweilPcmEngine>();
            const File file = RomPaths::findFile("50GX");
            if (file.existsAsFile()) {
                engine->loadRaw8(file);
                engine->loadKeymap(RomPaths::findFile("build/previews/kurzweil_50gx_keymap.json"));
            }
            engines_.push_back(std::move(engine));
        }

        // 6: Roland JD-990.
        {
            auto engine = std::make_unique<Jd990PcmEngine>();
            const File file = RomPaths::findFile("build/previews/roland_jd800.bin");
            if (file.existsAsFile()) {
                engine->loadRaw16(file);
                engine->loadKeymap(RomPaths::findFile("build/previews/roland_jd800_keymap.json"));
            }
            engines_.push_back(std::move(engine));
        }

        // 7: Korg DW-8000 DWGS.
        {
            auto engine = std::make_unique<DwgsEngine>();
            File file = RomPaths::findFile("build/previews/dw8000_waves.bin");
            if (!file.existsAsFile()) file = RomPaths::findFile("dw8000_waves.bin");
            if (file.existsAsFile()) engine->loadRom(file);
            engines_.push_back(std::move(engine));
        }

        // 8-15: generic sound-ROM players + PPG.
        addGenericRom("Ensoniq ESQ-1", "extracted/Ensoniq ESQ1 wavhi/esq1wavhi.bin",
                      "build/previews/esq1.keymap.json", 8, 30000.0);
        addGenericRom("Kawai K3",
                      "extracted/Kawai K3 and K3m waveform and program ROMs/WaveROMs (original)/6P-09 27c256.BIN",
                      "build/previews/kawaiK3.keymap.json", 8, 32000.0);
        {
            auto engine = std::make_unique<PpgWavetableEngine>();
            const File rom = RomPaths::findFile("extracted/PPG Wave 2.3 Wavetables/ppg-v6-wavetables.bin");
            if (rom.existsAsFile()) engine->loadWavetables(rom);
            engines_.push_back(std::move(engine));
        }
        addGenericRom("E-mu SP-12", "build/previews/sp12_lsb.bin", "build/previews/sp12.keymap.json",
                      8, 26040.0);
        addGenericRom("Casio RZ-1", "build/previews/rz1_stock_pcm.bin",
                      "build/previews/rz1.keymap.json", 8, 20000.0);
        addGenericRom("Oberheim DMX", "build/previews/dmx_stock_sounds.bin",
                      "build/previews/dmx.keymap.json", 8, 20000.0);
        addGenericRom("Roland D-50 LA", "extracted/Roland D50 PCM ROMs/Roland-D50-PCM-ROM-A-IC30.bin",
                      "build/previews/d50LAWm.keymap.json", 16, 32000.0);
        addGenericRom("Korg Wavestation EX", "extracted/Korg Wavestation EX ROMs/EX ROM/WS3P7.bin",
                      "build/previews/wavestationEX.keymap.json", 16, 32000.0);

        // 16-31: native model engines.
        addModelEngine(ModelEngine::Kind::Dx11);
        {
            auto engine = std::make_unique<ModelEngine>(ModelEngine::Kind::MicroWave);
            const char* candidates[] = {
                "extracted/Waldorf - MicroWave1_OSv1.25-roms/mw1_wavetables.bin",
                "extracted/Waldorf - MicroWave1_OSv1.25-roms/wavetables.bin",
                "extracted/Waldorf - MicroWave1_OSv1.25-roms/mw1_wavetable_rom.bin",
                "extracted/Waldorf - MicroWave1_OSv1.25-roms/mw1_wavetables.cleanroom.bin",
                "extracted/PPG Wave 2.3 Wavetables/ppg-v6-wavetables.bin"};
            for (const char* candidate : candidates) {
                const File file = RomPaths::findFile(candidate);
                if (file.existsAsFile() && engine->loadWavetableRom(file)) break;
            }
            engines_.push_back(std::move(engine));
        }
        addModelEngine(ModelEngine::Kind::Jupiter6);
        addModelEngine(ModelEngine::Kind::PolySix);
        addModelEngine(ModelEngine::Kind::CasioCZ101);
        addModelEngine(ModelEngine::Kind::ElkaSynthex);
        addModelEngine(ModelEngine::Kind::MemoryMoog);
        addModelEngine(ModelEngine::Kind::MoogSource);
        addModelEngine(ModelEngine::Kind::Matrix12);
        addModelEngine(ModelEngine::Kind::Ax80);
        addModelEngine(ModelEngine::Kind::Oscar);
        addModelEngine(ModelEngine::Kind::CrumarBit);
        addModelEngine(ModelEngine::Kind::Ax60);
        addModelEngine(ModelEngine::Kind::Vx600);
        addModelEngine(ModelEngine::Kind::Juno6);
        addModelEngine(ModelEngine::Kind::Jp8000);

        // 32: eight-layer Combinator.
        {
            auto engine = std::make_unique<CombinatorEngine>();
            engine->setEngineFactory(&createCombinatorEngine);
            combinatorEngine_ = engine.get();
            engines_.push_back(std::move(engine));
        }

        // 33-44: WAV drum machines.
        addDrumKit("Roland TR-808", "extracted/drums/Roland TR-808", "drums/Roland TR-808",
                   {{"TR-808Kick", 36}, {"TR-808Snare", 38}, {"TR-808Clap01", 39}, {"TR-808Rim", 37},
                    {"TR-808Hat_C01", 42}, {"TR-808Hat_O01", 46}, {"TR-808Ride01", 49}, {"TR-808Cow", 56},
                    {"TR-808Clave", 75}, {"TR-808Cow", 70}, {"TR-808Tom01", 45}, {"TR-808Tom02", 47},
                    {"TR-808Tom03", 50}, {"TR-808Conga01", 63}, {"TR-808Conga02", 64}, {"TR-808Conga03", 62}},
                   {{42, 1}, {46, 1}});
        addDrumKit("LinnDrum LM-2", "extracted/drums/Linn LinnDrum", "drums/Linn LinnDrum",
                   {{"LinnKick01", 36}, {"LinnSnare01", 38}, {"LinnClap", 39}, {"LinnRimshot", 37},
                    {"LinnHat_C", 42}, {"LinnHat_O", 46}, {"LinnHat_P", 44}, {"LinnCrash", 49},
                    {"LinnRide", 51}, {"LinnCowbell", 56}, {"LinnShaker", 70}, {"LinnRatchet", 53},
                    {"LinnTom01", 45}, {"LinnTom02", 47}, {"LinnTom02", 50}, {"LinnTamborine", 54}},
                   {{42, 1}, {46, 1}, {44, 1}});
        addDrumKit("E-mu Drumulator", "extracted/drums/Emu Drumulator", "drums/Emu Drumulator",
                   {{"DrumulatorKick", 36}, {"DrumulatorSnare", 38}, {"DrumulatorClap", 39}, {"Rim Shot", 37},
                    {"DrumulatorHat_C", 42}, {"DrumulatorHat_O", 46}, {"DrumulatorHat_P", 44}, {"DrumulatorCrash", 49},
                    {"DrumulatorRide", 51}, {"DrumulatorCowbell", 56}, {"DrumulatorClave", 75}, {"DrumulatorClaves", 75},
                    {"DrumulatorTomHi", 50}, {"DrumulatorTomMid", 47}, {"DrumulatorTomLo", 45}, {"DrumulatorTamb", 54},
                    {"Tom H", 50}, {"Tom M", 47}, {"Tom L", 45},
                    {"DrumulatorConga01", 63}, {"DrumulatorConga02", 64}},
                   {{42, 1}, {46, 1}, {44, 1}});
        addDrumKit("Boss DR-550", "extracted/drums/Boss DR-550", "drums/Boss DR-550",
                   {{"DR550Kick01", 36}, {"DR550Snare01", 38}, {"DR550Rim01", 37}, {"DR550Clap01", 39},
                    {"DR550Hat01_C", 42}, {"DR550Hat01_O", 46}, {"DR550Crash01", 49}, {"DR550Ride01", 51},
                    {"DR550Tom01_L", 45}, {"DR550Tom01_M", 47}, {"DR550Tom01_H", 50}, {"DR550Cowbell", 56},
                    {"DR550Clave", 75}, {"DR550Maracas", 70}, {"DR550Tamb", 54}, {"DR550Conga_Hi", 63}},
                   {{42, 1}, {46, 1}});
        addDrumKitAll("Korg M1 Drums", "extracted/drums/Korg M1", "drums/Korg M1", 36, 64);
        addDrumKit("Korg Minipops", "extracted/drums/Korg Minipops", "drums/Korg Minipops",
                   {{"Bassdrum-01", 36}, {"Snaredrum-01", 38}, {"Rim Shot-01", 37}, {"Clap-01", 39},
                    {"Hat Closed-01", 42}, {"Hat Open-01", 46}, {"Cymbal-01", 49}, {"Cowbell-01", 56},
                    {"Tom H-01", 50}, {"Tom M-01", 47}, {"Tom L-01", 45}, {"Tambourine-01", 54},
                    {"Clave-01", 75}, {"Bongo H-01", 60}, {"Bongo L-01", 61}, {"Conga H-01", 63}},
                   {{42, 1}, {46, 1}});
        addDrumKit("Linn LM-1", "extracted/drums/Linn Drum LM1", "drums/Linn Drum LM1",
                   {{"bass1", 36}, {"snare", 38}, {"clap", 39}, {"sstk1", 37},
                    {"hihat1", 42}, {"hihat2", 46}, {"crsh1", 49}, {"ride1", 51},
                    {"tom1", 45}, {"tom2", 47}, {"tom3", 50}, {"cowbel", 56},
                    {"tamb", 54}, {"shake", 70}, {"cbsa1", 63}, {"cga2", 64}},
                   {{42, 1}, {46, 1}});
        addDrumKit("Linn LM-2", "extracted/drums/Linn Drum LM2", "drums/Linn Drum LM2",
                   {{"Linn kick hard", 36}, {"Linn Snare hard", 38}, {"Linn clap", 39}, {"Linn Sidestick", 37},
                    {"Linn cl hat", 42}, {"Linn open hat", 46}, {"Linn med hat", 44}, {"Linn Crash", 49},
                    {"Linn ride hard", 51}, {"Linn cowbell", 56}, {"Linn Tambourine hard", 54}, {"Linn cabasa hard", 70},
                    {"Linn High tom", 50}, {"Linn mid tom", 47}, {"Linn lo tom", 45}, {"Linn hi conga", 63}},
                   {{42, 1}, {46, 1}, {44, 1}});
        addDrumKit("Oberheim DMX WAV", "extracted/drums/Oberheim DMX", "drums/Oberheim DMX",
                   {{"DMXKick01", 36}, {"DMXSnare01", 38}, {"DMXClap", 39}, {"DMXRim", 37},
                    {"DMXHat_C", 42}, {"DMXHat_O", 46}, {"DMXCrash", 49}, {"DMXRide", 51},
                    {"DMXTomLo", 45}, {"DMXTomMid", 47}, {"DMXTomHi", 50}, {"DMXTamborine", 54},
                    {"DMXCabasa", 70}, {"DMXTimbaleLo", 64}, {"DMXTimbaleHi", 63}},
                   {{42, 1}, {46, 1}});
        addDrumKitAll("Simmons SDS-5", "extracted/drums/SIMMONS SD-5", "drums/SIMMONS SD-5", 36, 64);
        addDrumKitAll("Vermona DRM1", "extracted/drums/Vermona DRM1", "drums/Vermona DRM1", 36, 64);
        addDrumKit("Vox DrumBox", "extracted/drums/VOX DRUMBOX", "drums/VOX DRUMBOX",
                   {{"voxbd01", 36}, {"voxsd01", 38}, {"voxrim1", 37}, {"voxrimb1", 39},
                    {"voxhh01", 42}, {"voxhh02", 46}, {"voxcym1", 49}, {"voxcym2", 51},
                    {"voxsd02", 40}, {"voxsd03", 41}, {"voxsd04", 43}, {"voxsd05", 45}},
                   {{42, 1}, {46, 1}});

        // 45: wavetable + granular hybrid.
        engines_.push_back(std::make_unique<WavetableGranularEngine>());
    }

    void addGenericRom(const char* name, const char* romRel, const char* keymapRel, int bits,
                       double sourceRate) {
        auto engine = std::make_unique<GenericRomEngine>(String(name), bits);
        engine->setSourceRate(sourceRate);
        const File rom = RomPaths::findFile(romRel);
        if (rom.existsAsFile()) {
            engine->loadRom(rom);
            const File keymap = RomPaths::findFile(keymapRel);
            if (keymap.existsAsFile()) engine->loadKeymap(keymap);
        }
        engines_.push_back(std::move(engine));
    }

    void addModelEngine(ModelEngine::Kind kind) {
        auto engine = std::make_unique<ModelEngine>(kind);
        ModelEngine* pointer = engine.get();
        if (kind == ModelEngine::Kind::Dx11) {
            const File vced = RomPaths::findFile("extracted/DX11/dx11.vced");
            if (vced.existsAsFile()) pointer->loadFmVced(vced);
        }
        engines_.push_back(std::move(engine));
    }

    void addDrumKit(const char* name, const char* dirRel, const char* fallbackRel,
                    std::vector<std::pair<String, int>> mapping,
                    std::map<int, int> choke = {}) {
        auto engine = std::make_unique<SampleWavDrumEngine>(String(name));
        File dir = RomPaths::findDir(dirRel);
        if (!dir.isDirectory()) dir = RomPaths::findDir(fallbackRel);
        engine->loadKitFromDir(dir, mapping, choke);
        engines_.push_back(std::move(engine));
    }

    void addDrumKitAll(const char* name, const char* dirRel, const char* fallbackRel,
                       int startNote, int maxSlots) {
        auto engine = std::make_unique<SampleWavDrumEngine>(String(name));
        File dir = RomPaths::findDir(dirRel);
        if (!dir.isDirectory()) dir = RomPaths::findDir(fallbackRel);
        engine->loadAllWavsFromDir(dir, startNote, maxSlots);
        engines_.push_back(std::move(engine));
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;
    std::array<std::atomic<float>, kNumParams> targets_{};

    std::vector<std::unique_ptr<Engine>> engines_;
    int currentEngine_ = -1;
    int currentProgram_ = 0;
    LinnRomEngine* linnEngine_ = nullptr;
    Dx7Engine* dx7Engine_ = nullptr;
    CombinatorEngine* combinatorEngine_ = nullptr;

    ssmod::ModEngine modEngine_;
    std::array<std::atomic<float>, ssmod::kNumLfos> modDisplayLfo_{};
    std::array<std::atomic<float>, ssmod::kNumEnvs> modDisplayEnv_{};
    std::atomic<float> modDisplayWheel_{0.0f};
    std::atomic<float> modDisplayAftertouch_{0.0f};
    std::atomic<float> modDisplayPitchBend_{0.0f};

    opk::SpscQueue<MidiMessage, 1024> uiMidi_;
    opk::SpscQueue<PendingNoteOff, 128> pendingQueue_;
    std::array<PendingNoteOff, kMaxPending> pendingNotes_{};
    int pendingCount_ = 0;

    MidiBuffer midiIn_;
    std::vector<float> mixL_;
    std::vector<float> mixR_;
    Limiter limiter_;

    std::atomic<bool> uiGate_{false};
    std::atomic<bool> audioStanding_{false};
    std::atomic<bool> audioRunning_{false};

    std::atomic<float> uiPeak_{0.0f};
    std::atomic<float> uiRms_{0.0f};
    std::atomic<int> uiVoices_{0};

    float smoothGain_ = 0.8f;
    double sampleRate_ = kDefaultSampleRate;
    int maxBlock_ = kDefaultBlockSize;
};

} // namespace opk::plugins
