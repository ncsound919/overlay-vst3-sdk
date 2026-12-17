#pragma once

// MPC 3000 on OPK.
//
// The MPC3000 VST3 (E:\VST PLUGINS\MPC3000, source\plugin) is a JUCE processor
// around the JUCE-free `mpc3000_engine` (source\engine): a sampler/sequencer/
// mixer with an MPC3000 output-stage model, plus a V53/panel/DSP hardware
// emulation. This port wraps that engine with `opk::Plugin` and keeps the
// plugin's host-visible parameter surface (54 parameters, the same curated
// list as MPC3000AudioProcessor::createHostParameters).
//
// The engine is vendored byte-identical in `src/mpc3000` (see PROVENANCE.md)
// and used unmodified. The VST3 plugin's JUCE-only features - the standalone
// DAW shell, the WebView2 editor, VST3 hosting of third-party synths/effects,
// MIDI learn, and the MPC file import/export UI - are out of scope; the spec
// `specs/mpc-3000.md` records each one and why.
//
// Threading: `paramChanged` only stores an atomic target and sets a dirty bit;
// the audio thread applies the values to the engine at the start of `process`.
// `prepare`/`reset`/`loadState` run with audio suspended and talk to the
// engine directly.

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "opk_params.generated.h"

#include "HostedVst3.h"
#include "mpc3000/engine_host.h"
#include "mpc3000/parameters.h"
#include "mpc3000/peaks.h"
#include "mpc3000/synths/ChipString.hpp"

namespace opk::plugins {

class Mpc3000Plugin final : public Plugin {
  public:
    // params.json order (codegen emits the same order). Permanent.
    enum Param : int {
        kMasterGain = 0,
        kMasterMix,
        kMasterCharacter,
        kFilterMode,
        kProgramTranspose,
        kProgramTune,
        kSeqSwing,
        kSeqStrength,
        kCompThreshold,
        kCompRatio,
        kCompAttack,
        kCompRelease,
        kSatDrive,
        kSatTone,
        kSatMix,
        kEqLow,
        kEqMid,
        kEqHigh,
        kDelayTime,
        kDelayFeedback,
        kDelayMix,
        kDelayWidth,
        kLimiterCeiling,
        kLimiterRelease,
        kChorusRate,
        kChorusDepth,
        kChorusMix,
        kPhaserRate,
        kPhaserDepth,
        kPhaserFeedback,
        kReverbSize,
        kReverbDecay,
        kReverbMix,
        kFxFilterCutoff,
        kFxFilterReso,
        kCrushBits,
        kCrushRate,
        kCrushMix,
        kOutstageDrive,
        kOutstageReconFc,
        kOutstageDeemphasis,
        kOutstageNoise,
        kOutstageCrosstalk,
        kOutstageOsFactor,
        kMixMasterGain,
        kMixMasterPan,
        kMixCh1Gain, // mix.ch-1.gain .. mix.ch-8.gain
        kMixCh8Gain = kMixCh1Gain + 7,
        kNumParams,
    };

    // Engine ParameterStore ids in params.json order. Only two differ from the
    // OPK id: OPK ids are lowercase by rule, the engine keeps its camelCase.
    static constexpr std::array<const char*, kNumParams> kEngineIds = {
        "master.gain", "master.mix", "master.character", "filter.mode",
        "program.transpose", "program.tune", "seq.swing", "seq.strength",
        "fx.comp.threshold", "fx.comp.ratio", "fx.comp.attack", "fx.comp.release",
        "fx.sat.drive", "fx.sat.tone", "fx.sat.mix",
        "fx.eq.low", "fx.eq.mid", "fx.eq.high",
        "fx.delay.time", "fx.delay.feedback", "fx.delay.mix", "fx.delay.width",
        "fx.limiter.ceiling", "fx.limiter.release",
        "fx.chorus.rate", "fx.chorus.depth", "fx.chorus.mix",
        "fx.phaser.rate", "fx.phaser.depth", "fx.phaser.feedback",
        "fx.reverb.size", "fx.reverb.decay", "fx.reverb.mix",
        "fx.filter.cutoff", "fx.filter.reso",
        "fx.crush.bits", "fx.crush.rate", "fx.crush.mix",
        "outstage.drive", "outstage.reconFc", "outstage.deemphasis", "outstage.noise",
        "outstage.crosstalk", "outstage.osFactor",
        "mix.master.gain", "mix.master.pan",
        "mix.ch-1.gain", "mix.ch-2.gain", "mix.ch-3.gain", "mix.ch-4.gain",
        "mix.ch-5.gain", "mix.ch-6.gain", "mix.ch-7.gain", "mix.ch-8.gain",
    };

    Mpc3000Plugin() {
        static_assert(opk::generated::kMpc3000Params.size() ==
                          static_cast<std::size_t>(kNumParams),
                      "params.json and the Param enum are out of sync");
        opk::generated::registerMpc3000Params(params_);
        opk::generated::registerMpc3000Meters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        meterVoices_ = meters_.find("voices");

        const auto& store = engineHost_.engine().params();
        for (int i = 0; i < kNumParams; ++i) {
            engineIds_[static_cast<std::size_t>(i)] = kEngineIds[static_cast<std::size_t>(i)];
            engineSpecs_[static_cast<std::size_t>(i)] = store.find(engineIds_[static_cast<std::size_t>(i)]);
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                       std::memory_order_relaxed);
        }
        noteRoute_.fill(-1);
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
    // MIDI-learned CC moves are audio-thread writes; the adapter drains them
    // and reports each one to the host and the editor.
    ParamChangeQueue* paramChanges() noexcept override { return &paramChanges_; }

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlock_ = std::max(1, context.maxBlockSize);
        engineHost_.prepare(sampleRate_);
        // The render scratch is sized once here; process() chunks anything
        // larger than this so a host that ignores maxBlockSize cannot overflow.
        scratch_.assign(static_cast<std::size_t>(maxBlock_) * 2, 0.0f);
        hostLeft_.assign(static_cast<std::size_t>(maxBlock_), 0.0f);
        hostRight_.assign(static_cast<std::size_t>(maxBlock_), 0.0f);
        // The engine appends MIDI-out events during render (pad/melodic notes).
        // The original processor drains them per block to route hosted VST3s;
        // they also feed the sequenced hosted instrument, so keep the buffer.
        midiOutScratch_.reserve(256);
        prepareHosted();
        reset();
    }

    void reset() override {
        engineHost_.engine().reset();
        noteRoute_.fill(-1);
        // Cancel any slew in flight; bindings stay (reset is not "clear map").
        for (AutomationSlot& slot : automation_) {
            slot.target = -1.0f;
            slot.targetWasIdle = true;
        }
        engineDelayL_.clear();
        engineDelayR_.clear();
        instDelayL_.clear();
        instDelayR_.clear();
        // Mirror every OPK value into the engine (reset() keeps the parameter
        // store, but pad programs and the mixer are rebuilt from defaults).
        for (int i = 0; i < kNumParams; ++i) applyToEngine(i);
        dirty_.store(0, std::memory_order_relaxed);
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    int latencySamples() const override {
        const int engineLatency = engineHost_.engine().getLatencySamples();
        // Engine and hosted instrument are parallel branches: the slower one
        // sets the branch latency; the serial effect chain adds on top.
        const int branch = std::max(engineLatency, hosted_.instrumentLatencySamples());
        return branch + hosted_.effectLatencySamples();
    }

    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;
        const int frames = audio.numFrames;
        if (frames <= 0) return;

        for (int channel = 0; channel < audio.numChannels; ++channel) {
            if (audio.channels[channel] != nullptr) {
                std::fill_n(audio.channels[channel], frames, 0.0f);
            }
        }

        // The message thread may be importing a file or restoring state; a
        // try-lock keeps the audio thread from ever waiting on it.
        const AudioTryGuard engineGuard(engineGate_);
        if (!engineGuard.locked()) return;

        // 1. Host automation: store plain values, note which ones to apply.
        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams && std::isfinite(event.value)) {
                const ParamIndex index = event.param;
                targets_[static_cast<std::size_t>(index)].store(
                    params_.info(index).clamp(params_.denormalise(index, event.value)),
                    std::memory_order_relaxed);
                dirty_.fetch_or(1ull << static_cast<unsigned>(index), std::memory_order_relaxed);
            }
        }

        // 1b. MIDI CC automation / learn: controllers teach an armed mapping
        //     and drive their mapped parameters (same block, before the engine
        //     applies dirty values).
        applyCcAutomation(events, frames);

        // 2. Apply queued parameter changes to the engine.
        std::uint64_t bits = dirty_.exchange(0, std::memory_order_acquire);
        while (bits != 0) {
            const int index = static_cast<int>(std::countr_zero(bits));
            bits &= bits - 1;
            applyToEngine(index);
        }

        // 3. Host transport -> engine transport (the standalone/UI transport
        //    that drove the original plugin is out of scope).
        auto& engine = engineHost_.engine();
        auto& transport = engine.transport();
        if (context.transport.bpm > 0.0) transport.tempo = context.transport.bpm;
        transport.playing = context.transport.playing;
        if (context.transport.playing) transport.positionBeats = context.transport.ppqPosition;

        // 4. Notes and MIDI.
        for (const Event& event : events) {
            switch (event.type) {
                case EventType::NoteOn:
                    noteOn(event.note, event.value);
                    break;
                case EventType::NoteOff:
                    noteOff(event.note);
                    break;
                case EventType::Midi:
                    handleMidi(event.midi);
                    break;
                default:
                    break;
            }
        }

        // 5. Render in scratch-sized chunks into the host buffers.
        const int capacity = static_cast<int>(scratch_.size() / 2);
        if (capacity <= 0) return;
        float* left = audio.channels[0];
        float* right = audio.numChannels > 1 ? audio.channels[1] : nullptr;
        if (left == nullptr) return;

        int offset = 0;
        int remaining = frames;
        while (remaining > 0) {
            const int chunk = std::min(remaining, capacity);
            engineHost_.processBlock(scratch_.data(), chunk);
            engineHost_.engine().collectMidiOut(midiOutScratch_); // no hosted instruments: discard
            for (int i = 0; i < chunk; ++i) {
                const float l = scratch_[static_cast<std::size_t>(i) * 2];
                const float r = scratch_[static_cast<std::size_t>(i) * 2 + 1];
                left[offset + i] = l;
                if (right != nullptr) right[offset + i] = r;
                else left[offset + i] = 0.5f * (l + r); // mono host: downmix
            }
            offset += chunk;
            remaining -= chunk;
        }

        // 5b. Hosted VST3s: parallel hosted instrument (summed with the engine
        //     branch, latency aligned) and the serial effect chain.
        processHosted(context, left, right, frames, events);

        // 6. Meters and scope.
        float peakL = 0.0f;
        float peakR = 0.0f;
        for (int i = 0; i < frames; ++i) {
            const float l = left[i];
            const float r = right != nullptr ? right[i] : left[i];
            peakL = std::max(peakL, std::fabs(l));
            peakR = std::max(peakR, std::fabs(r));
            scope_.write(l, r);
        }
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1.0e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1.0e-6f)));
        meters_.setValue(meterVoices_, static_cast<float>(engine.activeVoiceCount()));
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        // Same contract as the original HostParam::setValue: NaN never reaches
        // the engine or the stored value.
        if (index < 0 || index >= kNumParams || !std::isfinite(plainValue)) return;
        targets_[static_cast<std::size_t>(index)].store(params_.info(index).clamp(plainValue),
                                                       std::memory_order_relaxed);
        dirty_.fetch_or(1ull << static_cast<unsigned>(index), std::memory_order_release);
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // Payload v1:
    //   u32 magic "MP31" | u32 version | u32 count |
    //   count x (u64 stableId, f32 plain) |
    //   f64 tempo | f64 swing | f64 positionBeats | u8 playing | u8 playModeSong |
    //   u8 loopEnabled | f64 loopStart | f64 loopEnd | string activePatternId |
    //   string activeSynth | string chipPatchText | string projectSnapshot
    // The project snapshot carries pads, mappings, programs, sequencer and the
    // engine parameter store; the explicit fields above are the ones the
    // original MPC3 chunk saved outside it.
    void saveState(StateWriter& writer) const override {
        const MessageGuard guard(engineGate_);
        writer.writeU32(kStateMagic);
        writer.writeU32(kStateVersion);
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }

        const auto& engine = engineHost_.engine();
        const auto& transport = engine.transport();
        writer.writeF64(transport.tempo);
        writer.writeF64(transport.swing);
        writer.writeF64(transport.positionBeats);
        writer.writeU8(transport.playing ? 1 : 0);
        writer.writeU8(transport.playModeSong ? 1 : 0);
        writer.writeU8(transport.loopEnabled ? 1 : 0);
        writer.writeF64(transport.loopStartBeat);
        writer.writeF64(transport.loopEndBeat);
        writer.writeString(transport.activePatternId);
        writer.writeString(engine.activeSynth());
        const cs::Synth* synth = engine.chipStringSynth();
        writer.writeString(synth != nullptr ? synth->toText() : std::string());
        writer.writeString(engine.saveProjectSnapshot());

        // Trailing MIDI-learn section (absent in payloads written before it).
        std::uint32_t mapped = 0;
        for (const AutomationSlot& slot : automation_) {
            if (slot.cc.load(std::memory_order_relaxed) >= 0) ++mapped;
        }
        writer.writeU32(mapped);
        for (int i = 0; i < kNumParams; ++i) {
            const AutomationSlot& slot = automation_[static_cast<std::size_t>(i)];
            const int cc = slot.cc.load(std::memory_order_relaxed);
            if (cc < 0) continue;
            writer.writeU64(params_.stableId(i));
            writer.writeU8(static_cast<std::uint8_t>(cc));
            writer.writeF32(slot.minV.load(std::memory_order_relaxed));
            writer.writeF32(slot.maxV.load(std::memory_order_relaxed));
            writer.writeF32(slot.slewMs.load(std::memory_order_relaxed));
        }

        // Hosted VST3 chain (effects + instrument).
        hosted_.writeState(writer);
    }

    bool loadState(StateReader& reader) override {
        const MessageGuard guard(engineGate_);
        std::uint32_t magic = 0;
        std::uint32_t version = 0;
        std::uint32_t count = 0;
        if (!reader.readU32(magic) || magic != kStateMagic) return false;
        if (!reader.readU32(version) || version == 0 || version > kStateVersion) return false;
        if (!reader.readU32(count) || count > static_cast<std::uint32_t>(opk::kMaxParams)) return false;

        std::array<float, kNumParams> restored{};
        for (int i = 0; i < kNumParams; ++i) {
            restored[static_cast<std::size_t>(i)] =
                targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed);
        }
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float value = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(value)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam && std::isfinite(value)) {
                restored[static_cast<std::size_t>(index)] = params_.info(index).clamp(value);
            }
        }

        double tempo = 0.0;
        double swing = 0.0;
        double positionBeats = 0.0;
        std::uint8_t playing = 0;
        std::uint8_t playModeSong = 0;
        std::uint8_t loopEnabled = 0;
        double loopStart = 0.0;
        double loopEnd = 0.0;
        std::string_view activePatternId;
        std::string_view activeSynth;
        std::string_view patchText;
        std::string_view snapshot;
        if (!reader.readF64(tempo) || !reader.readF64(swing) || !reader.readF64(positionBeats) ||
            !reader.readU8(playing) || !reader.readU8(playModeSong) || !reader.readU8(loopEnabled) ||
            !reader.readF64(loopStart) || !reader.readF64(loopEnd) ||
            !reader.readString(activePatternId) || !reader.readString(activeSynth) ||
            !reader.readString(patchText) || !reader.readString(snapshot)) {
            return false;
        }

        // Sanitize before anything reaches the transport: a zero tempo freezes
        // the sequencer, a negative one runs the playhead backwards.
        auto& engine = engineHost_.engine();
        if (!snapshot.empty()) {
            std::string error;
            (void)engine.loadProjectSnapshot(std::string(snapshot), &error);
        }

        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(restored[static_cast<std::size_t>(i)],
                                                       std::memory_order_relaxed);
            applyToEngine(i);
        }
        dirty_.store(0, std::memory_order_relaxed);

        auto& transport = engine.transport();
        transport.tempo = (std::isfinite(tempo) && tempo > 0.0) ? tempo : 92.0;
        transport.swing = std::isfinite(swing) ? std::clamp(swing, 0.0, 100.0) : 50.0;
        transport.positionBeats = std::isfinite(positionBeats) ? positionBeats : 0.0;
        transport.playing = playing != 0;
        transport.playModeSong = playModeSong != 0;
        transport.loopEnabled = loopEnabled != 0;
        const double a = std::isfinite(loopStart) ? loopStart : 0.0;
        const double b = std::isfinite(loopEnd) ? loopEnd : a;
        transport.loopStartBeat = std::min(a, b);
        transport.loopEndBeat = std::max(a, b);
        transport.activePatternId.assign(activePatternId.data(), activePatternId.size());

        if (!activeSynth.empty()) engine.setActiveSynth(std::string(activeSynth));
        if (cs::Synth* synth = engine.chipStringSynth(); synth != nullptr && !patchText.empty()) {
            std::string error;
            synth->fromText(std::string(patchText), &error);
        }

        // Trailing MIDI-learn section: reset first so a payload without the
        // section clears the previous map, then read whatever is there.
        learning_.store(-1, std::memory_order_relaxed);
        for (AutomationSlot& slot : automation_) {
            slot.cc.store(-1, std::memory_order_relaxed);
            slot.minV.store(0.0f, std::memory_order_relaxed);
            slot.maxV.store(1.0f, std::memory_order_relaxed);
            slot.slewMs.store(0.0f, std::memory_order_relaxed);
            slot.target = -1.0f;
            slot.targetWasIdle = true;
        }
        if (reader.remaining() >= 4) {
            std::uint32_t mapCount = 0;
            if (!reader.readU32(mapCount) || mapCount > static_cast<std::uint32_t>(kNumParams)) {
                return false;
            }
            for (std::uint32_t n = 0; n < mapCount; ++n) {
                std::uint64_t id = 0;
                std::uint8_t cc = 0;
                float lo = 0.0f;
                float hi = 1.0f;
                float slew = 0.0f;
                if (!reader.readU64(id) || !reader.readU8(cc) || !reader.readF32(lo) ||
                    !reader.readF32(hi) || !reader.readF32(slew)) {
                    return false;
                }
                const ParamIndex index = params_.find(id);
                if (index == kInvalidParam || cc > 127) continue;
                AutomationSlot& slot = automation_[static_cast<std::size_t>(index)];
                slot.cc.store(static_cast<int>(cc), std::memory_order_relaxed);
                const float loClamped = std::clamp(std::isfinite(lo) ? lo : 0.0f, 0.0f, 1.0f);
                const float hiClamped = std::clamp(std::isfinite(hi) ? hi : 1.0f, 0.0f, 1.0f);
                slot.minV.store(std::min(loClamped, hiClamped), std::memory_order_relaxed);
                slot.maxV.store(std::max(loClamped, hiClamped), std::memory_order_relaxed);
                slot.slewMs.store(std::clamp(std::isfinite(slew) ? slew : 0.0f, 0.0f, 2000.0f),
                                   std::memory_order_relaxed);
            }
        }

        // Hosted VST3 chain (absent in payloads written before hosting).
        if (reader.remaining() > 0) {
            if (!hosted_.readState(reader)) return false;
            ensureDelayCapacity();
        } else {
            hosted_.clear();
        }
        return true;
    }

    // Engine access for the tests (thread contract: message thread only while
    // the plugin is not processing, exactly like the original processor's
    // engine() accessor).
    mpc3000::Engine& engine() noexcept { return engineHost_.engine(); }
    const mpc3000::Engine& engine() const noexcept { return engineHost_.engine(); }

    // Optional plugin-specific UI payload: what is loaded in the sampler, and
    // the MIDI-learn map the AutomationPanel widget reads.
    std::string uiStateJson() override {
        const auto& engine = engineHost_.engine();
        int mapped = 0;
        for (const auto& mapping : engine.padMappings()) {
            if (mapping.slot >= 0) ++mapped;
        }
        std::string out = "{\"activeSynth\":\"";
        out += engine.activeSynth();
        out += "\",\"slots\":";
        out += std::to_string(engine.slots().size());
        out += ",\"mappedPads\":";
        out += std::to_string(mapped);
        out += ",\"tempo\":";
        char tempo[32];
        std::snprintf(tempo, sizeof(tempo), "%.2f", engine.transport().tempo);
        out += tempo;
        out += ",\"automation\":{";
        bool first = true;
        for (int i = 0; i < kNumParams; ++i) {
            const AutomationSlot& slot = automation_[static_cast<std::size_t>(i)];
            const int cc = slot.cc.load(std::memory_order_relaxed);
            if (cc < 0) continue;
            if (!first) out += ',';
            first = false;
            out += '"';
            out += params_.info(i).id;
            out += "\":{\"cc\":";
            out += std::to_string(cc);
            out += ",\"min\":";
            appendJsonFloat(out, slot.minV.load(std::memory_order_relaxed));
            out += ",\"max\":";
            appendJsonFloat(out, slot.maxV.load(std::memory_order_relaxed));
            out += ",\"slew\":";
            appendJsonFloat(out, slot.slewMs.load(std::memory_order_relaxed));
            out += '}';
        }
        out += "},\"learning\":";
        const int learning = learning_.load(std::memory_order_relaxed);
        if (learning >= 0 && learning < kNumParams) {
            out += '"';
            out += params_.info(learning).id;
            out += '"';
        } else {
            out += "null";
        }
        out += ",\"host\":";
        appendHostJson(out);
        out += '}';
        return out;
    }

    // File actions from the surface: import an MPC/audio file through the
    // engine's own importer (the JUCE-side MpcImporter is out of scope).
    // Message thread; the engine gate keeps the audio thread out while the
    // engine mutates (the audio thread renders silence instead of blocking).
    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        if (actionId == "automation.learn") {
            const ParamIndex index = params_.find(payload);
            learning_.store(index, std::memory_order_relaxed);
            return uiStateJson();
        }
        if (actionId == "automation.clear") {
            const ParamIndex index = params_.find(payload);
            if (index != kInvalidParam) {
                AutomationSlot& slot = automation_[static_cast<std::size_t>(index)];
                slot.cc.store(-1, std::memory_order_relaxed);
                slot.minV.store(0.0f, std::memory_order_relaxed);
                slot.maxV.store(1.0f, std::memory_order_relaxed);
                slot.slewMs.store(0.0f, std::memory_order_relaxed);
            }
            return uiStateJson();
        }
        if (actionId == "automation.set") {
            applyAutomationPayload(payload);
            return uiStateJson();
        }
        // VST3 hosting: scan a folder, load/unload effects and the instrument.
        if (actionId.rfind("host.", 0) == 0) {
            const MessageGuard guard(engineGate_); // audio thread skips while the chain changes
            std::string error;
            if (actionId == "host.scan") {
                std::vector<std::string> dirs;
                std::size_t start = 0;
                const std::string payloadString(payload);
                while (start <= payloadString.size()) {
                    const std::size_t end = payloadString.find(';', start);
                    const std::string dir = payloadString.substr(
                        start, end == std::string::npos ? std::string::npos : end - start);
                    if (!dir.empty()) dirs.push_back(dir);
                    if (end == std::string::npos) break;
                    start = end + 1;
                }
                if (dirs.empty()) dirs.push_back("C:/Program Files/Common Files/VST3");
                hosted_.scan(dirs);
            } else if (actionId == "host.loadEffect") {
                hosted_.loadEffect(std::atoi(std::string(payload).c_str()), &error);
            } else if (actionId == "host.loadInstrument") {
                hosted_.loadInstrument(std::atoi(std::string(payload).c_str()), &error);
            } else if (actionId == "host.unloadEffect") {
                hosted_.unloadEffect(std::atoi(std::string(payload).c_str()));
            } else if (actionId == "host.unloadInstrument") {
                hosted_.unloadInstrument();
            } else if (actionId == "host.bypassEffect") {
                const std::string body(payload);
                const std::size_t semi = body.find(';');
                const int slot = std::atoi(body.substr(0, semi).c_str());
                const bool bypass = semi != std::string::npos && body.substr(semi + 1) == "1";
                hosted_.bypassEffect(slot, bypass);
            } else if (actionId == "host.bypassInstrument") {
                hosted_.bypassInstrument(payload == "1");
            }
            ensureDelayCapacity();
            return uiStateJson();
        }
        if (actionId == "file.import" && !payload.empty()) {
            std::string error;
            const MessageGuard guard(engineGate_);
            const bool ok = engineHost_.engine().importFile(std::string(payload), &error);
            if (!ok) {
                std::string out = "{\"ok\":false,\"error\":\"";
                for (const char c : error) out += (c == '"' || c == '\\') ? '_' : c;
                out += "\"}";
                return out;
            }
        }
        return uiStateJson();
    }

    // ---- MPC3000 React editor protocol ------------------------------------
    // The editor in ui/ speaks the MPC3000 JSON protocol (UI_READY, PARAM_SET,
    // SNAPSHOT, ...) rather than OPK's generic surface protocol. The WebView
    // host forwards every inbound JSON message here and drains queued events
    // from uiPumpRawMessages() on its UI timer.
    bool uiUsesCustomProtocol() const noexcept override { return true; }

    bool uiHandleRawMessage(std::string_view json) override {
        handleMpcUiMessage(json);
        return true;
    }

    void uiPumpRawMessages(std::vector<std::string>& out) override {
        // The host calls this on its 30 Hz timer and right after every inbound
        // message. Keep the expensive state sweep at timer cadence; immediate
        // drags only flush queued replies.
        const double nowMs = static_cast<double>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count()) / 1000.0;
        if (uiEngaged_ && (uiLastTickMs_ <= 0.0 || nowMs - uiLastTickMs_ >= 25.0)) {
            uiLastTickMs_ = nowMs;
            runMpcUiTick();
        }
        for (std::string& message : uiOutbox_) out.push_back(std::move(message));
        uiOutbox_.clear();
    }

  private:
    static constexpr std::uint32_t kStateMagic = 0x3133504Du; // "MP31"
    static constexpr std::uint32_t kStateVersion = 1;

    // ---- MIDI CC automation / learn (the OPK AutomationPanel contract) ------
    // Audio thread. One CC per host parameter, optional min/max range and
    // slew. A controller teaches an armed mapping and drives every parameter
    // mapped to its CC number. No locks, no allocation.
    void applyCcAutomation(std::span<const Event> events, int frames) noexcept {
        const float blockSecs =
            static_cast<float>(frames) / std::max(8000.0f, static_cast<float>(sampleRate_));

        // 1. Controllers teach the armed mapping and set targets.
        for (const Event& event : events) {
            if (event.type != EventType::Midi) continue;
            if ((event.midi[0] & 0xF0) != 0xB0) continue;
            const int number = event.midi[1];
            const int value = event.midi[2];
            if (number < 0 || number > 127) continue;

            const int learn = learning_.load(std::memory_order_relaxed);
            if (learn >= 0 && learn < kNumParams) {
                automation_[static_cast<std::size_t>(learn)].cc.store(
                    number, std::memory_order_relaxed);
                learning_.store(-1, std::memory_order_relaxed);
                // The learning message teaches the mapping; it does not also
                // move the parameter (same as the original MidiLearnEngine).
                continue;
            }

            const float t = static_cast<float>(value) / 127.0f;
            for (int i = 0; i < kNumParams; ++i) {
                AutomationSlot& slot = automation_[static_cast<std::size_t>(i)];
                if (slot.cc.load(std::memory_order_relaxed) != number) continue;

                const float lo = slot.minV.load(std::memory_order_relaxed);
                const float hi = slot.maxV.load(std::memory_order_relaxed);
                slot.target = lo + (hi - lo) * t;

                // A slew starts from where the knob actually is.
                if (slot.targetWasIdle) {
                    slot.pos = params_.normalise(i, targetPlain(i));
                    slot.targetWasIdle = false;
                }

                if (slot.slewMs.load(std::memory_order_relaxed) <= 0.0f) {
                    slot.pos = slot.target;
                    slot.target = -1.0f;
                    slot.targetWasIdle = true;
                    writeAutomationValue(i, slot.pos);
                }
            }
        }

        // 2. Finish any slew still in flight (block rate).
        for (int i = 0; i < kNumParams; ++i) {
            AutomationSlot& slot = automation_[static_cast<std::size_t>(i)];
            // Unmapping a CC mid-slew stops the ramp.
            if (slot.cc.load(std::memory_order_relaxed) < 0) {
                if (slot.target >= 0.0f) {
                    slot.target = -1.0f;
                    slot.targetWasIdle = true;
                }
                continue;
            }
            if (slot.target < 0.0f) continue;

            const float slewMs = slot.slewMs.load(std::memory_order_relaxed);
            if (slewMs <= 0.0f) {
                slot.pos = slot.target;
            } else {
                const float step = blockSecs / (slewMs * 0.001f);
                slot.pos = slot.target > slot.pos ? std::min(slot.target, slot.pos + step)
                                                  : std::max(slot.target, slot.pos - step);
            }
            writeAutomationValue(i, slot.pos);
            if (std::fabs(slot.pos - slot.target) < 1.0e-4f) {
                slot.target = -1.0f;
                slot.targetWasIdle = true;
            }
        }
    }

    float targetPlain(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // Audio thread: store one automated value, flag it for the engine and tell
    // the host/editor through the output parameter queue.
    void writeAutomationValue(int index, float normalised) noexcept {
        const ParamIndex param = static_cast<ParamIndex>(index);
        const float clamped = std::clamp(normalised, 0.0f, 1.0f);
        targets_[static_cast<std::size_t>(index)].store(
            params_.info(param).clamp(params_.denormalise(param, clamped)),
            std::memory_order_relaxed);
        dirty_.fetch_or(1ull << static_cast<unsigned>(index), std::memory_order_relaxed);
        paramChanges_.push({param, clamped});
    }

    // Message thread: parses `id=<param>;cc=<n>;min=<0..1>;max=<0..1>;slew=<ms>`.
    void applyAutomationPayload(std::string_view payload) {
        ParamIndex index = kInvalidParam;
        int cc = -1000;
        float lo = -1.0f;
        float hi = -1.0f;
        float slew = -1.0f;

        while (!payload.empty()) {
            const std::size_t end = payload.find(';');
            const std::string_view pair = payload.substr(0, end);
            payload = end == std::string_view::npos ? std::string_view{}
                                                   : payload.substr(end + 1);
            const std::size_t eq = pair.find('=');
            if (eq == std::string_view::npos) continue;
            const std::string_view key = pair.substr(0, eq);
            const std::string_view value = pair.substr(eq + 1);
            if (key == "id") {
                index = params_.find(value);
            } else if (key == "cc") {
                cc = std::atoi(std::string(value).c_str());
            } else if (key == "min") {
                lo = std::strtof(std::string(value).c_str(), nullptr);
            } else if (key == "max") {
                hi = std::strtof(std::string(value).c_str(), nullptr);
            } else if (key == "slew") {
                slew = std::strtof(std::string(value).c_str(), nullptr);
            }
        }
        if (index == kInvalidParam) return;

        AutomationSlot& slot = automation_[static_cast<std::size_t>(index)];
        if (cc != -1000) slot.cc.store(std::clamp(cc, -1, 127), std::memory_order_relaxed);
        if (lo >= 0.0f) slot.minV.store(std::clamp(lo, 0.0f, 1.0f), std::memory_order_relaxed);
        if (hi >= 0.0f) slot.maxV.store(std::clamp(hi, 0.0f, 1.0f), std::memory_order_relaxed);
        if (slew >= 0.0f) slot.slewMs.store(std::clamp(slew, 0.0f, 2000.0f),
                                            std::memory_order_relaxed);
        if (slot.minV.load(std::memory_order_relaxed) > slot.maxV.load(std::memory_order_relaxed)) {
            const float a = slot.minV.load(std::memory_order_relaxed);
            slot.minV.store(slot.maxV.load(std::memory_order_relaxed), std::memory_order_relaxed);
            slot.maxV.store(a, std::memory_order_relaxed);
        }
    }

    static void appendJsonFloat(std::string& out, float value) {
        char buffer[32];
        const int n = std::snprintf(buffer, sizeof(buffer), "%.6g", static_cast<double>(value));
        if (n > 0) out.append(buffer, static_cast<std::size_t>(n));
    }

    static void appendJsonString(std::string& out, std::string_view text) {
        out += '"';
        for (const char c : text) {
            if (c == '"' || c == '\\') {
                out += '\\';
                out += c;
            } else if (static_cast<unsigned char>(c) >= 0x20) {
                out += c;
            }
        }
        out += '"';
    }

    // ---- VST3 hosting: UI state, preparation, audio-thread processing ------
    void appendHostJson(std::string& out) const {
        out += "{\"available\":[";
        const auto& scanned = hosted_.scanned();
        for (std::size_t i = 0; i < scanned.size() && i < 256; ++i) {
            if (i != 0) out += ',';
            const auto& descriptor = scanned[i];
            out += "{\"index\":";
            out += std::to_string(i);
            out += ",\"name\":";
            appendJsonString(out, descriptor.name);
            out += ",\"instrument\":";
            out += descriptor.isInstrument ? "true" : "false";
            out += '}';
        }
        out += "],\"effects\":[";
        const auto effects = hosted_.effectInfos();
        for (std::size_t i = 0; i < effects.size(); ++i) {
            if (i != 0) out += ',';
            out += "{\"index\":";
            out += std::to_string(i);
            out += ",\"name\":";
            appendJsonString(out, effects[i].name);
            out += ",\"bypassed\":";
            out += effects[i].bypassed ? "true" : "false";
            out += ",\"latency\":";
            out += std::to_string(effects[i].latencySamples);
            out += '}';
        }
        out += "],\"instrument\":";
        mpc3000_opk::HostedVst3::LoadedInfo info;
        if (hosted_.instrumentInfo(&info)) {
            out += "{\"name\":";
            appendJsonString(out, info.name);
            out += ",\"bypassed\":";
            out += info.bypassed ? "true" : "false";
            out += ",\"latency\":";
            out += std::to_string(info.latencySamples);
            out += '}';
        } else {
            out += "null";
        }
        out += ",\"availableHost\":";
        out += hosted_.available() ? "true" : "false";
        out += ",\"error\":";
        const std::string& error = hosted_.lastError();
        if (error.empty()) out += "null";
        else appendJsonString(out, error);
        out += '}';
    }

    // Message thread: prepare hosted slots and size the branch alignment delays.
    void prepareHosted() {
        if (maxBlock_ <= 0) return;
        std::string error;
        // prepare() on an empty chain still records the format so a plugin
        // loaded later is prepared immediately.
        hosted_.prepare(sampleRate_, maxBlock_, 2, &error);
        ensureDelayCapacity();
    }

    void ensureDelayCapacity() {
        const std::size_t needed = std::max<std::size_t>(
            8192, static_cast<std::size_t>(hosted_.instrumentLatencySamples()) + 4096);
        if (engineDelayL_.buffer.size() < needed) {
            engineDelayL_.reset(needed);
            engineDelayR_.reset(needed);
            instDelayL_.reset(needed);
            instDelayR_.reset(needed);
        }
    }

    // Audio thread (engine gate held). Delay line used to align the faster
    // branch of the engine/hosted-instrument parallel pair.
    struct DelayLine {
        std::vector<float> buffer;
        std::size_t write = 0;

        void reset(std::size_t capacity) {
            buffer.assign(capacity, 0.0f);
            write = 0;
        }
        void clear() noexcept {
            std::fill(buffer.begin(), buffer.end(), 0.0f);
            write = 0;
        }
        float process(float x, int delay) noexcept {
            if (delay <= 0 || buffer.empty()) return x;
            const std::size_t cap = buffer.size();
            const std::size_t d = std::min(static_cast<std::size_t>(delay), cap - 1);
            buffer[write] = x;
            const float y = buffer[(write + cap - d) % cap];
            write = (write + 1) % cap;
            return y;
        }
    };

    void processHosted(const ProcessContext& context, float* left, float* right, int frames,
                       std::span<const Event> events) noexcept {
        if (hosted_.empty()) return;
        const int capacity = static_cast<int>(scratch_.size() / 2);
        if (capacity <= 0 || frames <= 0) return;
        const bool mono = (right == nullptr);
        const int engineLatency = engineHost_.engine().getLatencySamples();
        const int instrumentLatency = hosted_.instrumentLatencySamples();
        const int branch = std::max(engineLatency, instrumentLatency);
        const int engineDelay = branch - engineLatency;
        const int instDelay = branch - instrumentLatency;

        // 1. Parallel hosted instrument: render into the stereo host scratch,
        //    align both branches, sum into the output.
        if (hosted_.activeInstrument() && !hostLeft_.empty() && !hostRight_.empty()) {
            int offset = 0;
            int remaining = frames;
            while (remaining > 0) {
                const int chunk = std::min(remaining, capacity);
                std::fill_n(hostLeft_.data(), chunk, 0.0f);
                std::fill_n(hostRight_.data(), chunk, 0.0f);
                float* instChannels[2] = {hostLeft_.data(), hostRight_.data()};
                AudioBlock instBlock{instChannels, 2, chunk};
                hosted_.processInstrument(context, instBlock, events);
                for (int i = 0; i < chunk; ++i) {
                    const float l = left[offset + i];
                    const float r = mono ? l : right[offset + i];
                    const float el = engineDelayL_.process(l, engineDelay);
                    const float er = engineDelayR_.process(r, engineDelay);
                    const float il =
                        instDelayL_.process(hostLeft_[static_cast<std::size_t>(i)], instDelay);
                    const float ir =
                        instDelayR_.process(hostRight_[static_cast<std::size_t>(i)], instDelay);
                    const float outL = el + il;
                    const float outR = er + ir;
                    if (mono) {
                        left[offset + i] = 0.5f * (outL + outR);
                    } else {
                        left[offset + i] = outL;
                        right[offset + i] = outR;
                    }
                }
                offset += chunk;
                remaining -= chunk;
            }
        }

        // 2. Serial hosted effect chain on the summed output.
        if (hosted_.hasEffects()) {
            int offset = 0;
            int remaining = frames;
            while (remaining > 0) {
                const int chunk = std::min(remaining, capacity);
                if (mono) {
                    std::copy_n(left + offset, chunk, hostLeft_.data());
                    std::copy_n(left + offset, chunk, hostRight_.data());
                    float* fxChannels[2] = {hostLeft_.data(), hostRight_.data()};
                    AudioBlock fxBlock{fxChannels, 2, chunk};
                    hosted_.processEffects(context, fxBlock, events);
                    for (int i = 0; i < chunk; ++i) {
                        left[offset + i] = 0.5f * (hostLeft_[static_cast<std::size_t>(i)] +
                                                   hostRight_[static_cast<std::size_t>(i)]);
                    }
                } else {
                    float* fxChannels[2] = {left + offset, right + offset};
                    AudioBlock fxBlock{fxChannels, 2, chunk};
                    hosted_.processEffects(context, fxBlock, events);
                }
                offset += chunk;
                remaining -= chunk;
            }
        }
    }

    // ---- CC automation state ----
    // Config fields are atomics (the UI edits them on the message thread while
    // the audio thread reads them). pos/target/targetWasIdle are audio-thread only.
    struct AutomationSlot {
        std::atomic<int> cc{-1}; // -1 = not mapped
        std::atomic<float> minV{0.0f};
        std::atomic<float> maxV{1.0f};
        std::atomic<float> slewMs{0.0f};
        float pos = 0.0f;
        float target = -1.0f;
        bool targetWasIdle = true;
    };

    // Mirrors mpc3000::ParameterStore's own normalisation (linear or log).
    static double engineNormalise(const mpc3000::ParamSpec& spec, double plain) noexcept {
        if (!std::isfinite(plain)) plain = spec.min;
        if (spec.log) {
            const double lo = std::max(spec.min, 1e-6);
            return std::clamp(std::log(std::max(plain, lo) / lo) / std::log(spec.max / lo), 0.0, 1.0);
        }
        const double span = spec.max - spec.min;
        return std::abs(span) <= 1e-12 ? 0.0 : std::clamp((plain - spec.min) / span, 0.0, 1.0);
    }

    // Audio/message thread: push one OPK value into the engine. The mixer
    // branch mirrors Engine::applyParameter allocation-free (`substr` in the
    // vendored code would allocate on the audio thread).
    void applyToEngine(int index) noexcept {
        const auto* spec = engineSpecs_[static_cast<std::size_t>(index)];
        if (spec == nullptr) return;
        const std::string& id = engineIds_[static_cast<std::size_t>(index)];
        const double plain = targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
        const double normalised = engineNormalise(*spec, plain);
        auto& engine = engineHost_.engine();
        if (index >= kMixMasterGain) {
            engine.params().setNormalized(id, normalised);
            const double real = engine.params().getReal(id);
            if (index == kMixMasterGain) {
                engine.mixer().master.gainDb = std::clamp(real, -60.0, 12.0);
            } else if (index == kMixMasterPan) {
                engine.mixer().master.pan = std::clamp(real / 100.0, -1.0, 1.0);
            } else {
                const int channel = index - kMixCh1Gain;
                if (channel >= 0 && channel < 8) {
                    engine.mixer().channels[static_cast<std::size_t>(channel)].gainDb =
                        std::clamp(real, -60.0, 12.0);
                }
            }
        } else {
            engine.applyParameter(id, normalised);
        }
    }

    void noteOn(int note, float velocity) noexcept {
        if (note < 0 || note > 127) return;
        if (!(velocity > 0.0f)) {
            noteOff(note);
            return;
        }
        auto& engine = engineHost_.engine();
        releaseRoute(note);
        const int velocity127 =
            std::clamp(static_cast<int>(std::lround(velocity * 127.0f)), 1, 127);
        const int pad = note - 36; // GM drum start, same as the original
        if (pad >= 0 && pad < 128) {
            engine.triggerPad(pad, velocity127);
            noteRoute_[static_cast<std::size_t>(note)] = pad;
        } else if (hosted_.activeInstrument()) {
            // The hosted instrument is the active synth and receives this note
            // through the event list; the built-in synth stays quiet.
            noteRoute_[static_cast<std::size_t>(note)] = -3;
        } else {
            engine.noteOnMelodic(note, velocity127);
            noteRoute_[static_cast<std::size_t>(note)] = -2;
        }
    }

    void noteOff(int note) noexcept {
        if (note < 0 || note > 127) return;
        releaseRoute(note);
    }

    void releaseRoute(int note) noexcept {
        const int route = noteRoute_[static_cast<std::size_t>(note)];
        if (route == -2) {
            engineHost_.engine().noteOffMelodic(note);
        } else if (route >= 0) {
            engineHost_.engine().releasePad(route);
        }
        noteRoute_[static_cast<std::size_t>(note)] = -1;
    }

    void handleMidi(const std::array<std::uint8_t, 3>& midi) noexcept {
        cs::Synth* synth = engineHost_.engine().chipStringSynth();
        if (synth == nullptr) return;
        const std::uint8_t status = midi[0] & 0xF0u;
        if (status == 0xB0u) {
            synth->controlChange(midi[1], midi[2]);
        } else if (status == 0xE0u) {
            synth->pitchBend(static_cast<int>(midi[1]) | (static_cast<int>(midi[2]) << 7));
        } else if (status == 0xD0u) {
            synth->setChannelPressure(static_cast<float>(midi[1]) / 127.0f);
        }
    }

    // Spin gate between the audio thread (try-lock: renders silence when the
    // message thread owns the engine) and message-thread engine mutations
    // (file import, state save/load), mirroring the original processor's
    // RtTryLock. The audio thread never waits on it.
    class EngineGate {
      public:
        void lock() const noexcept {
            while (flag_.test_and_set(std::memory_order_acquire)) {
            }
        }
        void unlock() const noexcept { flag_.clear(std::memory_order_release); }
        bool tryLock() const noexcept {
            return !flag_.test_and_set(std::memory_order_acquire);
        }

      private:
        mutable std::atomic_flag flag_ = ATOMIC_FLAG_INIT;
    };

    class MessageGuard {
      public:
        explicit MessageGuard(const EngineGate& gate) : gate_(gate) { gate_.lock(); }
        ~MessageGuard() { gate_.unlock(); }
        MessageGuard(const MessageGuard&) = delete;
        MessageGuard& operator=(const MessageGuard&) = delete;

      private:
        const EngineGate& gate_;
    };

    class AudioTryGuard {
      public:
        explicit AudioTryGuard(const EngineGate& gate)
            : gate_(gate), locked_(gate.tryLock()) {}
        ~AudioTryGuard() {
            if (locked_) gate_.unlock();
        }
        bool locked() const noexcept { return locked_; }
        AudioTryGuard(const AudioTryGuard&) = delete;
        AudioTryGuard& operator=(const AudioTryGuard&) = delete;

      private:
        const EngineGate& gate_;
        bool locked_;
    };

    // =====================================================================
    // MPC3000 React editor protocol (ui/src/types/protocol.ts)
    // =====================================================================
    using Json = nlohmann::json;

    static std::string jsonStr(const Json& o, const char* key, const char* fallback = "") {
        if (!o.is_object()) return fallback;
        const auto it = o.find(key);
        if (it == o.end()) return fallback;
        if (it->is_string()) return it->get<std::string>();
        return fallback;
    }

    static double jsonNum(const Json& o, const char* key, double fallback = 0.0) {
        if (!o.is_object()) return fallback;
        const auto it = o.find(key);
        if (it == o.end() || !it->is_number()) return fallback;
        const double value = it->get<double>();
        return std::isfinite(value) ? value : fallback;
    }

    static int jsonInt(const Json& o, const char* key, int fallback = 0) {
        if (!o.is_object()) return fallback;
        const auto it = o.find(key);
        if (it == o.end() || !it->is_number()) return fallback;
        const double value = it->get<double>();
        if (!std::isfinite(value)) return fallback;
        return static_cast<int>(value);
    }

    static bool jsonBool(const Json& o, const char* key, bool fallback = false) {
        if (!o.is_object()) return fallback;
        const auto it = o.find(key);
        if (it == o.end()) return fallback;
        if (it->is_boolean()) return it->get<bool>();
        if (it->is_number()) return it->get<double>() != 0.0;
        return fallback;
    }

    static std::string perfRateString(mpc3000::NoteRepeatRate rate) {
        switch (rate) {
            case mpc3000::NoteRepeatRate::N1_4: return "1/4";
            case mpc3000::NoteRepeatRate::N1_8: return "1/8";
            case mpc3000::NoteRepeatRate::N1_16: return "1/16";
            case mpc3000::NoteRepeatRate::N1_32: return "1/32";
            case mpc3000::NoteRepeatRate::N1_8T: return "1/8T";
            case mpc3000::NoteRepeatRate::N1_16T: return "1/16T";
            case mpc3000::NoteRepeatRate::N1_32T: return "1/32T";
        }
        return "1/16";
    }

    static std::string perfModeString(mpc3000::SixteenLevelsMode mode) {
        switch (mode) {
            case mpc3000::SixteenLevelsMode::Off: return "off";
            case mpc3000::SixteenLevelsMode::Velocity: return "velocity";
            case mpc3000::SixteenLevelsMode::Tune: return "tune";
            case mpc3000::SixteenLevelsMode::Filter: return "filter";
            case mpc3000::SixteenLevelsMode::Decay: return "decay";
        }
        return "off";
    }

    static Json sliceJson(const mpc3000::Slice& s) {
        return Json{{"index", s.index},
                    {"startFrame", s.startFrame},
                    {"endFrame", s.endFrame},
                    {"confidence", s.confidence}};
    }

    static Json transportJson(const mpc3000::TransportState& t) {
        Json j;
        j["playing"] = t.playing;
        j["recording"] = t.recording;
        j["positionBeats"] = t.positionBeats;
        j["tempo"] = t.tempo;
        j["swing"] = t.swing;
        j["sequence"] = t.sequence;
        j["playMode"] = t.playModeSong ? "song" : "pattern";
        j["activePatternId"] = t.activePatternId;
        if (t.queuedPatternId.empty()) j["queuedPatternId"] = nullptr;
        else j["queuedPatternId"] = t.queuedPatternId;
        j["loopEnabled"] = t.loopEnabled;
        j["loopStartBeat"] = t.loopStartBeat;
        j["loopEndBeat"] = t.loopEndBeat;
        return j;
    }

    static Json performanceJson(const mpc3000::PerformanceState& perf) {
        Json j;
        j["noteRepeatEnabled"] = perf.noteRepeatEnabled;
        j["noteRepeatRate"] = perfRateString(perf.noteRepeatRate);
        j["noteRepeatLatch"] = perf.noteRepeatLatch;
        j["halfLevel"] = perf.halfLevel;
        j["fullLevel"] = perf.fullLevel;
        j["sixteenLevelsMode"] = perfModeString(perf.sixteenLevelsMode);
        j["sixteenLevelsPad"] = perf.sixteenLevelsPad;
        j["padMuteMode"] = perf.padMuteMode;
        Json muted = Json::array();
        for (int i = 0; i < 128; ++i) {
            if (perf.mutedPads[static_cast<std::size_t>(i)]) muted.push_back(i);
        }
        j["mutedPads"] = std::move(muted);
        return j;
    }

    static Json sidechainJson(const mpc3000::MixerChannelState& c, const std::string& id) {
        Json inserts = Json::array();
        for (std::size_t i = 0; i < c.inserts.size(); ++i) {
            const auto& slot = c.inserts[i];
            inserts.push_back(Json{
                {"id", slot.id.empty() ? id + "-ins-" + std::to_string(i + 1) : slot.id},
                {"name", slot.name.empty() ? std::string("Empty") : slot.name},
                {"type", slot.type},
                {"enabled", slot.enabled}});
        }
        Json j;
        j["id"] = id;
        j["name"] = c.name;
        j["color"] = c.color;
        j["source"] = c.source;
        j["gainDb"] = c.gainDb;
        j["pan"] = c.pan * 100.0;
        j["mute"] = c.mute;
        j["solo"] = c.solo;
        j["insertBypass"] = c.insertBypass;
        j["eqBypass"] = c.eqBypass;
        j["sendA"] = c.sendA;
        j["sendB"] = c.sendB;
        j["peakL"] = 0.0;
        j["peakR"] = 0.0;
        j["rmsL"] = 0.0;
        j["rmsR"] = 0.0;
        j["inserts"] = std::move(inserts);
        return j;
    }

    // Caller holds the engine gate. Mirrors MPC3000AudioProcessor::buildSynthsJson
    // without hosted VST3 instruments (the OPK port has no third-party host UI).
    static Json buildSynthsState(mpc3000::Engine& eng) {
        const std::string activeId = eng.activeSynth().empty() ? "chipstring" : eng.activeSynth();
        cs::Synth* cs = eng.chipStringSynth();
        Json params = Json::array();
        const auto* table = cs::paramTable();
        for (int i = 0; i < cs::P_COUNT; ++i) {
            const auto& p = table[i];
            std::string group = "Other";
            if (p.group == cs::G_OSC) group = "OSC";
            else if (p.group == cs::G_NOISE) group = "Noise";
            else if (p.group == cs::G_CHIP) group = "Chip";
            else if (p.group == cs::G_PITCH) group = "Pitch";
            else if (p.group == cs::G_STRING) group = "String";
            else if (p.group == cs::G_ENV) group = "Env";
            else if (p.group == cs::G_FX) group = "FX";
            params.push_back(Json{{"id", p.key},
                                  {"name", p.label},
                                  {"min", p.lo},
                                  {"max", p.hi},
                                  {"defaultValue", p.def},
                                  {"value", cs != nullptr ? cs->getParam(i) : p.def},
                                  {"group", group}});
        }
        Json presets = Json::array();
        const int presetCount = cs::Synth::presetCount();
        for (int i = 0; i < presetCount; ++i) {
            const auto& preset = cs::Synth::preset(i);
            presets.push_back(Json{{"id", std::to_string(i)},
                                   {"name", preset.name != nullptr ? preset.name : ""},
                                   {"category", preset.category != nullptr ? preset.category : ""}});
        }
        for (const auto& user : eng.chipStringUserPresets()) {
            presets.push_back(Json{{"id", "u:" + user.id}, {"name", user.name}, {"category", "User"}});
        }
        Json synth;
        synth["id"] = "chipstring";
        synth["name"] = "ChipString";
        synth["type"] = "builtin";
        synth["vendor"] = "BeatHouse";
        synth["active"] = activeId == "chipstring";
        synth["features"] = Json::array({"chiptune-osc", "waveguide-string", "fx", "modulation", "presets"});
        synth["patchName"] = cs != nullptr ? cs->patchName() : std::string("Init");
        synth["params"] = std::move(params);
        synth["presets"] = std::move(presets);
        Json root;
        root["activeSynthId"] = activeId;
        Json list = Json::array();
        list.push_back(std::move(synth));
        root["synths"] = std::move(list);
        return root;
    }

    static Json pluginHostJson() {
        return Json{{"scanned", false},
                    {"scanning", false},
                    {"scanProgress", 0.0},
                    {"scanError", ""},
                    {"synthFolders", Json::array()},
                    {"lastScanAt", nullptr},
                    {"folderStats", Json::array()},
                    {"plugins", Json::array()},
                    {"hosted", Json::array()}};
    }

    static Json midiStateJson() {
        return Json{{"learning", false},
                    {"project", Json::array()},
                    {"global", Json::array()},
                    {"templates", Json::array()},
                    {"templateStore", Json{{"path", ""}, {"saveOk", true}}}};
    }

    void queueMpcEvent(Json event) {
        event["protocolVersion"] = "1.1.0";
        event["seq"] = uiSeq_++;
        uiOutbox_.push_back(event.dump());
    }

    void queueMpcError(const char* code, const std::string& message) {
        queueMpcEvent(Json{{"type", "ERROR"}, {"code", code}, {"message", message}});
    }

    // Caller holds the engine gate.
    Json buildSnapshotJson() {
        auto& eng = engineHost_.engine();
        Json snapshot;
        snapshot["type"] = "SNAPSHOT";

        Json params = Json::object();
        for (const auto& spec : eng.params().specs()) {
            params[spec.id] = eng.params().getNormalized(spec.id);
        }
        snapshot["params"] = std::move(params);
        snapshot["transport"] = transportJson(eng.transport());

        const auto& perf = eng.performance();
        snapshot["performance"] = performanceJson(perf);

        const auto& proj = eng.project();
        const int bankIndex = std::clamp(proj.bank, 0, 7);
        Json project;
        project["name"] = proj.name;
        if (proj.sampleId.empty()) project["sampleId"] = nullptr;
        else project["sampleId"] = proj.sampleId;
        project["bank"] = std::string(1, "ABCDEFGH"[bankIndex]);
        project["startPad"] = proj.startPad;
        project["chopMode"] = "threshold";
        project["programMode"] = proj.programMode == 1 ? "sample" : "drum";
        snapshot["project"] = std::move(project);

        const auto sample = eng.sample();
        if (sample.has_value()) {
            snapshot["sample"] = Json{{"id", sample->id},
                                      {"name", sample->name},
                                      {"frames", sample->frames},
                                      {"channels", sample->channels},
                                      {"sampleRate", sample->sampleRate},
                                      {"undoDepth", eng.sampleUndoDepth()},
                                      {"redoDepth", eng.sampleRedoDepth()}};
        } else {
            snapshot["sample"] = nullptr;
        }

        Json slices = Json::array();
        for (const auto& slice : eng.slices()) slices.push_back(sliceJson(slice));
        snapshot["slices"] = std::move(slices);

        Json pads = Json::array();
        for (int i = 0; i < 128; ++i) {
            const auto state = eng.padState(i);
            Json pad;
            pad["pad"] = i;
            pad["active"] = state.active;
            pad["voices"] = state.voices;
            if (state.sliceIndex >= 0) pad["sliceIndex"] = state.sliceIndex;
            else pad["sliceIndex"] = nullptr;
            pads.push_back(std::move(pad));
            uiLastPadKey_[static_cast<std::size_t>(i)] = padStateKey(state);
        }
        snapshot["pads"] = std::move(pads);

        const auto& mem = eng.memory();
        snapshot["memory"] = Json{{"liveBytes", mem.liveBytes},
                                  {"liveCap", mem.liveCap},
                                  {"slotsUsed", mem.slotsUsed},
                                  {"slotsCap", mem.slotsCap}};
        uiLastMemLive_ = mem.liveBytes;
        uiLastMemSlots_ = mem.slotsUsed;

        // Sequencer state.
        const auto& seq = eng.sequencer();
        Json patterns = Json::array();
        for (const auto& p : seq.patterns) {
            Json notes = Json::array();
            for (const auto& n : p.notes) {
                notes.push_back(Json{{"id", n.id},
                                     {"pitch", n.pitch},
                                     {"startBeat", n.startBeat},
                                     {"lengthBeat", n.lengthBeat},
                                     {"velocity", n.velocity},
                                     {"pan", n.pan},
                                     {"releaseBeat", n.releaseBeat},
                                     {"cc74", n.cc74},
                                     {"mute", n.mute}});
            }
            Json pattern;
            pattern["id"] = p.id;
            pattern["name"] = p.name;
            pattern["color"] = "#e8a33d";
            pattern["lengthBeats"] = p.lengthBeats;
            pattern["channelId"] = p.channelId;
            pattern["laneKind"] = p.laneKind;
            pattern["absolutePads"] = p.absolutePads;
            pattern["scaleRoot"] = p.scaleRoot;
            pattern["scaleMode"] = p.scaleMode;
            pattern["foldScale"] = p.foldScale;
            pattern["notes"] = std::move(notes);
            if (!p.automationLanes.empty()) {
                Json lanes = Json::array();
                for (const auto& lane : p.automationLanes) {
                    Json points = Json::array();
                    for (const auto& pt : lane.points) {
                        Json pj{{"beat", pt.beat}, {"value", pt.value}};
                        if (pt.hasHandleIn) pj["handleIn"] = Json{{"beat", pt.handleInBeat}, {"value", pt.handleInValue}};
                        if (pt.hasHandleOut) pj["handleOut"] = Json{{"beat", pt.handleOutBeat}, {"value", pt.handleOutValue}};
                        points.push_back(std::move(pj));
                    }
                    lanes.push_back(Json{{"id", lane.id},
                                         {"target", lane.target},
                                         {"enabled", lane.enabled},
                                         {"curve", lane.curve},
                                         {"tension", lane.tension},
                                         {"points", std::move(points)}});
                }
                pattern["automationLanes"] = std::move(lanes);
            }
            patterns.push_back(std::move(pattern));
        }
        Json clips = Json::array();
        for (const auto& c : seq.clips) {
            clips.push_back(Json{{"id", c.id},
                                 {"patternId", c.patternId},
                                 {"trackIndex", c.trackIndex},
                                 {"startBeat", c.startBeat},
                                 {"lengthBeat", c.lengthBeat},
                                 {"offsetBeat", c.offsetBeat},
                                 {"mute", c.mute}});
        }
        Json tracks = Json::array();
        for (const auto& t : seq.tracks) {
            tracks.push_back(Json{{"id", t.id},
                                  {"name", t.name},
                                  {"color", t.color},
                                  {"mixerChannel", t.mixerChannel},
                                  {"mute", t.mute},
                                  {"solo", t.solo}});
        }
        Json sections = Json::array();
        for (const auto& section : seq.sections) {
            sections.push_back(Json{{"id", section.id},
                                    {"name", section.name},
                                    {"startBeat", section.startBeat},
                                    {"lengthBeats", section.lengthBeats},
                                    {"color", section.color}});
        }
        Json arrangements = Json::array();
        for (const auto& arrangement : seq.arrangements) {
            Json arrClips = Json::array();
            for (const auto& clip : arrangement.clips) {
                arrClips.push_back(Json{{"id", clip.id},
                                        {"patternId", clip.patternId},
                                        {"trackIndex", clip.trackIndex},
                                        {"startBeat", clip.startBeat},
                                        {"lengthBeat", clip.lengthBeat},
                                        {"offsetBeat", clip.offsetBeat},
                                        {"mute", clip.mute}});
            }
            arrangements.push_back(Json{{"id", arrangement.id},
                                        {"name", arrangement.name},
                                        {"clips", std::move(arrClips)}});
        }
        int trackCount = 8;
        if (static_cast<int>(seq.tracks.size()) > trackCount) trackCount = static_cast<int>(seq.tracks.size());
        for (const auto& clip : seq.clips) {
            if (clip.trackIndex + 1 > trackCount) trackCount = clip.trackIndex + 1;
        }
        Json sequencer;
        sequencer["patterns"] = std::move(patterns);
        sequencer["clips"] = std::move(clips);
        sequencer["tracks"] = std::move(tracks);
        sequencer["trackCount"] = trackCount;
        sequencer["selectedPatternId"] = seq.selectedPatternId;
        if (seq.clips.empty()) sequencer["selectedClipId"] = nullptr;
        else sequencer["selectedClipId"] = seq.clips.front().id;
        sequencer["snapBeat"] = 0.25;
        sequencer["sections"] = std::move(sections);
        sequencer["arrangements"] = std::move(arrangements);
        snapshot["sequencer"] = std::move(sequencer);

        // Mixer.
        Json channels = Json::array();
        for (int i = 0; i < 8; ++i) {
            channels.push_back(sidechainJson(eng.mixer().channels[static_cast<std::size_t>(i)],
                                             "ch-" + std::to_string(i + 1)));
        }
        Json buses = Json::array();
        buses.push_back(sidechainJson(eng.mixer().buses[0], "bus-a"));
        buses.push_back(sidechainJson(eng.mixer().buses[1], "bus-b"));
        const int selectedMixer = eng.mixer().selectedChannel;
        std::string selectedMixerId = "master";
        if (selectedMixer >= 0 && selectedMixer < 8) selectedMixerId = "ch-" + std::to_string(selectedMixer + 1);
        else if (selectedMixer == 9) selectedMixerId = "bus-a";
        else if (selectedMixer == 10) selectedMixerId = "bus-b";
        const int totalLatency = latencySamples();
        const double latencyRate = std::max(1.0, sampleRate_);
        Json mixer;
        mixer["channels"] = std::move(channels);
        mixer["buses"] = std::move(buses);
        mixer["master"] = sidechainJson(eng.mixer().master, "master");
        mixer["selectedChannelId"] = selectedMixerId;
        mixer["latencySamples"] = totalLatency;
        mixer["latencyMs"] = static_cast<double>(totalLatency) * 1000.0 / latencyRate;
        snapshot["mixer"] = std::move(mixer);

        auto fxChain = [&eng](int bus) {
            Json arr = Json::array();
            for (const auto& slot : eng.fxChainForBus(bus)) {
                arr.push_back(Json{{"type", slot.type}, {"bypass", slot.bypass}});
            }
            return arr;
        };
        Json fx;
        fx["master"] = fxChain(0);
        fx["auxA"] = fxChain(1);
        fx["auxB"] = fxChain(2);
        snapshot["fx"] = std::move(fx);

        snapshot["synths"] = buildSynthsState(eng);
        snapshot["pluginHost"] = pluginHostJson();
        snapshot["midi"] = midiStateJson();
        return snapshot;
    }

    void emitMpcSnapshot() {
        const MessageGuard guard(engineGate_);
        queueMpcEvent(buildSnapshotJson());
    }

    static std::uint32_t padStateKey(const mpc3000::PadState& state) {
        return (state.active ? 1u : 0u) | (static_cast<std::uint32_t>(state.voices & 0xFFFF) << 1) |
               (static_cast<std::uint32_t>(state.sliceIndex & 0xFFFF) << 17);
    }

    // Message thread. Applies a normalized engine parameter immediately while
    // keeping the OPK host-parameter mirror in sync.
    void applyUiParamLocked(mpc3000::Engine& engine, const std::string& id, double normalized) {
        if (!std::isfinite(normalized)) return;
        normalized = std::clamp(normalized, 0.0, 1.0);
        if (engine.params().find(id) == nullptr) return;
        engine.applyParameter(id, normalized);
        for (int i = 0; i < kNumParams; ++i) {
            if (engineIds_[static_cast<std::size_t>(i)] == id) {
                const float plain = static_cast<float>(
                    params_.info(i).clamp(params_.denormalise(i, static_cast<float>(normalized))));
                targets_[static_cast<std::size_t>(i)].store(plain, std::memory_order_relaxed);
                break;
            }
        }
    }

    void postUiParam(const std::string& id, double normalized) {
        if (!std::isfinite(normalized)) return;
        normalized = std::clamp(normalized, 0.0, 1.0);
        if (engineHost_.engine().params().find(id) == nullptr) return;
        for (int i = 0; i < kNumParams; ++i) {
            if (engineIds_[static_cast<std::size_t>(i)] == id) {
                const float plain = static_cast<float>(
                    params_.info(i).clamp(params_.denormalise(i, static_cast<float>(normalized))));
                targets_[static_cast<std::size_t>(i)].store(plain, std::memory_order_relaxed);
                break;
            }
        }
        mpc3000::EngineCommand command;
        command.type = mpc3000::CommandType::SetParam;
        mpc3000::setParamId(command, id.c_str());
        command.value = normalized;
        if (!engineHost_.post(command)) {
            const MessageGuard guard(engineGate_);
            applyUiParamLocked(engineHost_.engine(), id, normalized);
        }
    }

    void runMpcUiTick();

    void drainEngineHostEvents();
    void handleMpcUiMessage(std::string_view text);

    // Engine gate helpers for the message thread. Synchronous edits wait for
    // the audio block; ticks use a try-lock and skip rather than stall audio.
    struct TryMessageGuard {
        explicit TryMessageGuard(const EngineGate& gate) : gate_(gate), locked_(gate.tryLock()) {}
        ~TryMessageGuard() {
            if (locked_) gate_.unlock();
        }
        bool locked() const noexcept { return locked_; }
        TryMessageGuard(const TryMessageGuard&) = delete;
        TryMessageGuard& operator=(const TryMessageGuard&) = delete;
        const EngineGate& gate_;
        bool locked_;
    };

    // ---- MPC protocol state (UI thread only) ----
    std::deque<std::string> uiOutbox_;
    std::uint64_t uiSeq_ = 0;
    bool uiEngaged_ = false;
    std::array<std::uint32_t, 128> uiLastPadKey_{};
    std::vector<int> uiLastActiveNotes_;
    std::uint64_t uiLastMemLive_ = ~0ull;
    std::uint32_t uiLastMemSlots_ = ~0u;
    double uiLastTapMs_ = 0.0;
    double uiLastTickMs_ = 0.0;

    mpc3000::EngineHost engineHost_;
    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    MeterIndex meterVoices_ = kInvalidMeter;
    Scope scope_;

    std::array<std::atomic<float>, kNumParams> targets_{};
    std::array<AutomationSlot, kNumParams> automation_{};
    std::atomic<int> learning_{-1};
    ParamChangeQueue paramChanges_;
    mpc3000_opk::HostedVst3 hosted_;
    std::vector<float> hostLeft_;
    std::vector<float> hostRight_;
    DelayLine engineDelayL_;
    DelayLine engineDelayR_;
    DelayLine instDelayL_;
    DelayLine instDelayR_;
    std::array<std::string, kNumParams> engineIds_{};
    std::array<const mpc3000::ParamSpec*, kNumParams> engineSpecs_{};
    std::atomic<std::uint64_t> dirty_{0};
    mutable EngineGate engineGate_;
    std::array<int, 128> noteRoute_{};
    std::vector<float> scratch_;
    std::vector<mpc3000::Engine::MidiOutEvent> midiOutScratch_;

    double sampleRate_ = kDefaultSampleRate;
    int maxBlock_ = 0;
};

} // namespace opk::plugins

#include "MpcUiProtocolImpl.h"
