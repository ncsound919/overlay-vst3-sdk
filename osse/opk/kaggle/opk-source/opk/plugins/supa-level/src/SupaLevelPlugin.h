#pragma once

// Supa Level on OPK: the JUCE-free spectral engine from the original plugin
// (24-Bark masking, excess-normalised tame/recover gain, cepstral minimum
// phase, loudness-matched A/B, soft-clip limiter) wrapped in opk::Plugin.
//
// The engine under src/dsp/ is copied verbatim from the JUCE plugin's
// Source/Dsp (it never included JUCE); only the processor shell is rewritten.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include <opk/plugin.h>
#include <opk/response.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "dsp/SupaLevelEngine.h"
#include "opk_params.generated.h"

namespace opk::plugins {

class SupaLevelPlugin final : public Plugin {
  public:
    enum Param : int {
        kRecover = 0,
        kTame,
        kBias,
        kBrighten,
        kBoost,
        kListen,
        kLimit,
        kOutGain,
        kLink,
        kMinPhase,
        kPunch,
        kEarWt,
        kLoudMatch,
        kToneLearn,
        kBypass,
        kNumParams,
    };

    SupaLevelPlugin() noexcept {
        static_assert(opk::generated::kSupaLevelParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerSupaLevelParams(params_);
        opk::generated::registerSupaLevelMeters(meters_);
        meterTruePeak_ = meters_.find("true_peak");
        meterMatch_ = meters_.find("match_db");
        meterLimit_ = meters_.find("limit_active");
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

        engine.prepare(sampleRate_, maxBlockSize_);

        // Latency-compensated bypass ring (same as the JUCE processor).
        dryDelay_ = engine.latencySamples();
        dryL_.assign(static_cast<std::size_t>(std::max(1, dryDelay_)), 0.0f);
        dryR_.assign(static_cast<std::size_t>(std::max(1, dryDelay_)), 0.0f);
        dryWritePos_ = 0;

        // Applied-gain curve for the response visualiser: 64 points spread
        // over the STFT bins.
        std::array<float, kCurvePoints> grid{};
        const double binHz = sampleRate_ / static_cast<double>(supalevel::dsp::kFftSize);
        for (int i = 0; i < kCurvePoints; ++i) {
            const int bin = 1 + (i * (supalevel::dsp::kNumBins - 1)) / kCurvePoints;
            grid[static_cast<std::size_t>(i)] = static_cast<float>(bin * binHz);
        }
        response_.setFrequencyGrid(grid.data(), kCurvePoints);

        reset();
    }

    void reset() override {
        engine.reset();
        std::fill(dryL_.begin(), dryL_.end(), 0.0f);
        std::fill(dryR_.begin(), dryR_.end(), 0.0f);
        dryWritePos_ = 0;
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        for (int i = 0; i < response_.pointCount(); ++i) response_.setGainDb(i, 0.0f);
        scope_.clear();
    }

    int latencySamples() const override { return engine.latencySamples(); }

    OPK_NONBLOCKING void process(const ProcessContext&, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            }
        }

        const int frames = audio.numFrames;
        if (frames == 0) return;

        float* left = audio.channels[0];
        float* right = audio.numChannels > 1 ? audio.channels[1] : nullptr;

        if (b(kBypass)) {
            // Delay the dry path by the reported latency so toggling bypass
            // does not shift timing (the host compensates for it).
            if (dryDelay_ > 0 && static_cast<int>(dryL_.size()) == dryDelay_) {
                for (int i = 0; i < frames; ++i) {
                    const std::size_t pos = static_cast<std::size_t>(dryWritePos_);
                    const float outL = dryL_[pos];
                    const float outR = dryR_[pos];
                    dryL_[pos] = left[i];
                    dryR_[pos] = right != nullptr ? right[i] : left[i];
                    dryWritePos_ = (dryWritePos_ + 1) % dryDelay_;
                    left[i] = outL;
                    if (right != nullptr) right[i] = outR;
                }
            }
            return;
        }

        supalevel::dsp::SupaLevelEngine::Params ep;
        ep.recover = p(kRecover);
        ep.tame = p(kTame);
        ep.bias = p(kBias);
        ep.brighten = p(kBrighten);
        ep.boost = p(kBoost);
        ep.listen = static_cast<int>(p(kListen) + 0.5f);
        ep.limit = b(kLimit);
        ep.outGainDb = p(kOutGain);
        ep.link = b(kLink);
        ep.minPhase = b(kMinPhase);
        ep.punch = b(kPunch);
        ep.earWeighting = b(kEarWt);
        ep.loudMatch = b(kLoudMatch);
        ep.toneLearn = b(kToneLearn);
        engine.setParams(ep);

        engine.process(left, right, frames);

        for (int i = 0; i < frames; ++i) {
            const float l = left[i];
            const float r = right != nullptr ? right[i] : l;
            scope_.write(l, r);
        }
        publishMeters();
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
    static constexpr int kCurvePoints = 64;

    float p(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }
    bool b(int index) const noexcept { return p(index) > 0.5f; }

    void publishMeters() noexcept {
        meters_.setValue(meterTruePeak_, static_cast<float>(engine.truePeakDb()));
        meters_.setValue(meterMatch_, static_cast<float>(engine.matchDb()));
        meters_.setValue(meterLimit_, engine.limitActive() ? 1.0f : 0.0f);

        const double* gains = engine.lastGainDb();
        const int points = response_.pointCount();
        for (int i = 0; i < points; ++i) {
            const int bin = std::min(supalevel::dsp::kNumBins - 1, (i * supalevel::dsp::kNumBins) / points);
            response_.setGainDb(i, static_cast<float>(gains[bin]));
        }
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterTruePeak_ = kInvalidMeter;
    MeterIndex meterMatch_ = kInvalidMeter;
    MeterIndex meterLimit_ = kInvalidMeter;
    Scope scope_;
    ResponseCurve response_;
    std::array<std::atomic<float>, kNumParams> targets_{};

    double sampleRate_ = kDefaultSampleRate;
    int maxBlockSize_ = kDefaultBlockSize;
    supalevel::dsp::SupaLevelEngine engine;
    std::vector<float> dryL_;
    std::vector<float> dryR_;
    int dryWritePos_ = 0;
    int dryDelay_ = 0;
};

} // namespace opk::plugins
