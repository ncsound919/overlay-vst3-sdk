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
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "opk_params.generated.h"

#include "mpc3000/engine_host.h"
#include "mpc3000/parameters.h"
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

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlock_ = std::max(1, context.maxBlockSize);
        engineHost_.prepare(sampleRate_);
        // The render scratch is sized once here; process() chunks anything
        // larger than this so a host that ignores maxBlockSize cannot overflow.
        scratch_.assign(static_cast<std::size_t>(maxBlock_) * 2, 0.0f);
        // The engine appends MIDI-out events during render (pad/melodic notes).
        // The original processor drains them per block to route hosted VST3s;
        // there are no hosted instruments here, but the buffer must still be
        // drained or it grows and reallocates on the audio thread.
        midiOutScratch_.reserve(256);
        reset();
    }

    void reset() override {
        engineHost_.engine().reset();
        noteRoute_.fill(-1);
        // Mirror every OPK value into the engine (reset() keeps the parameter
        // store, but pad programs and the mixer are rebuilt from defaults).
        for (int i = 0; i < kNumParams; ++i) applyToEngine(i);
        dirty_.store(0, std::memory_order_relaxed);
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    int latencySamples() const override {
        return engineHost_.engine().getLatencySamples();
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
        return true;
    }

    // Engine access for the tests (thread contract: message thread only while
    // the plugin is not processing, exactly like the original processor's
    // engine() accessor).
    mpc3000::Engine& engine() noexcept { return engineHost_.engine(); }
    const mpc3000::Engine& engine() const noexcept { return engineHost_.engine(); }

    // Optional plugin-specific UI payload: what is loaded in the sampler.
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
        out += "}";
        return out;
    }

    // File actions from the surface: import an MPC/audio file through the
    // engine's own importer (the JUCE-side MpcImporter is out of scope).
    // Message thread; the engine gate keeps the audio thread out while the
    // engine mutates (the audio thread renders silence instead of blocking).
    std::string uiAction(std::string_view actionId, std::string_view payload) override {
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

  private:
    static constexpr std::uint32_t kStateMagic = 0x3133504Du; // "MP31"
    static constexpr std::uint32_t kStateVersion = 1;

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

    mpc3000::EngineHost engineHost_;
    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    MeterIndex meterVoices_ = kInvalidMeter;
    Scope scope_;

    std::array<std::atomic<float>, kNumParams> targets_{};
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
