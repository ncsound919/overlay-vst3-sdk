#pragma once

// Percussion on OPK.
//
// Ported from the JUCE plugin `Percussion`
// (`E:\VST PLUGINS\Percussion\source\PERCUSSION VST`): a 24-pad procedural
// drum instrument with 16 voices, MPC-style performance features, note
// repeat, arp, per-pad delay/reverb sends and an analog output boundary.
//
// The engine is a framework-free port in `percussion/PercussionEngine.h`; this
// header is the `opk::Plugin` shell: parameter registry, MIDI/event dispatch,
// meters, scope, response curve, programs and state.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <opk/plugin.h>
#include <opk/response.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "opk_params.generated.h"
#include "percussion/PercussionEngine.h"

namespace opk::plugins {

class PercussionPlugin final : public Plugin {
  public:
    // params.json order (codegen emits the same order). Permanent.
    enum Param : int {
        kTune = 0,
        kDecay,
        kTone,
        kSnap,
        kDrive,
        kLevel,
        kWave,
        kPitchDrop,
        kPitchDecay,
        kSubMix,
        kCutoff,
        kResonance,
        kGlide,
        kGlideTime,
        kBpm,
        kNoteRepeat,
        kRepeatRate,
        kLevels,
        kLevelsBase,
        kRoundRobin,
        kVelocityLayers,
        kDelayTime,
        kDelayFeedback,
        kDelayReturn,
        kReverbReturn,
        kArpMode,
        kArpRate,
        kClockSync,
        kUniMix,
        kUniOversample,
        kUniAutogain,
        kNumParams,
    };

    static constexpr int kNumPads = percussion::numPads;
    static constexpr int kResponsePoints = 96;

    PercussionPlugin() noexcept {
        static_assert(opk::generated::kPercussionParams.size() ==
                          static_cast<std::size_t>(kNumParams),
                      "params.json and the Param enum are out of sync");
        opk::generated::registerPercussionParams(params_);
        opk::generated::registerPercussionMeters(meters_);
        meterOutL_ = meters_.find("out.l");
        meterOutR_ = meters_.find("out.r");
        meterVoices_ = meters_.find("voices");
        for (int pad = 0; pad < kNumPads; ++pad) {
            char id[8] = {};
            std::snprintf(id, sizeof(id), "pad.%02d", pad + 1);
            meterPads_[static_cast<std::size_t>(pad)] = meters_.find(id);
        }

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
    ResponseCurve* response() noexcept override { return &response_; }

    // Same role as the original Processor's public `engine` member: tests and
    // message-thread pad configuration (mute groups, sends) reach the engine.
    percussion::Engine& engine() noexcept { return engine_; }

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlockSize_ = context.maxBlockSize > 0 ? context.maxBlockSize : kDefaultBlockSize;
        engine_.prepare(sampleRate_, maxBlockSize_);

        // Log-frequency grid for the UI response curve.
        std::array<float, kResponsePoints> grid{};
        for (int i = 0; i < kResponsePoints; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(kResponsePoints - 1);
            responseFreqs_[static_cast<std::size_t>(i)] =
                static_cast<float>(20.0 * std::pow(1000.0, t));
            grid[static_cast<std::size_t>(i)] =
                static_cast<float>(responseFreqs_[static_cast<std::size_t>(i)]);
        }
        response_.setFrequencyGrid(grid.data(), kResponsePoints);
        lastResponseCutoff_ = -1.0f;
        lastResponseReso_ = -1.0f;

        reset();
    }

    void reset() override {
        engine_.reset();
        uniDcX1_[0] = uniDcX1_[1] = 0.0f;
        uniDcY1_[0] = uniDcY1_[1] = 0.0f;
        uiPeakL_ = 0.0f;
        uiPeakR_ = 0.0f;

        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
        updateResponse();
    }

    // Everything is sample-aligned (IIR filter, delay lines reported through
    // the dry path); no latency to report.
    int latencySamples() const override { return 0; }

    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        const int frames = audio.numFrames;
        if (frames <= 0) return;

        for (int channel = 0; channel < audio.numChannels; ++channel) {
            if (audio.channels[channel] != nullptr)
                std::fill_n(audio.channels[channel], frames, 0.0f);
        }

        float* left = audio.channels[0];
        if (left == nullptr) return;
        float* right = audio.numChannels > 1 ? audio.channels[1] : nullptr;

        // 1. Host parameter automation and MIDI (the original handles all MIDI
        //    events before rendering the block, so sample offsets are ignored).
        for (const Event& event : events) {
            switch (event.type) {
                case EventType::ParamValue:
                    if (event.param >= 0 && event.param < kNumParams) {
                        targets_[static_cast<std::size_t>(event.param)].store(
                            params_.denormalise(event.param, event.value),
                            std::memory_order_relaxed);
                    }
                    break;
                case EventType::NoteOn:
                    if (event.note < 0) break;
                    if (event.value <= 0.0f)
                        engine_.noteOff(event.note);
                    else
                        engine_.noteOn(event.note, event.value);
                    break;
                case EventType::NoteOff:
                    if (event.note >= 0) engine_.noteOff(event.note);
                    break;
                case EventType::Midi: {
                    const std::uint8_t status = event.midi[0];
                    const std::uint8_t data1 = event.midi[1];
                    const std::uint8_t data2 = event.midi[2];
                    const std::uint8_t kind = static_cast<std::uint8_t>(status & 0xF0u);
                    if (kind == 0x90u) {
                        if (data2 == 0)
                            engine_.noteOff(data1);
                        else
                            engine_.noteOn(data1, static_cast<float>(data2) / 127.0f);
                    } else if (kind == 0x80u) {
                        engine_.noteOff(data1);
                    } else if (kind == 0xB0u && data1 == 123u) {
                        engine_.allNotesOff();
                    }
                    break;
                }
                case EventType::Transport:
                    break;
            }
        }

        // 2. Render the drum engine.
        const percussion::Settings settings = readSettings(context);
        engine_.processBlock(left, right, frames, settings);

        // 3. Unified standard layer, as far as the source workspace's
        //    vst-unified library implements it: an empty FX chain, a
        //    passthrough auto-gain and oversampler, a DC blocker and the
        //    dry/wet mix. The oversample / auto-gain parameters are stored so
        //    the host surface matches the original.
        processUnified(left, right, frames, audio.numChannels);

        // 4. Meters and scope from the final output.
        float peakL = 0.0f;
        float peakR = 0.0f;
        for (int i = 0; i < frames; ++i) {
            peakL = std::max(peakL, std::fabs(left[i]));
            if (right != nullptr) peakR = std::max(peakR, std::fabs(right[i]));
            scope_.write(left[i], right != nullptr ? right[i] : left[i]);
        }
        if (right == nullptr) peakR = peakL;

        uiPeakL_ = std::max(peakL, uiPeakL_ * 0.996f);
        uiPeakR_ = std::max(peakR, uiPeakR_ * 0.996f);
        meters_.setValue(meterOutL_, gainToDb(uiPeakL_));
        meters_.setValue(meterOutR_, gainToDb(uiPeakR_));
        meters_.setValue(meterVoices_, static_cast<float>(engine_.getActiveVoiceCount()));

        const auto activity = engine_.getPadActivity();
        for (int pad = 0; pad < kNumPads; ++pad)
            meters_.setValue(meterPads_[static_cast<std::size_t>(pad)],
                             activity[static_cast<std::size_t>(pad)]);

        updateResponse();
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(params_.info(index).clamp(plainValue),
                                                       std::memory_order_relaxed);
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // Pad grid triggers from the surface buttons (`pad.01`..`pad.24`); the
    // engine queues them for the audio thread.
    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        (void)payload;
        if (actionId.size() <= 4 || actionId.substr(0, 4) != "pad.") return {};
        int pad = 0;
        for (const char c : actionId.substr(4)) {
            if (c < '0' || c > '9') return {};
            pad = pad * 10 + (c - '0');
        }
        if (pad >= 1 && pad <= kNumPads) engine_.triggerPadFromUI(pad - 1);
        return {};
    }

    // ------------------------------------------------------------- programs --
    int numPrograms() const override { return static_cast<int>(presets().size()); }

    const char* programName(int index) const override {
        if (index < 0 || index >= numPrograms()) return nullptr;
        return presets()[static_cast<std::size_t>(index)].name;
    }

    int currentProgram() const override { return currentProgram_; }

    void setProgram(int index) override {
        if (index < 0 || index >= numPrograms()) return;
        currentProgram_ = index;
        for (int i = 0; i < kNumParams; ++i)
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        for (const auto& [param, value] : presets()[static_cast<std::size_t>(index)].overrides)
            targets_[static_cast<std::size_t>(param)].store(params_.info(param).clamp(value),
                                                            std::memory_order_relaxed);
    }

    // ---------------------------------------------------------------- state --
    void saveState(StateWriter& writer) const override {
        writer.writeU32(kStateMagic);
        writer.writeU32(kStateVersion);
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(params_.normalise(
                i, targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
        }
        writer.writeU32(static_cast<std::uint32_t>(kNumPads));
        for (int pad = 0; pad < kNumPads; ++pad) {
            writer.writeU8(static_cast<std::uint8_t>(engine_.getPadMuteGroup(pad)));
            writer.writeF32(engine_.getPadDelaySend(pad));
            writer.writeF32(engine_.getPadReverbSend(pad));
        }
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t magic = 0;
        std::uint32_t version = 0;
        std::uint32_t count = 0;
        if (!reader.readU32(magic) || magic != kStateMagic) return false;
        if (!reader.readU32(version) || version > kStateVersion) return false;
        if (!reader.readU32(count) || count > static_cast<std::uint32_t>(kNumParams)) return false;

        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float normalised = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(normalised)) return false;
            if (!std::isfinite(normalised)) continue;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam) {
                targets_[static_cast<std::size_t>(index)].store(
                    params_.denormalise(index, normalised), std::memory_order_relaxed);
            }
        }

        std::uint32_t padCount = 0;
        if (!reader.readU32(padCount)) return false;
        if (padCount > static_cast<std::uint32_t>(kNumPads)) return false;
        for (std::uint32_t pad = 0; pad < padCount; ++pad) {
            std::uint8_t group = 0;
            float delaySend = 0.0f;
            float reverbSend = 0.0f;
            if (!reader.readU8(group) || !reader.readF32(delaySend) || !reader.readF32(reverbSend))
                return false;
            if (std::isfinite(delaySend) && std::isfinite(reverbSend)) {
                engine_.setPadMuteGroup(static_cast<int>(pad), static_cast<int>(group));
                engine_.setPadDelaySend(static_cast<int>(pad), delaySend);
                engine_.setPadReverbSend(static_cast<int>(pad), reverbSend);
            }
        }
        return true;
    }

  private:
    float p(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    percussion::Settings readSettings(const ProcessContext& context) const noexcept {
        percussion::Settings s;
        s.tune = p(kTune);
        s.decay = p(kDecay);
        s.tone = p(kTone);
        s.snap = p(kSnap);
        s.drive = p(kDrive);
        s.level = p(kLevel);
        s.wave = static_cast<int>(p(kWave));
        s.pitchDrop = p(kPitchDrop);
        s.pitchDecay = p(kPitchDecay);
        s.subMix = p(kSubMix);
        s.cutoff = p(kCutoff);
        s.resonance = p(kResonance);
        s.glide = p(kGlide) > 0.5f;
        s.glideTime = p(kGlideTime);

        s.bpm = p(kBpm);
        s.noteRepeat = p(kNoteRepeat) > 0.5f;
        {
            static constexpr float repeatRates[] = {1.0f, 2.0f, 4.0f, 8.0f};
            s.repeatRate =
                repeatRates[std::clamp(static_cast<int>(p(kRepeatRate)), 0, 3)];
        }

        s.levelsMode = static_cast<int>(p(kLevels));
        s.levelsBase = static_cast<int>(p(kLevelsBase)) - 1;
        s.roundRobin = static_cast<int>(p(kRoundRobin));
        s.velocityLayers = static_cast<int>(p(kVelocityLayers));
        s.delayTime = p(kDelayTime);
        s.delayFeedback = p(kDelayFeedback);
        s.delayReturn = p(kDelayReturn);
        s.reverbReturn = p(kReverbReturn);
        s.arpOn = static_cast<int>(p(kArpMode)) > 0;
        s.arpMode = std::max(0, static_cast<int>(p(kArpMode)) - 1);
        {
            static constexpr float arpRates[] = {1.0f, 2.0f, 4.0f, 8.0f};
            s.arpRate = arpRates[std::clamp(static_cast<int>(p(kArpRate)), 0, 3)];
        }
        s.syncToHost = p(kClockSync) > 0.5f;
        s.hostBpm = static_cast<float>(context.transport.bpm);
        s.hostPlaying = context.transport.playing;
        return s;
    }

    void processUnified(float* left, float* right, int frames, int channels) noexcept {
        const float mix = std::clamp(p(kUniMix), 0.0f, 100.0f) * 0.01f;
        (void)p(kUniAutogain);
        (void)p(kUniOversample);

        float* channelData[2] = {left, right};
        for (int ch = 0; ch < channels && ch < 2; ++ch) {
            float* data = channelData[ch];
            if (data == nullptr) continue;
            float& x1 = uniDcX1_[static_cast<std::size_t>(ch)];
            float& y1 = uniDcY1_[static_cast<std::size_t>(ch)];
            for (int i = 0; i < frames; ++i) {
                const float dry = data[i];
                const float y = dry - x1 + 0.995f * y1;
                x1 = dry;
                y1 = y;
                data[i] = dry * (1.0f - mix) + y * mix;
            }
        }
    }

    static float gainToDb(float gain) noexcept {
        return 20.0f * std::log10(std::max(gain, 1.0e-6f));
    }

    void updateResponse() noexcept {
        const float cutoff = p(kCutoff);
        const float reso = p(kResonance);
        if (cutoff == lastResponseCutoff_ && reso == lastResponseReso_) return;
        lastResponseCutoff_ = cutoff;
        lastResponseReso_ = reso;

        percussion::dsp::Biquad probe;
        probe.set(percussion::dsp::Biquad::Type::lowpass, sampleRate_, cutoff, 0.7 + reso * 0.3);
        for (int i = 0; i < response_.pointCount(); ++i) {
            const double hz = static_cast<double>(response_.frequency(i));
            response_.setGainDb(i, 20.0f * std::log10(std::max(probe.magnitudeAt(hz, sampleRate_), 1.0e-9f)));
        }
    }

    struct Preset {
        const char* name;
        std::span<const std::pair<int, float>> overrides;
    };

    static const std::array<Preset, 4>& presets() {
        static constexpr std::pair<int, float> kTightKick[] = {
            {kTune, -2.0f},   {kDecay, 0.35f},      {kTone, 0.35f},
            {kSnap, 0.45f},   {kDrive, 0.25f},      {kLevel, 0.85f},
            {kPitchDrop, 0.55f}, {kPitchDecay, 0.25f}, {kSubMix, 0.35f}};
        static constexpr std::pair<int, float> kBoomy808[] = {
            {kTune, -5.0f},   {kDecay, 0.75f},      {kTone, 0.25f},
            {kSnap, 0.2f},    {kDrive, 0.15f},      {kLevel, 0.9f},
            {kPitchDrop, 0.35f}, {kPitchDecay, 0.45f}, {kSubMix, 0.55f}};
        static constexpr std::pair<int, float> kSnappy[] = {
            {kTune, 2.0f},    {kDecay, 0.22f},      {kTone, 0.6f},
            {kSnap, 0.75f},   {kDrive, 0.35f},      {kLevel, 0.85f},
            {kPitchDrop, 0.7f}, {kPitchDecay, 0.15f}, {kSubMix, 0.15f}};
        static const std::array<Preset, 4> kPresets = {{
            {"Init (Default)", {}},
            {"Tight Kick", kTightKick},
            {"Boomy 808", kBoomy808},
            {"Snappy", kSnappy},
        }};
        return kPresets;
    }

    static constexpr std::uint32_t kStateMagic = 0x53435250u; // "PRCS"
    static constexpr std::uint32_t kStateVersion = 1;

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterOutL_ = kInvalidMeter;
    MeterIndex meterOutR_ = kInvalidMeter;
    MeterIndex meterVoices_ = kInvalidMeter;
    std::array<MeterIndex, kNumPads> meterPads_{};
    Scope scope_;
    ResponseCurve response_;
    std::array<float, kResponsePoints> responseFreqs_{};

    std::array<std::atomic<float>, kNumParams> targets_{};
    percussion::Engine engine_;

    double sampleRate_ = kDefaultSampleRate;
    int maxBlockSize_ = kDefaultBlockSize;

    float uiPeakL_ = 0.0f;
    float uiPeakR_ = 0.0f;
    float uniDcX1_[2] = {0.0f, 0.0f};
    float uniDcY1_[2] = {0.0f, 0.0f};

    float lastResponseCutoff_ = -1.0f;
    float lastResponseReso_ = -1.0f;

    int currentProgram_ = 0;
};

} // namespace opk::plugins
