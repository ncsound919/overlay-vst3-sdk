#pragma once

// NC-Sound-Hub on OPK.
//
// The hub ships two instrument plugin targets. Chop Station is already ported
// in the fleet as `plugins/chop-station`; this plugin is the other one, the
// 808 Designer (`source/plugins/eightoheight`). It is a synth: MIDI notes in,
// stereo audio out. The voice engine lives in `nc/EightOHeightEngine.h` and
// `nc/AnalogCharacter.hpp`; this class is the `opk::Plugin` contract around it
// - parameter atomics, MIDI events, meters, scope, programs and state.
//
// Threading: `paramChanged` only stores an atomic target; `process` reads the
// atomics once per block (the original read APVTS once per processBlock).
// `prepare`/`reset` run with audio stopped. State save/load and programs run on
// the message thread.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <span>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "nc/EightOHeightEngine.h"
#include "opk_params.generated.h"

namespace opk::plugins {

class NcSoundHubPlugin final : public Plugin {
  public:
    // params.json order (codegen emits the same order). Permanent.
    enum Param : int {
        kAWave = 0,
        kAPitchAtk,
        kAPitchDec,
        kAPitchCurve,
        kAPitchTime,
        kADecay,
        kASustain,
        kALevel,
        kCLevel,
        kCDamping,
        kCTilt,
        kGGlideTime,
        kGGlideMode,
        kGVoices,
        kMLockOn,
        kMXover,
        kOutSubFilter,
        kOutClip,
        kOutLevel,
        kPcOn,
        kPcCircuit,
        kPcDrive,
        kPcIron,
        kPcTone,
        kPcOut,
        kNumParams,
    };

    NcSoundHubPlugin() noexcept {
        static_assert(opk::generated::kNcSoundHubParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerNcSoundHubParams(params_);
        opk::generated::registerNcSoundHubMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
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

    // ------------------------------------------------------------ lifecycle
    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlockSize_ = std::max(1, context.maxBlockSize);
        engine_.prepare(sampleRate_, readBlockParams());
        reset();
    }

    void reset() override {
        engine_.reset();
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    // -------------------------------------------------------------- process
    OPK_NONBLOCKING void process(const ProcessContext&, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        std::array<nc::eightoheight::NoteEvent, kMaxNoteEvents> noteEvents{};
        int noteCount = 0;

        const auto push = [&noteEvents, &noteCount](nc::eightoheight::NoteEvent::Type type, int note,
                                                    float velocity) {
            if (noteCount >= kMaxNoteEvents) return;
            noteEvents[static_cast<std::size_t>(noteCount)] =
                nc::eightoheight::NoteEvent{type, note, velocity};
            ++noteCount;
        };

        for (const Event& event : events) {
            switch (event.type) {
                case EventType::ParamValue:
                    if (event.param >= 0 && event.param < kNumParams &&
                        std::isfinite(event.value)) {
                        targets_[static_cast<std::size_t>(event.param)].store(
                            params_.info(event.param).clamp(
                                params_.denormalise(event.param, event.value)),
                            std::memory_order_relaxed);
                    }
                    break;

                case EventType::NoteOn:
                    // Velocity-0 note-on is a note-off, as juce::MidiMessage
                    // treats it.
                    if (event.value > 0.0f) push(nc::eightoheight::NoteEvent::Type::noteOn, event.note,
                                                 event.value);
                    else push(nc::eightoheight::NoteEvent::Type::noteOff, event.note, 0.0f);
                    break;

                case EventType::NoteOff:
                    push(nc::eightoheight::NoteEvent::Type::noteOff, event.note, 0.0f);
                    break;

                case EventType::Midi: {
                    const auto status = static_cast<std::uint8_t>(event.midi[0] & 0xF0u);
                    const int data1 = event.midi[1];
                    const int data2 = event.midi[2];

                    if (status == 0x90u) {
                        if (data2 > 0) {
                            push(nc::eightoheight::NoteEvent::Type::noteOn, data1,
                                 static_cast<float>(data2) / 127.0f);
                        } else {
                            push(nc::eightoheight::NoteEvent::Type::noteOff, data1, 0.0f);
                        }
                    } else if (status == 0x80u) {
                        push(nc::eightoheight::NoteEvent::Type::noteOff, data1, 0.0f);
                    } else if (status == 0xB0u) {
                        if (data1 == 123) push(nc::eightoheight::NoteEvent::Type::allNotesOff, -1, 0.0f);
                        else if (data1 == 120)
                            push(nc::eightoheight::NoteEvent::Type::allSoundOff, -1, 0.0f);
                    }
                    break;
                }

                default:
                    break;
            }
        }

        float* left = audio.channels[0];
        float* right = audio.numChannels > 1 ? audio.channels[1] : nullptr;

        if (left != nullptr) {
            engine_.process(left, right, audio.numFrames,
                            std::span<const nc::eightoheight::NoteEvent>(noteEvents.data(),
                                                                    static_cast<std::size_t>(
                                                                        noteCount)),
                            readBlockParams(), readCharacterSettings());
        }

        // Peaks, meters and the scope ring.
        float peakL = 0.0f;
        float peakR = 0.0f;

        if (left != nullptr) {
            const int frames = audio.numFrames;
            for (int i = 0; i < frames; ++i) {
                const float l = left[i];
                const float r = right != nullptr ? right[i] : l;
                peakL = std::max(peakL, std::fabs(l));
                peakR = std::max(peakR, std::fabs(r));
                scope_.write(l, r);
            }
        }

        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1.0e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1.0e-6f)));
    }

    // --------------------------------------------------------------- params
    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams || !std::isfinite(plainValue)) return;
        targets_[static_cast<std::size_t>(index)].store(params_.info(index).clamp(plainValue),
                                                        std::memory_order_relaxed);
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // ---------------------------------------------------------------- state
    // Payload v1: u32 magic "N808" | u32 version | u32 count |
    //             count x (u64 stableId, f32 plain value)
    void saveState(StateWriter& writer) const override {
        writer.writeU32(kStateMagic);
        writer.writeU32(kStateVersion);
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t magic = 0;
        std::uint32_t version = 0;
        std::uint32_t count = 0;
        if (!reader.readU32(magic) || magic != kStateMagic) return false;
        if (!reader.readU32(version) || version == 0 || version > kStateVersion) return false;
        if (!reader.readU32(count) || count > static_cast<std::uint32_t>(kMaxParams)) return false;

        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float value = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(value)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam && std::isfinite(value)) {
                targets_[static_cast<std::size_t>(index)].store(params_.info(index).clamp(value),
                                                                std::memory_order_relaxed);
            }
        }
        return true;
    }

    // ------------------------------------------------------------- programs
    // The original factory bank. Recall only touches the seven parameters the
    // JUCE setCurrentProgram touched; everything else keeps its value.
    int numPrograms() const override { return kNumPresets; }

    const char* programName(int index) const override {
        if (index < 0 || index >= kNumPresets) return nullptr;
        return kPresetNames[index];
    }

    int currentProgram() const override { return currentProgram_; }

    void setProgram(int index) override {
        if (index < 0 || index >= kNumPresets) return;
        currentProgram_ = index;

        const Preset& preset = kPresets[index];
        targets_[kAPitchTime].store(preset.pitchTime, std::memory_order_relaxed);
        targets_[kADecay].store(preset.ampDecay, std::memory_order_relaxed);
        targets_[kASustain].store(preset.sustain, std::memory_order_relaxed);
        targets_[kCLevel].store(preset.subLevel, std::memory_order_relaxed);
        targets_[kCDamping].store(preset.subDamping, std::memory_order_relaxed);
        targets_[kGGlideTime].store(preset.glide, std::memory_order_relaxed);
        targets_[kAWave].store(static_cast<float>(preset.wave), std::memory_order_relaxed);
    }

    // Test/insight access to the ported engine (message thread while stopped).
    nc::eightoheight::Engine& engine() noexcept { return engine_; }
    const nc::eightoheight::Engine& engine() const noexcept { return engine_; }

  private:
    struct Preset {
        float pitchTime;
        float ampDecay;
        float sustain;
        float subLevel;
        float subDamping;
        float glide;
        int wave;
    };

    static constexpr int kNumPresets = 4;
    static constexpr const char* kPresetNames[kNumPresets] = {"Sub 808", "Long Boom",
                                                             "Punch 808", "Distorted Slide"};
    static constexpr Preset kPresets[kNumPresets] = {
        {350.0f, 1200.0f, 0.0f, 0.0f, 0.4f, 0.0f, 0},
        {200.0f, 3200.0f, 0.55f, 0.35f, 0.55f, 0.0f, 0},
        {90.0f, 700.0f, 0.0f, 0.15f, 0.3f, 0.0f, 1},
        {260.0f, 1800.0f, 0.2f, 0.5f, 0.7f, 120.0f, 2},
    };

    static constexpr std::uint32_t kStateMagic = 0x3830384Eu; // "N808"
    static constexpr std::uint32_t kStateVersion = 1;
    static constexpr int kMaxNoteEvents = 1024; // opk::EventList capacity

    float value(Param p) const noexcept {
        return targets_[static_cast<std::size_t>(p)].load(std::memory_order_relaxed);
    }

    nc::eightoheight::BlockParams readBlockParams() const noexcept {
        nc::eightoheight::BlockParams p;
        p.wave = static_cast<nc::eightoheight::Wave>(
            std::clamp(static_cast<int>(value(kAWave)), 0, 4));
        p.pitchAttackSt = value(kAPitchAtk);
        p.pitchDecaySt = value(kAPitchDec);
        p.pitchCurve = value(kAPitchCurve);
        p.pitchTimeMs = std::max(5.0f, value(kAPitchTime));
        p.ampDecayMs = std::max(10.0f, value(kADecay));
        p.sustain = std::clamp(value(kASustain), 0.0f, 1.0f);
        p.levelDb = value(kALevel);

        p.subLevel = std::clamp(value(kCLevel), 0.0f, 1.0f);
        p.subDamping = std::clamp(value(kCDamping), 0.0f, 1.0f);
        p.subTilt = std::clamp(value(kCTilt), -100.0f, 100.0f) / 100.0f;

        p.glideMs = std::max(0.0f, value(kGGlideTime));
        p.glideConstantRate = value(kGGlideMode) > 0.5f;
        p.voiceLimit = std::clamp(static_cast<int>(value(kGVoices)), 1,
                                  nc::eightoheight::maxVoiceCount);

        p.monoLock = value(kMLockOn) > 0.5f;
        p.monoCrossoverHz = value(kMXover);

        p.subsonicHz = value(kOutSubFilter);
        p.clipCeilingDb = value(kOutClip);
        p.outputDb = value(kOutLevel);
        return p;
    }

    nc::engine::CharacterSettings readCharacterSettings() const noexcept {
        nc::engine::CharacterSettings settings;
        settings.on = value(kPcOn) > 0.5f;
        settings.circuit = static_cast<nc::engine::CharacterCircuit>(std::clamp(
            static_cast<int>(value(kPcCircuit)), 0, nc::engine::numCharacterCircuits - 1));
        settings.driveDb = std::clamp(value(kPcDrive), 0.0f, 24.0f);
        settings.iron = std::clamp(value(kPcIron), 0.0f, 1.0f);
        settings.tone = std::clamp(value(kPcTone), -1.0f, 1.0f);
        settings.outputDb = std::clamp(value(kPcOut), -24.0f, 12.0f);
        settings.mix = 1.0f;
        return settings;
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;
    std::array<std::atomic<float>, kNumParams> targets_{};
    nc::eightoheight::Engine engine_;
    int currentProgram_ = 0;

    double sampleRate_ = kDefaultSampleRate;
    int maxBlockSize_ = kDefaultBlockSize;
};

} // namespace opk::plugins
