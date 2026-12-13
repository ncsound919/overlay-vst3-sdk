#pragma once

// Nexus Reverb on OPK: the eight-line FDN reverb engine from the JUCE plugin,
// re-expressed against opk::Plugin.
//
//   input -> predelay -> 4x allpass diffusion -> 8-line Hadamard FDN
//         -> damping + per-line decay gain -> early reflections
//         -> tone section (HP/LP/shelves/peak) -> mid/side width
//         -> dry/wet -> output gain
//
// The engine keeps its own coefficient cache and only rebuilds when a setting
// really changed, so reading the parameter atomics once per block is cheap.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>

#include <opk/plugin.h>
#include <opk/response.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "dsp/ReverbEngine.h"
#include "opk_params.generated.h"

namespace opk::plugins {

class NexusReverbPlugin final : public Plugin {
  public:
    enum Param : int {
        kMode = 0,
        kSize,
        kDecay,
        kDamping,
        kPredelay,
        kDiffusion,
        kEarly,
        kModDepth,
        kModRate,
        kStereo,
        kWidth,
        kEqLow,
        kEqMid,
        kEqHigh,
        kLowCut,
        kHighCut,
        kMix,
        kOutput,
        kFreeze,
        kNumParams,
    };

    NexusReverbPlugin() noexcept {
        static_assert(opk::generated::kNexusReverbParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerNexusReverbParams(params_);
        opk::generated::registerNexusReverbMeters(meters_);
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
                                      false};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }
    ResponseCurve* response() noexcept override { return &response_; }

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlockSize_ = std::max(1, context.maxBlockSize);

        engine_.prepare(sampleRate_, maxBlockSize_);
        engine_.updateConfig(settings());

        // Log-frequency grid for the tone response display.
        std::array<float, kResponsePoints> grid{};
        for (int i = 0; i < kResponsePoints; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(kResponsePoints - 1);
            responseFreqs_[static_cast<std::size_t>(i)] =
                static_cast<float>(20.0 * std::pow(1000.0, t));
            grid[static_cast<std::size_t>(i)] = responseFreqs_[static_cast<std::size_t>(i)];
        }
        response_.setFrequencyGrid(grid.data(), kResponsePoints);
        responseDirty_ = true;
        lastParamHash_ = 0;
        prepared_ = true;

        reset();
    }

    void reset() override {
        engine_.reset();

        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();

        responseDirty_ = true;
        lastParamHash_ = 0;
    }

    OPK_NONBLOCKING void process(const ProcessContext&, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid() || !prepared_) return;

        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            }
        }

        const int channels = std::min(audio.numChannels, 2);
        if (channels <= 0 || audio.numFrames <= 0) return;

        float* left = audio.channels[0];
        float* right = channels > 1 ? audio.channels[1] : nullptr;

        engine_.process(left, right, audio.numFrames, settings());

        float peakL = 0.0f;
        float peakR = 0.0f;
        for (int i = 0; i < audio.numFrames; ++i) {
            const float l = left[i];
            const float r = right != nullptr ? right[i] : l;
            peakL = std::max(peakL, std::fabs(l));
            peakR = std::max(peakR, std::fabs(r));
            scope_.write(l, r);
        }

        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1e-6f)));

        updateResponse();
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
            if (index != kInvalidParam) {
                targets_[static_cast<std::size_t>(index)].store(
                    params_.denormalise(index, normalised), std::memory_order_relaxed);
            }
        }
        return true;
    }

  private:
    float p(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    nexus::Settings settings() const noexcept {
        nexus::Settings s;
        s.mode = static_cast<int>(p(kMode));
        s.size = p(kSize);
        s.decay = p(kDecay);
        s.damping = p(kDamping);
        s.preDelay = p(kPredelay);
        s.diffusion = p(kDiffusion);
        s.early = p(kEarly);
        s.modDepth = p(kModDepth);
        s.modRate = p(kModRate);
        s.stereo = p(kStereo);
        s.width = p(kWidth) * 0.01f;
        s.eqLow = p(kEqLow);
        s.eqMid = p(kEqMid);
        s.eqHigh = p(kEqHigh);
        s.lowCut = p(kLowCut);
        s.highCut = p(kHighCut);
        s.mix = p(kMix) * 0.01f;
        s.outputDb = p(kOutput);
        s.freeze = p(kFreeze) > 0.5f;
        return s;
    }

    std::uint32_t responseParamHash() const noexcept {
        std::uint32_t hash = 2166136261u;
        auto mix = [&hash](float value) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            hash = (hash ^ bits) * 16777619u;
        };
        mix(p(kLowCut));
        mix(p(kHighCut));
        mix(p(kEqLow));
        mix(p(kEqMid));
        mix(p(kEqHigh));
        return hash;
    }

    void updateResponse() noexcept {
        const std::uint32_t hash = responseParamHash();
        if (!responseDirty_ && hash == lastParamHash_) return;
        lastParamHash_ = hash;
        responseDirty_ = false;

        for (int i = 0; i < response_.pointCount(); ++i) {
            response_.setGainDb(i, engine_.responseDb(responseFreqs_[static_cast<std::size_t>(i)]));
        }
    }

    static constexpr int kResponsePoints = 96;

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;
    ResponseCurve response_;

    std::array<std::atomic<float>, kNumParams> targets_{};

    nexus::Engine engine_;

    double sampleRate_ = kDefaultSampleRate;
    int maxBlockSize_ = kDefaultBlockSize;
    bool prepared_ = false;

    std::array<float, kResponsePoints> responseFreqs_{};
    std::uint32_t lastParamHash_ = 0;
    bool responseDirty_ = true;
};

} // namespace opk::plugins
