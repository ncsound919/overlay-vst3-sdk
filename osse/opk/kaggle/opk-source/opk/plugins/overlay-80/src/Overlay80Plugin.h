#pragma once

// Overlay 80 on OPK.
//
// Four-layer polyphonic synth, ported from the JUCE plugin at
// E:\VST PLUGINS\Overlay-80\source\juce:
//   A - the CS-80-inspired voice (Cs80Voice)
//   B - the ATHENA wavetable voice (WavetableVoice)
//   C - the APOLLO string-model layer (StringLayerProcessor)
//   D - the NYX granular layer (GranularLayerProcessor)
// followed by a per-layer FX rack, a combinator mixer and a modulation/arp
// sector. The per-sample and per-block structure mirrors the source
// processor so the two can be compared line by line; only the JUCE host
// plumbing was re-expressed on opk::Plugin.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "Overlay80ParamIds.generated.h"
#include "dsp/Compat.h"
#include "dsp/Cs80Voice.h"
#include "dsp/Combinator/CombinatorEngine.h"
#include "dsp/Fx/FxRackEngine.h"
#include "dsp/Modulation/ArpEngine.h"
#include "dsp/Modulation/ModulationEngine.h"
#include "dsp/Synth/GranularLayerProcessor.h"
#include "dsp/Synth/StringLayerProcessor.h"
#include "dsp/Synth/WavetableBank.h"
#include "dsp/Synth/WavetableVoice.h"
#include "opk_params.generated.h"

namespace opk::plugins {

// The ported engine headers keep their original namespaces; the source
// processor also pulls them in unqualified.
using namespace ::overlay80;

class Overlay80Plugin final : public Plugin {
  public:
    static constexpr int kNumParams = ov80::kNumParams;

    Overlay80Plugin() noexcept {
        static_assert(opk::generated::kOverlay80Params.size() == ov80::kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerOverlay80Params(params_);
        opk::generated::registerOverlay80Meters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");

        for (int i = 0; i < ov80::kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
            indexById_.emplace(params_.info(i).id, i);
        }

        for (int layer = 0; layer < 4; ++layer) bindLayer(layerRefs_[static_cast<std::size_t>(layer)], layer);

        // Keys built at runtime are resolved once here: process() must not
        // construct strings (the audio thread never allocates).
        wtBank_ = byId ("synth.b.wtbank");
        for (int i = 0; i < 2; ++i) {
            const std::string lfo = i == 0 ? "lfo1" : "lfo2";
            lfoRate_[static_cast<std::size_t>(i)] = byId ((std::string ("mod.") + lfo + ".rate").c_str());
            lfoPhase_[static_cast<std::size_t>(i)] = byId ((std::string ("mod.") + lfo + ".phase").c_str());
            lfoSync_[static_cast<std::size_t>(i)] = byId ((std::string ("mod.") + lfo + ".sync").c_str());
            lfoShape_[static_cast<std::size_t>(i)] = byId ((std::string ("mod.") + lfo + ".shape").c_str());
        }
        for (int u = 0; u < 12; ++u) {
            const std::string unit = fxUnitNames_[static_cast<std::size_t>(u)];
            fxEnabled_[static_cast<std::size_t>(u)] = byId (("fx." + unit + ".enabled").c_str());
            for (int i = 0; i < 4; ++i) {
                const char bus = static_cast<char> ('a' + i);
                fxRoute_[static_cast<std::size_t>(u)][static_cast<std::size_t>(i)] =
                    byId (("fx." + unit + ".routeto." + bus).c_str());
            }
        }
        for (int i = 0; i < 16; ++i)
            filterSeqStep_[static_cast<std::size_t>(i)] =
                byId (("fx.filter.seqstep" + std::to_string (i + 1)).c_str());
        grainSize_ = byId ("synth.d.grainsize");
        grainSpray_ = byId ("synth.d.spray");
        grainReverse_ = byId ("synth.d.reverse");
        grainWindow_ = byId ("synth.d.grainwindow");
        grainPitchJitter_ = byId ("synth.d.pitchjitter");
        grainWidth_ = byId ("synth.d.width");
        grainScan_ = byId ("synth.d.scan");
        grainProbability_ = byId ("synth.d.probability");
        grainFreeze_ = byId ("synth.d.freeze");

        // CUSTOM arp patterns default to an active 16-step pattern.
        for (auto& layerSteps : arpSteps_)
            for (auto& step : layerSteps) step.active.store(true, std::memory_order_relaxed);
    }

    const PluginInfo& info() const noexcept override {
        static const PluginInfo kInfo{opk::generated::kPluginName,
                                      opk::generated::kPluginVendor,
                                      opk::generated::kPluginVersion,
                                      opk::generated::kPluginUniqueId,
                                      true};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }

    // ------------------------------------------------------------ lifecycle --
    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlockSize_ = std::max (1, context.maxBlockSize);

        modulation_.prepare (sampleRate_, maxBlockSize_);

        for (auto& arp : arps_) arp.prepare (sampleRate_);

        for (auto& chain : layerFx_) {
            chain->prepare (sampleRate_, maxBlockSize_, 2);
            chain->setTempo (120.0);
        }

        sustainPedal_ = false;
        pitchBendSemitones_ = 0.0f;
        modWheel_ = 0.0f;

        for (auto& slot : voices_) {
            slot.voice.prepare (sampleRate_, maxBlockSize_);
            slot.note = -1;
            slot.sustained = false;
            slot.age = 0;
        }

        for (auto& slot : grainVoices_) {
            slot.voice.prepare (sampleRate_, maxBlockSize_);
            slot.note = -1;
            slot.sustained = false;
            slot.age = 0;
        }

        if (! wavetableBank_.isBuilt()) wavetableBank_.build();

        currentWtBank_ = -1;

        for (auto& slot : wtVoices_) {
            slot.voice.prepare (sampleRate_, maxBlockSize_);
            slot.voice.setTable (&wavetableBank_.get (overlay80::wt::WavetableBankId::Glass));
            slot.note = -1;
            slot.sustained = false;
            slot.age = 0;
        }

        for (auto& slot : stringVoices_) {
            slot.voice.prepare (sampleRate_, maxBlockSize_);
            slot.scratch.setSize (2, maxBlockSize_, false, true, true);
            slot.note = -1;
            slot.sustained = false;
            slot.age = 0;
        }

        layerBuffer_.setSize (2, maxBlockSize_, false, true, true);
        masterBus_.setSize (2, maxBlockSize_, false, true, true);
        for (auto& bus : layerFxBus_) bus.setSize (2, maxBlockSize_, false, true, true);

        // Oversampled layers B and C arrive later than A and D. Report the
        // longest latency to the host and delay the other layers by the
        // difference so the four layers stay sample-aligned when summed.
        layerLatencySamples_[0] = voices_[0].voice.getLatencySamples();
        layerLatencySamples_[1] = wtVoices_[0].voice.getLatencySamples();
        layerLatencySamples_[2] = stringVoices_[0].voice.getLatencySamples();
        layerLatencySamples_[3] = grainVoices_[0].voice.getLatencySamples();

        int maxLatency = 0;
        for (const int latency : layerLatencySamples_) maxLatency = std::max (maxLatency, latency);
        reportedLatency_ = maxLatency;

        for (std::size_t i = 0; i < layerAlignment_.size(); ++i) {
            layerAlignmentDelay_[i] = maxLatency - layerLatencySamples_[i];
            auto& delay = layerAlignment_[i];
            delay.setMaximumDelayInSamples (std::max (1, maxLatency));
            juce::dsp::ProcessSpec spec{sampleRate_, static_cast<juce::uint32> (maxBlockSize_), 2};
            delay.prepare (spec);
            delay.setDelay (static_cast<float> (layerAlignmentDelay_[i]));
            delay.reset();
        }

        reset();
    }

    void reset() override {
        for (auto& slot : voices_) slot.voice.reset();
        for (auto& slot : grainVoices_) slot.voice.reset();
        for (auto& slot : wtVoices_) slot.voice.reset();
        for (auto& slot : stringVoices_) slot.voice.reset();

        for (auto& chain : layerFx_) chain->reset();
        for (auto& arp : arps_) arp.reset();
        for (auto& delay : layerAlignment_) delay.reset();

        sustainPedal_ = false;
        pitchBendSemitones_ = 0.0f;
        modWheel_ = 0.0f;

        for (int i = 0; i < meters_.size(); ++i) meters_.setValue (i, meters_.info(i).min);
        scope_.clear();
    }

    int latencySamples() const override { return reportedLatency_; }

    // --------------------------------------------------------------- process --
    OPK_NONBLOCKING void process (const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (! audio.valid()) return;

        // Instrument: the output is generated, so drop whatever the host put
        // there (the source processor clears its buffer first).
        const int hostChannels = std::min (audio.numChannels, 2);
        for (int ch = 0; ch < audio.numChannels; ++ch)
            std::fill (audio.channels[ch], audio.channels[ch] + audio.numFrames, 0.0f);

        modulation_.beginAudioBlock();

        const int numSamples = audio.numFrames;
        const double bpm = context.transport.playing || context.transport.bpm > 1.0
                               ? std::max (1.0, context.transport.bpm)
                               : 120.0;
        const double ppq = context.transport.ppqPosition;
        const bool hasTransport = context.transport.playing;

        for (auto& chain : layerFx_) chain->setTempo (bpm);

        // Host parameter changes are applied before the block is evaluated,
        // like the source processor's APVTS listeners.
        for (const Event& event : events)
            if (event.type == EventType::ParamValue && event.param >= 0
                && event.param < ov80::kNumParams)
                targets_[static_cast<std::size_t>(event.param)].store (
                    params_.denormalise (event.param, event.value), std::memory_order_relaxed);

        pushParamsToEngines();

        // ---- events ------------------------------------------------------
        for (const Event& event : events) {
            switch (event.type) {
                case EventType::NoteOn:
                    if (event.note < 0 || event.note > 127) break;
                    lastVelocity_ = std::clamp (event.value, 0.0f, 1.0f);
                    // Velocity-zero note-on is the running-status note-off.
                    if (lastVelocity_ <= 0.0f)
                        handleNoteOff (event.note);
                    else
                        handleNoteOn (event.note, lastVelocity_);
                    break;

                case EventType::NoteOff:
                    if (event.note < 0 || event.note > 127) break;
                    handleNoteOff (event.note);
                    break;

                case EventType::Midi:
                    handleMidi (event.midi[0], event.midi[1], event.midi[2]);
                    break;

                case EventType::ParamValue:
                case EventType::Transport:
                    break;
            }
        }

        // ---- arpeggiators -------------------------------------------------
        for (int i = 0; i < 4; ++i) {
            auto& arp = arps_[static_cast<std::size_t>(i)];
            const auto layer = kSynthIds[static_cast<std::size_t>(i)];

            arp.process (numSamples, bpm,
                         [this, layer] (int note, float velocity) {
                             if (! overlay80::combinator::CombinatorEngine::layerReceivesNote (
                                     combinatorBlock_, layer, note))
                                 return;
                             stopNote (layer, note, false);
                             startNote (layer, note, velocity);
                         },
                         [this, layer] (int note) { stopNote (layer, note, false); });
        }

        // ---- modulation ---------------------------------------------------
        overlay80::mod::ModContext modContext;
        modContext.sampleRate = sampleRate_;
        modContext.blockSize = numSamples;
        modContext.bpm = bpm;
        modContext.isPlaying = hasTransport;
        modContext.ppqPosition = ppq;
        modContext.hasTransport = hasTransport;
        modContext.modWheel = modWheel_;
        modContext.lastVelocity = lastVelocity_;
        modContext.env2 = 0.0f;
        modulation_.processBlock (modContext);

        // ---- voices -------------------------------------------------------
        layerBuffer_.setSize (2, numSamples, false, false, true);
        masterBus_.setSize (2, numSamples, false, false, true);
        layerBuffer_.clear();
        masterBus_.clear();

        for (auto& bus : layerFxBus_) {
            bus.setSize (2, numSamples, false, false, true);
            bus.clear();
        }

        const auto processLayerFx = [] (overlay80::fxrack::FxRackEngine& chain,
                                        juce::AudioBuffer<float>& bus) { chain.process (bus); };

        auto voiceParams = readLayerAParams();
        voiceParams.pitchBendSemitones =
            pitchBendSemitones_ + overlay80::combinator::CombinatorEngine::globalPitchOffset (combinatorBlock_);

        for (auto& slot : voices_)
            if (slot.voice.isActive()) {
                auto slotParams = voiceParams;
                slotParams.detuneCents += slot.detuneOffsetCents;
                slot.voice.render (layerBuffer_, 0, numSamples, slotParams);
            }

        delayLayerForAlignment (0, layerBuffer_, numSamples);
        overlay80::combinator::CombinatorEngine::mixLayer (combinatorBlock_, SynthId::A, layerBuffer_,
                                                          masterBus_, layerFxBus_[0]);
        processLayerFx (*layerFx_[0], layerFxBus_[0]);

        // ATHENA wavetable layer B.
        layerBuffer_.clear();
        const auto athenaParams = readLayerBParams();
        for (auto& slot : wtVoices_)
            if (slot.voice.isActive()) slot.voice.render (layerBuffer_, 0, numSamples, athenaParams);

        delayLayerForAlignment (1, layerBuffer_, numSamples);
        overlay80::combinator::CombinatorEngine::mixLayer (combinatorBlock_, SynthId::B, layerBuffer_,
                                                          masterBus_, layerFxBus_[1]);
        processLayerFx (*layerFx_[1], layerFxBus_[1]);

        // APOLLO string layer C.
        layerBuffer_.clear();
        const auto apolloParams = readLayerCParams();
        const float cOctaveSemitones = p (layerRefs_[2].octave) * 12.0f;
        const float cPitchOffset =
            overlay80::combinator::CombinatorEngine::globalPitchOffset (combinatorBlock_) + pitchBendSemitones_;

        for (auto& slot : stringVoices_) {
            if (! slot.voice.isActive()) continue;

            juce::AudioBuffer<float> scratchView (slot.scratch.getArrayOfWritePointers(), 2, numSamples);
            scratchView.clear();

            slot.voice.setParams (apolloParams);
            slot.voice.setFrequency (440.0f * std::exp2 (((float) slot.note + cOctaveSemitones
                                                         + cPitchOffset - 69.0f) / 12.0f));
            slot.voice.process (scratchView);

            for (int ch = 0; ch < 2; ++ch)
                layerBuffer_.addFrom (ch, 0, scratchView, ch, 0, numSamples);
        }

        delayLayerForAlignment (2, layerBuffer_, numSamples);
        overlay80::combinator::CombinatorEngine::mixLayer (combinatorBlock_, SynthId::C, layerBuffer_,
                                                          masterBus_, layerFxBus_[2]);
        processLayerFx (*layerFx_[2], layerFxBus_[2]);

        // NYX granular layer D.
        layerBuffer_.clear();
        const auto nyxParams = readLayerDParams();
        for (auto& slot : grainVoices_)
            if (slot.voice.isActive()) slot.voice.render (layerBuffer_, 0, numSamples, nyxParams);

        delayLayerForAlignment (3, layerBuffer_, numSamples);
        overlay80::combinator::CombinatorEngine::mixLayer (combinatorBlock_, SynthId::D, layerBuffer_,
                                                          masterBus_, layerFxBus_[3]);
        processLayerFx (*layerFx_[3], layerFxBus_[3]);

        // Sum the four processed FX returns.
        for (auto& bus : layerFxBus_)
            for (int ch = 0; ch < 2; ++ch) masterBus_.addFrom (ch, 0, bus, ch, 0, numSamples);

        overlay80::combinator::CombinatorEngine::applyMasterGain (combinatorBlock_, masterBus_);

        float peakL = 0.0f;
        float peakR = 0.0f;

        if (hostChannels == 1) {
            // Mono host bus: fold L/R instead of dropping the right channel.
            auto* out = audio.channels[0];
            const auto* left = masterBus_.getReadPointer (0);
            const auto* right = masterBus_.getReadPointer (1);
            for (int i = 0; i < numSamples; ++i) {
                out[i] = 0.5f * (left[i] + right[i]);
                peakL = std::max (peakL, std::abs (out[i]));
                peakR = peakL;
                scope_.write (out[i], out[i]);
            }
        } else {
            for (int ch = 0; ch < hostChannels; ++ch) {
                auto* out = audio.channels[ch];
                const auto* src = masterBus_.getReadPointer (ch);
                std::copy (src, src + numSamples, out);
            }
            const auto* left = masterBus_.getReadPointer (0);
            const auto* right = masterBus_.getReadPointer (hostChannels > 1 ? 1 : 0);
            for (int i = 0; i < numSamples; ++i) {
                peakL = std::max (peakL, std::abs (left[i]));
                peakR = std::max (peakR, std::abs (right[i]));
                scope_.write (left[i], right[i]);
            }
        }

        meters_.setValue (meterL_, 20.0f * std::log10 (std::max (peakL, 1e-6f)));
        meters_.setValue (meterR_, 20.0f * std::log10 (std::max (peakR, 1e-6f)));
    }

    // -------------------------------------------------------------- params --
    void paramChanged (ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= ov80::kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store (plainValue, std::memory_order_relaxed);
        if (params_.info(index).id.rfind ("fx.", 0) == 0) fxParamsDirty_.store (true, std::memory_order_relaxed);
    }

    float paramValue (ParamIndex index) const noexcept override {
        if (index < 0 || index >= ov80::kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load (std::memory_order_relaxed);
    }

    // --------------------------------------------------------------- state --
    void saveState (StateWriter& writer) const override {
        writer.writeU32 (kStateSchemaVersion);

        writer.writeU32 (static_cast<std::uint32_t>(ov80::kNumParams));
        for (int i = 0; i < ov80::kNumParams; ++i) {
            writer.writeU64 (params_.stableId (i));
            writer.writeF32 (params_.normalise (
                i, targets_[static_cast<std::size_t>(i)].load (std::memory_order_relaxed)));
        }

        // CUSTOM arp patterns (4 layers x 16 steps).
        for (const auto& layerSteps : arpSteps_)
            for (const auto& step : layerSteps) {
                writer.writeU8 (step.active.load (std::memory_order_relaxed) ? 1u : 0u);
                writer.writeU8 (static_cast<std::uint8_t>(step.semitone.load (std::memory_order_relaxed) + 12));
                writer.writeU8 (step.accent.load (std::memory_order_relaxed) ? 1u : 0u);
            }

        // Modulation matrix and automation lanes live outside the parameter
        // set, so they travel in the state chunk.
        const auto routings = modulation_.getRoutingsCopy();
        writer.writeU32 (static_cast<std::uint32_t>(routings.size()));
        for (const auto& r : routings) {
            writer.writeString (r.id.toRawUTF8());
            writer.writeU8 (static_cast<std::uint8_t>(r.source));
            writer.writeString (r.targetParamKey.toRawUTF8());
            writer.writeF32 (r.depth);
            writer.writeU8 (r.enabled ? 1u : 0u);
        }

        const auto lanes = modulation_.getLanesCopy();
        writer.writeU32 (static_cast<std::uint32_t>(lanes.size()));
        for (const auto& l : lanes) {
            writer.writeString (l.id.toRawUTF8());
            writer.writeString (l.paramKey.toRawUTF8());
            writer.writeU8 (l.enabled ? 1u : 0u);
            writer.writeU8 (static_cast<std::uint8_t>(l.rateDiv));
            for (const float step : l.steps) writer.writeF32 (step);
        }
    }

    bool loadState (StateReader& reader) override {
        std::uint32_t version = 0;
        if (! reader.readU32 (version)) return false;
        if (version < 1 || version > kStateSchemaVersion) return false;

        std::uint32_t count = 0;
        if (! reader.readU32 (count)) return false;
        if (count > static_cast<std::uint32_t>(kMaxParams)) return false;
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float normalised = 0.0f;
            if (! reader.readU64 (id) || ! reader.readF32 (normalised)) return false;
            const ParamIndex index = params_.find (id);
            if (index != kInvalidParam)
                targets_[static_cast<std::size_t>(index)].store (
                    params_.denormalise (index, normalised), std::memory_order_relaxed);
        }

        for (auto& layerSteps : arpSteps_)
            for (auto& step : layerSteps) {
                std::uint8_t active = 1, semitone = 12, accent = 0;
                if (! reader.readU8 (active) || ! reader.readU8 (semitone) || ! reader.readU8 (accent))
                    return false;
                step.active.store (active != 0, std::memory_order_relaxed);
                step.semitone.store (static_cast<int>(semitone) - 12, std::memory_order_relaxed);
                step.accent.store (accent != 0, std::memory_order_relaxed);
            }

        std::uint32_t routingCount = 0;
        if (! reader.readU32 (routingCount)) return false;
        if (routingCount > 128u) return false;
        std::vector<ModulationRouting> routings;
        routings.reserve (routingCount);
        for (std::uint32_t n = 0; n < routingCount; ++n) {
            std::string_view id, target;
            std::uint8_t source = 0, enabled = 0;
            float depth = 0.0f;
            if (! reader.readString (id) || ! reader.readU8 (source) || ! reader.readString (target)
                || ! reader.readF32 (depth) || ! reader.readU8 (enabled))
                return false;
            ModulationRouting r;
            r.id = juce::String (id);
            r.source = static_cast<ModSourceId>(std::min<std::uint8_t>(source, 9));
            r.targetParamKey = juce::String (target);
            r.depth = depth;
            r.enabled = enabled != 0;
            routings.push_back (r);
        }
        modulation_.setRoutings (std::move (routings));

        std::uint32_t laneCount = 0;
        if (! reader.readU32 (laneCount)) return false;
        if (laneCount > 16u) return false;
        std::vector<AutomationLane> lanes;
        lanes.reserve (laneCount);
        for (std::uint32_t n = 0; n < laneCount; ++n) {
            std::string_view id, paramKey;
            std::uint8_t enabled = 0, rateDiv = 0;
            if (! reader.readString (id) || ! reader.readString (paramKey) || ! reader.readU8 (enabled)
                || ! reader.readU8 (rateDiv))
                return false;
            AutomationLane lane;
            lane.id = juce::String (id);
            lane.paramKey = juce::String (paramKey);
            lane.enabled = enabled != 0;
            lane.rateDiv = static_cast<RateDiv>(std::min<std::uint8_t>(rateDiv, 3));
            for (float& step : lane.steps)
                if (! reader.readF32 (step)) return false;
            lanes.push_back (lane);
        }
        modulation_.setAutomationLanes (std::move (lanes));

        fxParamsDirty_.store (true, std::memory_order_relaxed);
        return true;
    }

    // ------------------------------------------------------------ UI extras --
    std::string uiStateJson() override {
        std::string json = "{\"routings\":[";
        const auto routings = modulation_.getRoutingsCopy();
        for (std::size_t i = 0; i < routings.size(); ++i) {
            const auto& r = routings[i];
            if (i != 0) json += ',';
            json += "{\"id\":\"";
            json += jsonEscaped (r.id);
            json += "\",\"source\":\"";
            json += overlay80::toString (r.source).toRawUTF8();
            json += "\",\"target\":\"";
            json += jsonEscaped (r.targetParamKey);
            json += "\",\"depth\":";
            json += std::to_string (r.depth);
            json += ",\"enabled\":";
            json += r.enabled ? "true" : "false";
            json += '}';
        }
        json += "],\"lanes\":[";
        const auto lanes = modulation_.getLanesCopy();
        for (std::size_t i = 0; i < lanes.size(); ++i) {
            const auto& l = lanes[i];
            if (i != 0) json += ',';
            json += "{\"id\":\"";
            json += jsonEscaped (l.id);
            json += "\",\"param\":\"";
            json += jsonEscaped (l.paramKey);
            json += "\",\"enabled\":";
            json += l.enabled ? "true" : "false";
            json += ",\"rateDiv\":";
            json += std::to_string (static_cast<int>(l.rateDiv));
            json += ",\"steps\":[";
            for (std::size_t s = 0; s < l.steps.size(); ++s) {
                if (s != 0) json += ',';
                json += std::to_string (l.steps[s]);
            }
            json += "]}";
        }
        json += "],\"arp\":[";
        for (int layer = 0; layer < 4; ++layer) {
            if (layer != 0) json += ',';
            json += '[';
            for (int step = 0; step < 16; ++step) {
                if (step != 0) json += ',';
                const auto& s = arpSteps_[static_cast<std::size_t>(layer)][static_cast<std::size_t>(step)];
                json += "{\"active\":";
                json += s.active.load (std::memory_order_relaxed) ? "true" : "false";
                json += ",\"semitone\":";
                json += std::to_string (s.semitone.load (std::memory_order_relaxed));
                json += ",\"accent\":";
                json += s.accent.load (std::memory_order_relaxed) ? "true" : "false";
                json += '}';
            }
            json += ']';
        }
        json += "]}";
        return json;
    }

    std::string uiAction (std::string_view actionId, std::string_view payload) override {
        if (actionId == "setArpStep") {
            // payload: layer letter (A-D), step, active, semitone, accent
            int layer = -1;
            if (! payload.empty()) {
                const char c = payload[0];
                if (c >= 'A' && c <= 'D') layer = c - 'A';
                else if (c >= 'a' && c <= 'd') layer = c - 'a';
            }
            const auto v = parseNumbers (payload.substr (std::min<std::size_t> (2, payload.size())));
            if (layer >= 0 && v.size() >= 4) {
                const int step = (int) v[0], active = (int) v[1];
                const int semitone = (int) v[2], accent = (int) v[3];
                if (step >= 0 && step < 16) {
                    auto& slot =
                        arpSteps_[static_cast<std::size_t>(layer)][static_cast<std::size_t>(step)];
                    slot.active.store (active != 0, std::memory_order_relaxed);
                    slot.semitone.store (std::clamp (semitone, -12, 12), std::memory_order_relaxed);
                    slot.accent.store (accent != 0, std::memory_order_relaxed);
                }
            }
            return uiStateJson();
        }

        if (actionId == "upsertRouting") {
            // payload: id|source|target|depth|enabled
            const auto parts = split (payload, '|');
            if (parts.size() == 5) {
                ModulationRouting r;
                r.id = juce::String (parts[0]);
                r.source = overlay80::modSourceFromString (parts[1]).value_or (ModSourceId::LFO1);
                r.targetParamKey = juce::String (parts[2]);
                r.depth = std::clamp ((float) std::atof (parts[3].c_str()), -100.0f, 100.0f);
                r.enabled = std::atoi (parts[4].c_str()) != 0;
                if (! r.id.empty() && ! r.targetParamKey.empty()) modulation_.upsertRouting (r);
            }
            return uiStateJson();
        }

        if (actionId == "removeRouting") {
            modulation_.removeRouting (juce::String (payload));
            return uiStateJson();
        }

        if (actionId == "upsertLane") {
            // payload: id|paramKey|enabled|rateDiv|v1,...,v16
            const auto parts = split (payload, '|');
            if (parts.size() == 5) {
                AutomationLane lane;
                lane.id = juce::String (parts[0]);
                lane.paramKey = juce::String (parts[1]);
                lane.enabled = std::atoi (parts[2].c_str()) != 0;
                lane.rateDiv = static_cast<RateDiv>(std::clamp (std::atoi (parts[3].c_str()), 0, 3));
                const auto values = split (parts[4], ',');
                for (std::size_t i = 0; i < lane.steps.size() && i < values.size(); ++i)
                    lane.steps[i] = std::clamp ((float) std::atof (values[i].c_str()), 0.0f, 100.0f);
                if (! lane.id.empty() && ! lane.paramKey.empty()) modulation_.upsertAutomationLane (lane);
            }
            return uiStateJson();
        }

        if (actionId == "removeLane") {
            modulation_.removeAutomationLane (juce::String (payload));
            return uiStateJson();
        }

        if (actionId == "setMacro") {
            // payload: index1to4,value0to100
            const auto v = parseNumbers (payload);
            if (v.size() >= 2) {
                const int index = (int) v[0];
                if (index >= 1 && index <= 4) {
                    const int param = ov80::kMacroMacro1 + (index - 1);
                    targets_[static_cast<std::size_t>(param)].store (
                        std::clamp (v[1], 0.0f, 100.0f), std::memory_order_relaxed);
                }
            }
            return uiStateJson();
        }

        return {};
    }

    // Read-only engine access for tests and diagnostics.
    int getActiveVoiceCount() const noexcept {
        const auto count = [] (const auto& slots) {
            int n = 0;
            for (const auto& slot : slots)
                if (slot.voice.isActive()) ++n;
            return n;
        };
        return count (voices_) + count (wtVoices_) + count (stringVoices_) + count (grainVoices_);
    }

    const overlay80::combinator::CombinatorRuntime& getCombinatorBlockState() const noexcept {
        return combinatorBlock_;
    }

    const overlay80::mod::ModulationEngine& getModulationEngine() const noexcept { return modulation_; }

  private:
    // ------------------------------------------------------------ constants --
    static constexpr std::uint32_t kStateSchemaVersion = 1;
    static constexpr int kMaxVoices = 16;

    // --------------------------------------------------------------- lookup --
    static ParamIndex findIn (const ParamRegistry& registry, std::string_view id) noexcept {
        return registry.find (id);
    }

    float p (int index) const noexcept {
        if (index < 0 || index >= ov80::kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load (std::memory_order_relaxed);
    }

    bool b (int index) const noexcept { return p (index) > 0.5f; }

    ParamIndex byId (const char* id) const noexcept {
        const auto it = indexById_.find (id);
        return it == indexById_.end() ? kInvalidParam : it->second;
    }

    struct LayerRefs {
        ParamIndex enabled = kInvalidParam, solo = kInvalidParam, mute = kInvalidParam;
        ParamIndex level = kInvalidParam, pan = kInvalidParam, fxSend = kInvalidParam;
        ParamIndex keyLow = kInvalidParam, keyHigh = kInvalidParam, glide = kInvalidParam;
        ParamIndex octave = kInvalidParam, detune = kInvalidParam;
        ParamIndex subOrIndex = kInvalidParam, shapeOrFold = kInvalidParam;
        ParamIndex waveform = kInvalidParam, filterType = kInvalidParam;
        ParamIndex cutoff = kInvalidParam, resonance = kInvalidParam, envAmount = kInvalidParam;
        ParamIndex drive = kInvalidParam;
        ParamIndex attack = kInvalidParam, decay = kInvalidParam, sustain = kInvalidParam,
                   release = kInvalidParam;
        ParamIndex arpEnabled = kInvalidParam, arpMode = kInvalidParam, arpRateDiv = kInvalidParam,
                   arpOctaves = kInvalidParam, arpGate = kInvalidParam, arpSwing = kInvalidParam,
                   arpStepCount = kInvalidParam;
        ParamIndex pwmRate = kInvalidParam, pwmDepth = kInvalidParam, ringMod = kInvalidParam,
                   ringModFreq = kInvalidParam, ringModDecay = kInvalidParam, keyTrack = kInvalidParam,
                   velocityToCutoff = kInvalidParam, pitchEnv = kInvalidParam;
    };

    void bindLayer (LayerRefs& r, int index) {
        const char letter = static_cast<char> ('a' + index);
        const auto id = [letter] (const char* field) {
            return std::string ("synth.") + letter + "." + field;
        };
        const auto bind = [this] (const std::string& key) { return findIn (params_, key); };

        r.enabled = bind (id ("enabled"));
        r.solo = bind (id ("solo"));
        r.mute = bind (id ("mute"));
        r.level = bind (id ("level"));
        r.pan = bind (id ("pan"));
        r.fxSend = bind (id ("fxsend"));
        r.keyLow = bind (id ("keylow"));
        r.keyHigh = bind (id ("keyhigh"));
        r.glide = bind (id ("glide"));
        r.octave = bind (id ("octave"));
        r.detune = bind (id ("detune"));
        r.subOrIndex = bind (id ("suborindex"));
        r.shapeOrFold = bind (id ("shapeorfold"));
        r.waveform = bind (id ("waveform"));
        r.filterType = bind (id ("filtertype"));
        r.cutoff = bind (id ("cutoff"));
        r.resonance = bind (id ("resonance"));
        r.envAmount = bind (id ("envamount"));
        r.drive = bind (id ("drive"));
        r.attack = bind (id ("attack"));
        r.decay = bind (id ("decay"));
        r.sustain = bind (id ("sustain"));
        r.release = bind (id ("release"));
        r.arpEnabled = bind (id ("arp.enabled"));
        r.arpMode = bind (id ("arp.mode"));
        r.arpRateDiv = bind (id ("arp.ratediv"));
        r.arpOctaves = bind (id ("arp.octaves"));
        r.arpGate = bind (id ("arp.gate"));
        r.arpSwing = bind (id ("arp.swing"));
        r.arpStepCount = bind (id ("arp.stepcount"));

        if (index == 0) {
            r.pwmRate = bind (id ("pwmrate"));
            r.pwmDepth = bind (id ("pwmdepth"));
            r.ringMod = bind (id ("ringmod"));
            r.ringModFreq = bind (id ("ringmodfreq"));
            r.ringModDecay = bind (id ("ringmoddecay"));
            r.keyTrack = bind (id ("keytrack"));
            r.pitchEnv = bind (id ("pitchenv"));
        } else if (index == 1) {
            r.keyTrack = bind (id ("keytrack"));
            r.velocityToCutoff = bind (id ("veltocutoff"));
        }
    }

    // ------------------------------------------------------------ note logic --
    struct VoiceSlot {
        overlay80::dsp::Cs80Voice voice;
        int note = -1;
        bool sustained = false;
        std::uint64_t age = 0;
        float detuneOffsetCents = 0.0f;
    };

    struct GrainSlot {
        overlay80::granular::GranularLayerProcessor voice;
        int note = -1;
        bool sustained = false;
        std::uint64_t age = 0;
    };

    struct WtSlot {
        overlay80::wt::WavetableVoice voice;
        int note = -1;
        bool sustained = false;
        std::uint64_t age = 0;
    };

    struct StringSlot {
        overlay80::stringmodel::StringLayerProcessor voice;
        juce::AudioBuffer<float> scratch;
        int note = -1;
        bool sustained = false;
        std::uint64_t age = 0;
    };

    void handleNoteOn (int note, float velocity) noexcept {
        lastVelocity_ = velocity;
        for (int i = 0; i < 4; ++i) {
            const auto layer = kSynthIds[static_cast<std::size_t>(i)];
            auto& arp = arps_[static_cast<std::size_t>(i)];
            if (arp.getConfig().enabled) {
                arp.noteOn (note, velocity);
            } else if (overlay80::combinator::CombinatorEngine::layerReceivesNote (combinatorBlock_,
                                                                                  layer, note)) {
                stopNote (layer, note, false);
                startNote (layer, note, velocity);
            }
        }
    }

    void handleNoteOff (int note) noexcept {
        for (int i = 0; i < 4; ++i) {
            arps_[static_cast<std::size_t>(i)].noteOff (note);
            stopNote (kSynthIds[static_cast<std::size_t>(i)], note, true);
        }
    }

    void handleMidi (std::uint8_t status, std::uint8_t data1, std::uint8_t data2) noexcept {
        const int type = status & 0xF0;

        if (type == 0x90 && data2 > 0) {
            handleNoteOn (data1, (float) data2 / 127.0f);
        } else if (type == 0x80 || (type == 0x90 && data2 == 0)) {
            handleNoteOff (data1);
        } else if (type == 0xB0) {
            switch (data1) {
                case 1: modWheel_ = (float) data2 / 127.0f; break;
                case 64: {
                    const bool down = data2 >= 64;
                    if (! down && sustainPedal_) releaseSustained();
                    sustainPedal_ = down;
                    break;
                }
                case 120:
                case 123: allNotesOff(); break;
                default: break;
            }
        } else if (type == 0xE0) {
            const int wheel = (int) data1 | ((int) data2 << 7);
            pitchBendSemitones_ = (float) (wheel - 8192) / 8192.0f * 2.0f;
        } else if (type == 0xA0) {
            for (auto& slot : voices_)
                if (slot.note == data1) slot.voice.setPressure ((float) data2 / 127.0f);
        } else if (type == 0xD0) {
            for (auto& slot : voices_) slot.voice.setPressure ((float) data1 / 127.0f);
        }
    }

    void allNotesOff() noexcept {
        const auto off = [] (auto& slots) {
            for (auto& slot : slots) {
                slot.voice.noteOff();
                slot.note = -1;
                slot.sustained = false;
            }
        };
        off (voices_);
        off (grainVoices_);
        off (wtVoices_);
        off (stringVoices_);
        for (auto& arp : arps_) arp.allNotesOff();
    }

    void releaseSustained() noexcept {
        const auto release = [] (auto& slots) {
            for (auto& slot : slots)
                if (slot.sustained) {
                    slot.voice.noteOff();
                    slot.note = -1;
                    slot.sustained = false;
                }
        };
        release (voices_);
        release (grainVoices_);
        release (wtVoices_);
        release (stringVoices_);
    }

    void startNote (overlay80::SynthId layer, int note, float velocity) noexcept {
        if (voiceMode_ != 0) stopAllVoicesForLayer (layer);
        const int stack = (voiceMode_ == 2 && layer == SynthId::A) ? 3 : 1;

        for (int i = 0; i < stack; ++i) {
            const float detune = stack > 1 ? (float) (i - 1) * 7.0f : 0.0f;
            switch (layer) {
                case SynthId::A: {
                    auto& slot = allocateVoice();
                    slot.note = note;
                    slot.sustained = false;
                    slot.detuneOffsetCents = detune;
                    slot.voice.noteOn (note, velocity);
                    break;
                }
                case SynthId::B: {
                    auto& slot = allocateWtVoice();
                    slot.note = note;
                    slot.sustained = false;
                    slot.voice.noteOn (note, velocity);
                    break;
                }
                case SynthId::C: {
                    auto& slot = allocateStringVoice();
                    slot.note = note;
                    slot.sustained = false;
                    slot.voice.noteOn (velocity);
                    break;
                }
                case SynthId::D: {
                    auto& slot = allocateGrainVoice();
                    slot.note = note;
                    slot.sustained = false;
                    slot.voice.noteOn (note, velocity);
                    break;
                }
            }
        }
    }

    void stopNote (overlay80::SynthId layer, int note, bool honorSustain) noexcept {
        const auto release = [note, honorSustain, this] (auto& slots) {
            for (auto& slot : slots) {
                if (slot.note == note && slot.voice.isActive()) {
                    if (honorSustain && sustainPedal_) {
                        slot.sustained = true;
                    } else {
                        slot.voice.noteOff();
                        slot.note = -1;
                    }
                }
            }
        };
        switch (layer) {
            case SynthId::A: release (voices_); break;
            case SynthId::B: release (wtVoices_); break;
            case SynthId::C: release (stringVoices_); break;
            case SynthId::D: release (grainVoices_); break;
        }
    }

    void stopAllVoicesForLayer (overlay80::SynthId layer) noexcept {
        const auto release = [] (auto& slots) {
            for (auto& slot : slots) {
                if (slot.voice.isActive()) slot.voice.noteOff();
                slot.note = -1;
                slot.sustained = false;
            }
        };
        switch (layer) {
            case SynthId::A: release (voices_); break;
            case SynthId::B: release (wtVoices_); break;
            case SynthId::C: release (stringVoices_); break;
            case SynthId::D: release (grainVoices_); break;
        }
    }

    VoiceSlot& allocateVoice() noexcept {
        for (auto& slot : voices_)
            if (! slot.voice.isActive()) {
                slot.age = ++voiceAge_;
                return slot;
            }
        auto* oldest = &voices_.front();
        for (auto& slot : voices_)
            if (slot.age < oldest->age) oldest = &slot;
        oldest->voice.reset();
        oldest->age = ++voiceAge_;
        return *oldest;
    }

    GrainSlot& allocateGrainVoice() noexcept {
        for (auto& slot : grainVoices_)
            if (! slot.voice.isActive()) {
                slot.age = ++grainVoiceAge_;
                return slot;
            }
        auto* oldest = &grainVoices_.front();
        for (auto& slot : grainVoices_)
            if (slot.age < oldest->age) oldest = &slot;
        oldest->voice.reset();
        oldest->age = ++grainVoiceAge_;
        return *oldest;
    }

    WtSlot& allocateWtVoice() noexcept {
        for (auto& slot : wtVoices_)
            if (! slot.voice.isActive()) {
                slot.age = ++wtVoiceAge_;
                return slot;
            }
        auto* oldest = &wtVoices_.front();
        for (auto& slot : wtVoices_)
            if (slot.age < oldest->age) oldest = &slot;
        oldest->voice.reset();
        oldest->age = ++wtVoiceAge_;
        return *oldest;
    }

    StringSlot& allocateStringVoice() noexcept {
        for (auto& slot : stringVoices_)
            if (! slot.voice.isActive()) {
                slot.age = ++stringVoiceAge_;
                return slot;
            }
        auto* oldest = &stringVoices_.front();
        for (auto& slot : stringVoices_)
            if (slot.age < oldest->age) oldest = &slot;
        oldest->voice.reset();
        oldest->age = ++stringVoiceAge_;
        return *oldest;
    }

    // -------------------------------------------------------- block parameter
    void pushParamsToEngines() noexcept {
        voiceMode_ = std::clamp ((int) std::lround (p (ov80::kMasterVoicemode)), 0, 2);
        applyWavetableBank (std::clamp ((int) std::lround (p (wtBank_)), 0, 3));

        auto& block = combinatorBlock_;
        const float modMorphX = modulation_.getModulated0to100 ("morph.x", p (ov80::kMorphX));
        const float modMorphY = modulation_.getModulated0to100 ("morph.y", p (ov80::kMorphY));

        block.params.masterVolume =
            modulation_.getModulated0to100 ("master.volume", p (ov80::kMasterVolume));
        block.params.masterTranspose =
            modulation_.getModulated0to100 ("master.transpose", p (ov80::kMasterTranspose));
        block.params.masterPitch =
            modulation_.getModulated0to100 ("master.pitch", p (ov80::kMasterPitch));
        block.params.morphX = modMorphX;
        block.params.morphY = modMorphY;

        for (int i = 0; i < 4; ++i) {
            const auto& l = layerRefs_[static_cast<std::size_t>(i)];
            auto& mixerLayer = block.layers[static_cast<std::size_t>(i)];
            mixerLayer.id = kSynthIds[static_cast<std::size_t>(i)];
            mixerLayer.enabled = p (l.enabled) >= 0.5f;
            mixerLayer.solo = p (l.solo) >= 0.5f;
            mixerLayer.mute = p (l.mute) >= 0.5f;
            mixerLayer.level = std::clamp (p (l.level), 0.0f, 100.0f);
            mixerLayer.pan = std::clamp (p (l.pan), 0.0f, 100.0f);
            mixerLayer.fxSend = std::clamp (p (l.fxSend), 0.0f, 100.0f);
            mixerLayer.keyLow = std::clamp ((int) p (l.keyLow), 0, 127);
            mixerLayer.keyHigh = std::clamp ((int) p (l.keyHigh), 0, 127);
            mixerLayer.glide = std::clamp (p (l.glide), 0.0f, 100.0f);
        }

        overlay80::combinator::CombinatorEngine::computeDerived (block);

        for (int i = 0; i < 4; ++i) {
            const auto& l = layerRefs_[static_cast<std::size_t>(i)];
            overlay80::arp::ArpConfig cfg;
            cfg.enabled = p (l.arpEnabled) >= 0.5f;
            cfg.mode = (overlay80::arp::ArpMode) std::clamp ((int) p (l.arpMode), 0, 5);
            cfg.rateDivIndex = std::clamp ((int) p (l.arpRateDiv), 0, 4);
            cfg.octaves = std::clamp ((int) std::lround (p (l.arpOctaves)), 1, 4);
            cfg.gate = p (l.arpGate);
            cfg.swing = p (l.arpSwing);
            cfg.stepCount = std::clamp ((int) std::lround (p (l.arpStepCount)), 4, 16);
            for (std::size_t s = 0; s < cfg.steps.size(); ++s) {
                const auto& slot = arpSteps_[static_cast<std::size_t>(i)][s];
                cfg.steps[s].active = slot.active.load (std::memory_order_relaxed);
                cfg.steps[s].semitone = slot.semitone.load (std::memory_order_relaxed);
                cfg.steps[s].accent = slot.accent.load (std::memory_order_relaxed);
            }
            arps_[static_cast<std::size_t>(i)].setConfig (cfg);
        }

        for (int i = 0; i < 2; ++i) {
            const auto src = i == 0 ? ModSourceId::LFO1 : ModSourceId::LFO2;
            const auto index = static_cast<std::size_t>(i);
            modulation_.setLfoNumbers (src, p (lfoRate_[index]), p (lfoPhase_[index]),
                                       p (lfoSync_[index]) >= 0.5f, (int) p (lfoShape_[index]));
        }

        for (int i = 0; i < 4; ++i)
            modulation_.setMacro (i, p (ov80::kMacroMacro1 + i));

        updateFxParams (modMorphX, modMorphY);
    }

    void updateFxParams (float morphX, float morphY) noexcept {
        (void) morphX;
        (void) morphY;

        // Cheap change detection: the params are atomics, so hash the FX slice.
        std::uint64_t hash = 1469598103934665603ull;
        for (const auto& entry : indexById_) {
            if (entry.first.rfind ("fx.", 0) != 0) continue;
            std::uint32_t bits = 0;
            const float value = p (entry.second);
            std::memcpy (&bits, &value, sizeof (bits));
            hash ^= bits;
            hash ^= static_cast<std::uint64_t>(entry.second);
            hash *= 1099511628211ull;
        }
        const bool modulationTouchesFx = modulation_.hasRoutingTargetPrefix ("fx.");
        if (! fxParamsDirty_.exchange (false, std::memory_order_relaxed) && hash == fxParamHash_
            && ! modulationTouchesFx && fxParamsApplied_)
            return;
        fxParamHash_ = hash;
        fxParamsApplied_ = true;

        const auto get = [this] (const char* key, float def) {
            const ParamIndex index = byId (key);
            return index == kInvalidParam ? def
                                          : modulation_.getModulated0to100 (key, p (index));
        };
        const auto getRaw = [this] (const char* key, float def) {
            const ParamIndex index = byId (key);
            return index == kInvalidParam ? def : p (index);
        };
        const auto getBool = [&getRaw] (const char* key, bool def) {
            return getRaw (key, def ? 1.0f : 0.0f) > 0.5f;
        };
        const auto getInt = [&getRaw] (const char* key, int def) {
            return (int) std::lround (getRaw (key, (float) def));
        };

        overlay80::fxrack::FxParams np;

        np.chorus.mode = getInt ("fx.chorus.mode", 2);
        np.chorus.rate = get ("fx.chorus.rate", 32.0f);
        np.chorus.depth = get ("fx.chorus.depth", 64.0f);
        np.chorus.spread = get ("fx.chorus.spread", 82.0f);
        np.chorus.mix = get ("fx.chorus.mix", 58.0f);
        np.chorus.feedback = get ("fx.chorus.feedback", 10.0f);
        np.chorus.width = get ("fx.chorus.width", 50.0f);

        np.phaser.stages = getInt ("fx.phaser.stages", 1);
        np.phaser.rate = get ("fx.phaser.rate", 28.0f);
        np.phaser.depth = get ("fx.phaser.depth", 56.0f);
        np.phaser.feedback = get ("fx.phaser.feedback", 42.0f);
        np.phaser.center = get ("fx.phaser.center", 54.0f);
        np.phaser.mix = get ("fx.phaser.mix", 44.0f);

        np.flanger.polarity = getInt ("fx.flanger.polarity", 1);
        np.flanger.rate = get ("fx.flanger.rate", 22.0f);
        np.flanger.depth = get ("fx.flanger.depth", 48.0f);
        np.flanger.manual = get ("fx.flanger.manual", 50.0f);
        np.flanger.resonance = get ("fx.flanger.resonance", 38.0f);
        np.flanger.mix = get ("fx.flanger.mix", 38.0f);

        np.tape.drive = get ("fx.tape.drive", 34.0f);
        np.tape.bias = get ("fx.tape.bias", 54.0f);
        np.tape.tone = get ("fx.tape.tone", 62.0f);
        np.tape.flutter = get ("fx.tape.flutter", 18.0f);
        np.tape.output = get ("fx.tape.output", 68.0f);
        np.tape.h2 = get ("fx.tape.h2", 0.0f);
        np.tape.h3 = get ("fx.tape.h3", 0.0f);
        np.tape.wow = get ("fx.tape.wow", 18.0f);
        np.tape.wowRate = get ("fx.tape.wowrate", 30.0f);
        np.tape.flutterRate = get ("fx.tape.flutterrate", 40.0f);
        np.tape.wear = get ("fx.tape.wear", 10.0f);
        np.tape.noise = get ("fx.tape.noise", 8.0f);
        np.tape.width = get ("fx.tape.width", 50.0f);
        np.tape.speed = get ("fx.tape.speed", 50.0f);
        np.tape.stop = get ("fx.tape.stop", 0.0f);
        np.tape.emphasis = getInt ("fx.tape.emphasis", 0);

        np.drift.rate = get ("fx.drift.rate", 24.0f);
        np.drift.wobble = get ("fx.drift.wobble", 32.0f);
        np.drift.stereo = get ("fx.drift.stereo", 58.0f);
        np.drift.age = get ("fx.drift.age", 40.0f);
        np.drift.mix = get ("fx.drift.mix", 35.0f);

        np.delay.sync = getBool ("fx.delay.sync", true);
        np.delay.time = get ("fx.delay.time", 45.0f);
        np.delay.feedback = get ("fx.delay.feedback", 42.0f);
        np.delay.hiCut = get ("fx.delay.hicut", 66.0f);
        np.delay.width = get ("fx.delay.width", 78.0f);
        np.delay.mix = get ("fx.delay.mix", 32.0f);
        np.delay.duck = get ("fx.delay.duck", 0.0f);
        np.delay.pingPong = getBool ("fx.delay.pingpong", false);
        np.delay.fbLow = get ("fx.delay.fblow", 0.0f);
        np.delay.fbHigh = get ("fx.delay.fbhigh", 100.0f);
        np.delay.modRate = get ("fx.delay.modrate", 20.0f);
        np.delay.modDepth = get ("fx.delay.moddepth", 20.0f);
        np.delay.output = get ("fx.delay.output", 50.0f);

        np.reverse.windowSize = getInt ("fx.reverse.windowsize", 1);
        np.reverse.window = get ("fx.reverse.window", 52.0f);
        np.reverse.smooth = get ("fx.reverse.smooth", 44.0f);
        np.reverse.pitch = get ("fx.reverse.pitch", 50.0f);
        np.reverse.feedback = get ("fx.reverse.feedback", 34.0f);
        np.reverse.mix = get ("fx.reverse.mix", 38.0f);

        np.glitch.mode = getInt ("fx.glitch.mode", 0);
        np.glitch.prob = get ("fx.glitch.prob", 35.0f);
        np.glitch.division = get ("fx.glitch.division", 50.0f);
        np.glitch.crush = get ("fx.glitch.crush", 28.0f);
        np.glitch.stutter = get ("fx.glitch.stutter", 42.0f);
        np.glitch.mix = get ("fx.glitch.mix", 32.0f);

        np.reverb.mode = getInt ("fx.reverb.mode", 0);
        np.reverb.plateModel = getInt ("fx.reverb.platemodel", 1);
        np.reverb.preDelay = get ("fx.reverb.predelay", 24.0f);
        np.reverb.decay = get ("fx.reverb.decay", 68.0f);
        np.reverb.size = get ("fx.reverb.size", 74.0f);
        np.reverb.damping = get ("fx.reverb.damping", 44.0f);
        np.reverb.mix = get ("fx.reverb.mix", 44.0f);
        np.reverb.drive = get ("fx.reverb.drive", 0.0f);
        np.reverb.lowCut = get ("fx.reverb.lowcut", 0.0f);
        np.reverb.highCut = get ("fx.reverb.highcut", 100.0f);
        np.reverb.tilt = get ("fx.reverb.tilt", 50.0f);
        np.reverb.width = get ("fx.reverb.width", 50.0f);
        np.reverb.modRate = get ("fx.reverb.modrate", 30.0f);
        np.reverb.modDepth = get ("fx.reverb.moddepth", 50.0f);
        np.reverb.output = get ("fx.reverb.output", 50.0f);
        np.reverb.modPost = getBool ("fx.reverb.modpost", true);
        np.reverb.eqOn = getBool ("fx.reverb.eqon", true);
        np.reverb.eqLowFreq = get ("fx.reverb.eqlowfreq", 35.0f);
        np.reverb.eqHighFreq = get ("fx.reverb.eqhighfreq", 72.0f);
        np.reverb.eqLowGain = get ("fx.reverb.eqlowgain", 50.0f);
        np.reverb.eqHighGain = get ("fx.reverb.eqhighgain", 50.0f);

        np.filter.type = getInt ("fx.filter.type", 0);
        np.filter.cutoff = get ("fx.filter.cutoff", 68.0f);
        np.filter.resonance = get ("fx.filter.resonance", 34.0f);
        np.filter.drive = get ("fx.filter.drive", 26.0f);
        np.filter.envFollow = get ("fx.filter.envfollow", 62.0f);
        np.filter.mix = get ("fx.filter.mix", 100.0f);
        np.filter.h2 = get ("fx.filter.h2", 0.0f);
        np.filter.h3 = get ("fx.filter.h3", 0.0f);
        np.filter.lfoShape = getInt ("fx.filter.lfoshape", 0);
        np.filter.lfoRate = get ("fx.filter.lforate", 30.0f);
        np.filter.lfoCutoff = get ("fx.filter.lfocutoff", 50.0f);
        np.filter.lfoReso = get ("fx.filter.lforeso", 50.0f);
        np.filter.seqSteps = getInt ("fx.filter.seqsteps", 16);
        np.filter.seqRate = get ("fx.filter.seqrate", 50.0f);
        np.filter.seqSmooth = get ("fx.filter.seqsmooth", 20.0f);
        np.filter.seqCutoff = get ("fx.filter.seqcutoff", 0.0f);
        for (int i = 0; i < 16; ++i) {
            const ParamIndex index = filterSeqStep_[static_cast<std::size_t>(i)];
            // Param ids are string literals (generated header), so data() is a
            // NUL-terminated key and this stays allocation-free.
            np.filter.seqValues[static_cast<std::size_t>(i)] =
                modulation_.getModulated0to100 (params_.info (index).id.data(), p (index));
        }

        np.eq.character = getInt ("fx.eq.character", 0);
        np.eq.lowGain = get ("fx.eq.lowgain", 56.0f);
        np.eq.lowMidGain = get ("fx.eq.lowmidgain", 47.0f);
        np.eq.highMidFreq = get ("fx.eq.highmidfreq", 58.0f);
        np.eq.highMidGain = get ("fx.eq.highmidgain", 54.0f);
        np.eq.highGain = get ("fx.eq.highgain", 60.0f);
        np.eq.output = get ("fx.eq.output", 52.0f);
        np.eq.h2 = get ("fx.eq.h2", 0.0f);
        np.eq.h3 = get ("fx.eq.h3", 0.0f);
        np.eq.lowFreq = get ("fx.eq.lowfreq", 30.0f);
        np.eq.lowMidFreq = get ("fx.eq.lowmidfreq", 30.0f);
        np.eq.highFreq = get ("fx.eq.highfreq", 50.0f);
        np.eq.lowQ = get ("fx.eq.lowq", 30.0f);
        np.eq.lowMidQ = get ("fx.eq.lowmidq", 30.0f);
        np.eq.highMidQ = get ("fx.eq.highmidq", 30.0f);
        np.eq.highQ = get ("fx.eq.highq", 30.0f);
        np.eq.hpfOn = getBool ("fx.eq.hpfon", false);
        np.eq.lpfOn = getBool ("fx.eq.lpfon", false);
        np.eq.msMode = getBool ("fx.eq.msmode", false);
        np.eq.hpfFreq = get ("fx.eq.hpffreq", 20.0f);
        np.eq.lpfFreq = get ("fx.eq.lpffreq", 80.0f);
        np.eq.lowShape = getInt ("fx.eq.lowshape", 1);
        np.eq.lowMidShape = getInt ("fx.eq.lowmidshape", 0);
        np.eq.highMidShape = getInt ("fx.eq.highmidshape", 0);
        np.eq.highShape = getInt ("fx.eq.highshape", 1);
        np.eq.band5Freq = get ("fx.eq.band5freq", 40.0f);
        np.eq.band5Gain = get ("fx.eq.band5gain", 50.0f);
        np.eq.band5Q = get ("fx.eq.band5q", 30.0f);
        np.eq.band6Freq = get ("fx.eq.band6freq", 60.0f);
        np.eq.band6Gain = get ("fx.eq.band6gain", 50.0f);
        np.eq.band6Q = get ("fx.eq.band6q", 30.0f);

        np.compressor.threshold = get ("fx.compressor.threshold", 62.0f);
        np.compressor.ratio = get ("fx.compressor.ratio", 38.0f);
        np.compressor.attack = get ("fx.compressor.attack", 30.0f);
        np.compressor.release = get ("fx.compressor.release", 46.0f);
        np.compressor.makeup = get ("fx.compressor.makeup", 54.0f);
        np.compressor.scHpf = get ("fx.compressor.schpf", 0.0f);
        np.compressor.mix = get ("fx.compressor.mix", 100.0f);
        np.compressor.knee = get ("fx.compressor.knee", 25.0f);

        for (int chainIndex = 0; chainIndex < 4; ++chainIndex) {
            auto& chain = *layerFx_[static_cast<std::size_t>(chainIndex)];
            chain.setParams (np);

            for (int u = 0; u < (int) overlay80::fxrack::FxUnit::Count; ++u) {
                const auto unit = static_cast<overlay80::fxrack::FxUnit>(u);
                chain.setUnitEnabled (unit, p (fxEnabled_[static_cast<std::size_t>(u)]) > 0.5f);

                for (int i = 0; i < 4; ++i)
                    chain.setUnitRoute (unit, kSynthIds[static_cast<std::size_t>(i)],
                                        p (fxRoute_[static_cast<std::size_t>(u)][static_cast<std::size_t>(i)]) > 0.5f);

                // One FX chain per layer: a unit routed to other layers only is
                // disabled on this chain (source processor behaviour).
                if (! chain.unitAllowsSource (unit, kSynthIds[static_cast<std::size_t>(chainIndex)]))
                    chain.setUnitEnabled (unit, false);
            }
        }
    }

    void applyWavetableBank (int bankIndex) noexcept {
        if (bankIndex == currentWtBank_) return;
        currentWtBank_ = bankIndex;
        const auto id = static_cast<overlay80::wt::WavetableBankId> (std::clamp (bankIndex, 0, 3));
        const auto* table = &wavetableBank_.get (id);
        for (auto& slot : wtVoices_) slot.voice.setTable (table);
    }

    void delayLayerForAlignment (int layerIndex, juce::AudioBuffer<float>& buffer, int numSamples) noexcept {
        const auto index = static_cast<std::size_t>(layerIndex);
        const int delay = layerAlignmentDelay_[index];
        if (delay <= 0 || numSamples <= 0) return;

        auto& line = layerAlignment_[index];
        for (int i = 0; i < numSamples; ++i) {
            for (int ch = 0; ch < 2; ++ch) {
                const float delayed = line.popSample (ch, static_cast<float> (delay), false);
                line.pushSample (ch, buffer.getSample (ch, i));
                buffer.setSample (ch, i, delayed);
            }
        }
    }

    // ------------------------------------------------------- layer params --
    overlay80::dsp::Cs80VoiceParams readLayerAParams() const noexcept {
        const auto& l = layerRefs_[0];
        overlay80::dsp::Cs80VoiceParams vp;

        vp.sawLevel = 0.0f;
        vp.pulseLevel = 0.0f;
        vp.triLevel = 0.0f;
        vp.sineLevel = 0.0f;

        switch ((int) p (l.waveform)) {
            case 0: vp.sawLevel = 0.7f; vp.pulseLevel = 0.3f; break;
            case 1: vp.sawLevel = 0.25f; vp.pulseLevel = 0.75f; break;
            case 2: vp.triLevel = 0.8f; break;
            case 3: vp.sineLevel = 0.8f; break;
            default: vp.sawLevel = 0.6f; break;
        }

        vp.sineLevel += p (l.subOrIndex) / 100.0f * 0.4f;
        vp.pulseWidth = 0.05f + p (l.shapeOrFold) / 100.0f * 0.9f;
        vp.drive = 1.0f + p (l.drive) / 100.0f * 8.0f;
        vp.detuneCents = p (l.detune) / 100.0f * 30.0f;
        vp.octaveSemitones = p (l.octave) * 12.0f;

        vp.glideSeconds = std::pow (p (l.glide) / 100.0f, 2.0f) * 2.0f;
        vp.pwmRateHz = 0.05f * std::pow (8.0f / 0.05f, p (l.pwmRate) / 100.0f);
        vp.pwmDepth = p (l.pwmDepth) / 100.0f * 0.8f;
        vp.ringModAmount = p (l.ringMod) / 100.0f;
        vp.ringModFreqHz = 20.0f * std::pow (2000.0f / 20.0f, p (l.ringModFreq) / 100.0f);
        vp.ringModDecay = 0.01f + std::pow (p (l.ringModDecay) / 100.0f, 2.0f) * 2.0f;
        vp.keyTrack = p (l.keyTrack) / 100.0f;
        vp.pitchEnvSemitones = p (l.pitchEnv) / 100.0f * 12.0f;

        vp.level = 1.0f;
        vp.pan = 0.0f;

        const auto cutoffBase = p (l.cutoff);
        const auto cutoff = modulation_.getModulated0to100 ("synth.a.cutoff", cutoffBase);
        const auto cutoffNorm = std::pow (std::clamp (cutoff / 100.0f, 0.0f, 1.0f), 0.6f);
        const auto cutoffHz = 45.0f * std::pow (18000.0f / 45.0f, cutoffNorm);

        switch ((int) p (l.filterType)) {
            case 2:
                vp.hpCutoffHz = cutoffHz * 0.6f;
                vp.lpCutoffHz = std::min (18000.0f, cutoffHz * 1.8f);
                break;
            case 3:
                vp.hpCutoffHz = cutoffHz;
                vp.lpCutoffHz = 18000.0f;
                break;
            default:
                vp.hpCutoffHz = 20.0f;
                vp.lpCutoffHz = cutoffHz;
                break;
        }

        vp.resonance = p (l.resonance) / 100.0f * 0.95f;
        vp.filterEnvOctaves = (p (l.envAmount) - 50.0f) / 50.0f * 5.0f;

        const auto attack = p (l.attack) / 100.0f;
        const auto decay = p (l.decay) / 100.0f;
        const auto release = p (l.release) / 100.0f;

        vp.ampAttack = 0.002f + attack * attack * 5.0f;
        vp.ampDecay = 0.01f + decay * decay * 8.0f;
        vp.ampSustain = 0.02f + p (l.sustain) / 100.0f * 0.98f;
        vp.ampRelease = 0.01f + release * release * 10.0f;

        vp.filterAttack = vp.ampAttack * 0.5f;
        vp.filterDecay = vp.ampDecay;
        vp.filterRelease = vp.ampRelease;
        vp.filterInitialLevel = 0.0f;
        vp.filterAttackLevel = 1.0f;
        return vp;
    }

    overlay80::wt::WavetableVoiceParams readLayerBParams() const noexcept {
        const auto& l = layerRefs_[1];
        overlay80::wt::WavetableVoiceParams p;

        p.framePosition = this->p (l.subOrIndex);
        p.shape = this->p (l.shapeOrFold);
        p.detune = this->p (l.detune);
        p.filterType = (int) this->p (l.filterType);
        p.cutoff = modulation_.getModulated0to100 ("synth.b.cutoff", this->p (l.cutoff));
        p.resonance = this->p (l.resonance);
        p.envAmount = this->p (l.envAmount);
        p.drive = this->p (l.drive);
        p.keyTrack = this->p (l.keyTrack);
        p.velocityToCutoff = this->p (l.velocityToCutoff);
        p.attack = this->p (l.attack);
        p.decay = this->p (l.decay);
        p.sustain = this->p (l.sustain);
        p.release = this->p (l.release);
        p.glide = this->p (l.glide);
        p.octave = this->p (l.octave);
        p.transposeSemitones =
            overlay80::combinator::CombinatorEngine::globalPitchOffset (combinatorBlock_);
        p.pitchBendSemitones = pitchBendSemitones_;
        p.level = 100.0f;
        p.pan = 50.0f;
        return p;
    }

    overlay80::stringmodel::StringLayerParams readLayerCParams() const noexcept {
        namespace str = overlay80::stringmodel;
        const auto& l = layerRefs_[2];
        str::StringLayerParams p;

        switch ((int) this->p (l.waveform)) {
            case 0: p.mode = str::StringMode::Bowed; break;
            case 2: p.mode = str::StringMode::Ensemble; break;
            case 5:
            default: p.mode = str::StringMode::Pluck; break;
        }

        p.damping = this->p (l.subOrIndex);
        p.harmonics = this->p (l.shapeOrFold);
        p.brightness = modulation_.getModulated0to100 ("synth.c.cutoff", this->p (l.cutoff));
        p.body = this->p (l.resonance);
        p.excite = this->p (l.drive);
        p.chorus = this->p (l.detune);
        p.tension = this->p (l.glide);
        p.decay = this->p (l.decay);
        p.level = 100.0f;
        return p;
    }

    overlay80::granular::GranularLayerParams readLayerDParams() const noexcept {
        namespace gran = overlay80::granular;
        const auto& l = layerRefs_[3];
        gran::GranularLayerParams p;

        const int waveformIndex = (int) this->p (l.waveform);
        p.waveformIndex = waveformIndex;
        switch (waveformIndex) {
            case 0: p.sourceMode = gran::SourceMode::Pad; break;
            case 3: p.sourceMode = gran::SourceMode::Air; break;
            case 6: p.sourceMode = gran::SourceMode::Grain; break;
            default:
                p.sourceMode = (waveformIndex == 2 || waveformIndex == 5) ? gran::SourceMode::Pad
                                                                         : gran::SourceMode::Grain;
                break;
        }

        switch ((int) this->p (l.filterType)) {
            case 1: p.filterMode = gran::FilterMode::LowPass12; break;
            case 2: p.filterMode = gran::FilterMode::BandPass12; break;
            case 3: p.filterMode = gran::FilterMode::HighPass12; break;
            default: p.filterMode = gran::FilterMode::LowPass24; break;
        }

        p.density = modulation_.getModulated0to100 ("synth.d.suborindex", this->p (l.subOrIndex));
        p.shimmer = modulation_.getModulated0to100 ("synth.d.shapeorfold", this->p (l.shapeOrFold));
        p.cutoff = modulation_.getModulated0to100 ("synth.d.cutoff", this->p (l.cutoff));
        p.drift = this->p (l.detune);
        p.resonance = this->p (l.resonance);
        p.envAmount = this->p (l.envAmount);
        p.drive = this->p (l.drive);
        p.attack = this->p (l.attack);
        p.decay = this->p (l.decay);
        p.sustain = this->p (l.sustain);
        p.release = this->p (l.release);
        p.glide = this->p (l.glide);
        p.octave = this->p (l.octave);

        p.grainSize = this->p (grainSize_);
        p.spray = this->p (grainSpray_);
        p.reverse = this->p (grainReverse_);
        p.windowShape = (int) this->p (grainWindow_);
        p.pitchJitter = this->p (grainPitchJitter_);
        p.width = this->p (grainWidth_);
        p.scan = this->p (grainScan_);
        p.probability = this->p (grainProbability_);
        p.freeze = this->p (grainFreeze_) >= 0.5f;

        p.transposeSemitones =
            overlay80::combinator::CombinatorEngine::globalPitchOffset (combinatorBlock_);
        p.pitchBendSemitones = pitchBendSemitones_;
        p.level = 100.0f;
        p.pan = 50.0f;
        return p;
    }

    // ------------------------------------------------------------- helpers --
    // Every number in a free-form payload; separators are skipped.
    static std::vector<float> parseNumbers (std::string_view text) {
        std::vector<float> out;
        const char* cursor = text.data();
        const char* const end = cursor + text.size();
        while (cursor < end) {
            char* next = nullptr;
            const float value = std::strtof (cursor, &next);
            if (next == cursor) {
                ++cursor;
                continue;
            }
            out.push_back (value);
            cursor = next;
        }
        return out;
    }

    static std::vector<std::string> split (std::string_view text, char separator) {
        std::vector<std::string> parts;
        std::size_t start = 0;
        for (;;) {
            const auto pos = text.find (separator, start);
            if (pos == std::string_view::npos) {
                parts.emplace_back (text.substr (start));
                break;
            }
            parts.emplace_back (text.substr (start, pos - start));
            start = pos + 1;
        }
        return parts;
    }

    static std::string jsonEscaped (std::string_view text) {
        std::string out;
        out.reserve (text.size() + 8);
        for (const char c : text) {
            if (c == '"' || c == '\\') {
                out += '\\';
                out += c;
            } else if (static_cast<unsigned char>(c) < 0x20) {
                out += ' ';
            } else {
                out += c;
            }
        }
        return out;
    }

    // ------------------------------------------------------------- members --
    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;
    std::unordered_map<std::string_view, ParamIndex> indexById_;
    std::array<std::atomic<float>, ov80::kNumParams> targets_{};

    double sampleRate_ = kDefaultSampleRate;
    int maxBlockSize_ = kDefaultBlockSize;
    int reportedLatency_ = 0;

    overlay80::combinator::CombinatorRuntime combinatorBlock_;
    overlay80::mod::ModulationEngine modulation_;

    std::array<overlay80::arp::ArpEngine, 4> arps_;
    std::array<std::unique_ptr<overlay80::fxrack::FxRackEngine>, 4> layerFx_{
        std::make_unique<overlay80::fxrack::FxRackEngine>(),
        std::make_unique<overlay80::fxrack::FxRackEngine>(),
        std::make_unique<overlay80::fxrack::FxRackEngine>(),
        std::make_unique<overlay80::fxrack::FxRackEngine>()};

    struct ArpStepSlot {
        std::atomic<int> semitone{0};
        std::atomic<bool> active{true};
        std::atomic<bool> accent{false};
    };
    std::array<std::array<ArpStepSlot, 16>, 4> arpSteps_{};

    std::array<LayerRefs, 4> layerRefs_{};

    // Indices of runtime-built parameter keys, resolved once in the constructor.
    ParamIndex wtBank_ = kInvalidParam;
    std::array<ParamIndex, 2> lfoRate_{};
    std::array<ParamIndex, 2> lfoPhase_{};
    std::array<ParamIndex, 2> lfoSync_{};
    std::array<ParamIndex, 2> lfoShape_{};
    std::array<ParamIndex, 12> fxEnabled_{};
    std::array<std::array<ParamIndex, 4>, 12> fxRoute_{};
    std::array<ParamIndex, 16> filterSeqStep_{};
    ParamIndex grainSize_ = kInvalidParam, grainSpray_ = kInvalidParam,
               grainReverse_ = kInvalidParam, grainWindow_ = kInvalidParam,
               grainPitchJitter_ = kInvalidParam, grainWidth_ = kInvalidParam,
               grainScan_ = kInvalidParam, grainProbability_ = kInvalidParam,
               grainFreeze_ = kInvalidParam;
    std::array<int, 4> layerLatencySamples_{0, 0, 0, 0};
    std::array<int, 4> layerAlignmentDelay_{0, 0, 0, 0};
    std::array<juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear>, 4>
        layerAlignment_;

    std::array<VoiceSlot, kMaxVoices> voices_;
    std::uint64_t voiceAge_ = 0;
    std::array<GrainSlot, kMaxVoices> grainVoices_;
    std::uint64_t grainVoiceAge_ = 0;
    std::array<WtSlot, kMaxVoices> wtVoices_;
    std::uint64_t wtVoiceAge_ = 0;
    std::array<StringSlot, kMaxVoices> stringVoices_;
    std::uint64_t stringVoiceAge_ = 0;

    overlay80::wt::WavetableBank wavetableBank_;

    juce::AudioBuffer<float> layerBuffer_, masterBus_;
    std::array<juce::AudioBuffer<float>, 4> layerFxBus_;

    int voiceMode_ = 0;
    int currentWtBank_ = -1;
    bool sustainPedal_ = false;
    float pitchBendSemitones_ = 0.0f;
    float modWheel_ = 0.0f;
    float lastVelocity_ = 0.8f;

    std::atomic<bool> fxParamsDirty_{true};
    std::uint64_t fxParamHash_ = 0;
    bool fxParamsApplied_ = false;

    static constexpr std::array<overlay80::SynthId, 4> kSynthIds{
        overlay80::SynthId::A, overlay80::SynthId::B, overlay80::SynthId::C, overlay80::SynthId::D};

    static constexpr std::array<const char*, 12> fxUnitNames_{
        "chorus", "phaser", "flanger", "tape", "drift", "delay",
        "reverse", "glitch", "reverb", "filter", "eq", "compressor"};
};

} // namespace opk::plugins
