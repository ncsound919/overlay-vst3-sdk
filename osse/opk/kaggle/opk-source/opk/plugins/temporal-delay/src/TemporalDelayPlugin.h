#pragma once

// Temporal Delay: OPK plugin wrapping temporal::Engine from the
// Temporal-Delay workspace project (Source/Dsp/DelayEngine.h). Tape-style
// stereo delay with wow/flutter, diffusion, ping-pong, ducking and width.
//
// The engine header expects a JUCE audio buffer and a few JUCE helpers; the
// local Csdsp.h shim provides just those pieces, so no JUCE is linked.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

#include "Csdsp.h"
#include <DelayEngine.h>
#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>
#include <synth_foundation/SmoothedValue.h>

#include "opk_params.generated.h"

namespace opk::plugins {

class TemporalDelayPlugin final : public Plugin {
  public:
    enum Param : int {
        kTimeMs = 0,
        kFeedback,
        kDiffusion,
        kPingPong,
        kLowCut,
        kHighCut,
        kDrive,
        kWidth,
        kMix,
        kOutput,
        kNumParams,
    };

    TemporalDelayPlugin() {
        static_assert(opk::generated::kTemporalDelayParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerTemporalDelayParams(params_);
        opk::generated::registerTemporalDelayMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
    }

    const PluginInfo& info() const noexcept override {
        static const PluginInfo kInfo{opk::generated::kPluginName, opk::generated::kPluginVendor,
                                      opk::generated::kPluginVersion,
                                      opk::generated::kPluginUniqueId, false};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlock_ = context.maxBlockSize > 0 ? context.maxBlockSize : kDefaultBlockSize;
        scratchR_.assign(static_cast<std::size_t>(maxBlock_), 0.0f);
        engine_.prepare(sampleRate_, maxBlock_);
        for (auto& smoother : smoothed_)
            smoother.setSampleRate(sampleRate_);
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setSmoothTimeMs(params_.info(i).smoothMs);
        }
        reset();
    }

    void reset() override {
        engine_.reset();
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setImmediate(
                targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }
        updateSettings();
        for (int i = 0; i < meters_.size(); ++i)
            meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    OPK_NONBLOCKING void process(const ProcessContext&, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        const int frames = audio.numFrames;
        if (frames <= 0 || frames > maxBlock_) return;

        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            }
        }

        updateSettings();

        float* const outL = audio.channels[0];
        float* const outR = audio.numChannels > 1 ? audio.channels[1] : scratchR_.data();
        float* channels[2] = {outL, outR};
        juce::AudioBuffer<float> buffer(channels, 2, frames);
        engine_.process(buffer, settings_);

        float peakL = 0.0f;
        float peakR = 0.0f;
        for (int i = 0; i < frames; ++i) {
            peakL = std::max(peakL, std::fabs(outL[i]));
            peakR = std::max(peakR, std::fabs(outR[i]));
            scope_.write(outL[i], outR[i]);
        }
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1e-6f)));
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index >= 0 && index < kNumParams) {
            targets_[static_cast<std::size_t>(index)].store(plainValue, std::memory_order_relaxed);
        }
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
    void updateSettings() noexcept {
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setTarget(
                targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }
        settings_.timeMs = smoothed_[kTimeMs].next();
        settings_.feedback = smoothed_[kFeedback].next();
        settings_.diffusion = smoothed_[kDiffusion].next();
        settings_.pingPong = smoothed_[kPingPong].next();
        settings_.lowCut = smoothed_[kLowCut].next();
        settings_.highCut = smoothed_[kHighCut].next();
        settings_.drive = smoothed_[kDrive].next();
        settings_.width = smoothed_[kWidth].next();
        settings_.mix = smoothed_[kMix].next();
        settings_.outputDb = smoothed_[kOutput].next();
        settings_.synced = false;
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;
    std::array<synth_foundation::SmoothedValue, kNumParams> smoothed_{};
    std::array<std::atomic<float>, kNumParams> targets_{};

    temporal::Engine engine_;
    temporal::Settings settings_;
    std::vector<float> scratchR_;

    double sampleRate_ = kDefaultSampleRate;
    int maxBlock_ = kDefaultBlockSize;
};

} // namespace opk::plugins
