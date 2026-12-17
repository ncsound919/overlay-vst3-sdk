#pragma once

// Tone Wheel - an OPK SDK example effect.
//
// A small organ-flavoured tone shaper: a tube-ish asymmetric drive stage into
// a three-band "drawbar" tone stack (low shelf, mid peak, high shelf) built
// from the analog OTA state-variable filter, then mix and output trim.
// Everything is smoothed, sample-accurate events are honoured, and the plugin
// publishes output meters plus a waveform scope.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <span>

#include <AnalogCore.hpp>
#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>
#include <synth_foundation/SmoothedValue.h>

#include "opk_params.generated.h"

namespace opk::plugins {

class ToneWheelPlugin final : public Plugin {
  public:
    enum Param : int {
        kBass = 0,
        kMid,
        kTreble,
        kDrive,
        kMix,
        kOutput,
        kNumParams,
    };

    ToneWheelPlugin() noexcept {
        static_assert(opk::generated::kToneWheelParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerToneWheelParams(params_);
        opk::generated::registerToneWheelMeters(meters_);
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

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        for (auto& smoother : smoothed_) smoother.setSampleRate(sampleRate_);
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setSmoothTimeMs(params_.info(i).smoothMs);
        }

        const float fs = static_cast<float>(sampleRate_);
        for (Channel& channel : channels_) {
            channel.low.set(kLowFreqHz, kToneResonance, 0.0f, fs);
            channel.mid.set(kMidFreqHz, kToneResonance, 0.0f, fs);
            channel.high.set(kHighFreqHz, kToneResonance, 0.0f, fs);
            channel.dc.prepare(fs, kDcCutoffHz);
        }
        // At the centre frequency the SVF band-pass output peaks at 1/k, so
        // scale it by k to make a +12 dB mid drawbar actually +12 dB there.
        midBandScale_ = 2.0f - 1.75f * kToneResonance;

        reset();
    }

    void reset() override {
        for (Channel& channel : channels_) channel.reset();
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setImmediate(
                targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }
        controlCounter_ = 0;
        refreshControl();
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    OPK_NONBLOCKING void process(const ProcessContext&, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        const int frames = audio.numFrames;
        const int numChannels = audio.numChannels;

        std::size_t eventIndex = 0;
        float peakL = 0.0f;
        float peakR = 0.0f;

        for (int i = 0; i < frames; ++i) {
            // Sample-accurate parameter events.
            while (eventIndex < events.size() && events[eventIndex].sampleOffset <= i) {
                const Event& event = events[eventIndex++];
                if (event.type == EventType::ParamValue && event.param >= 0 &&
                    event.param < kNumParams) {
                    targets_[static_cast<std::size_t>(event.param)].store(
                        params_.denormalise(event.param, event.value), std::memory_order_relaxed);
                }
            }

            // Control-rate update. The counter runs across blocks so the
            // render is identical for any block partition.
            if ((controlCounter_ & 15) == 0) refreshControl();
            ++controlCounter_;

            const float inL = audio.channels[0][i];
            const float wetL = shape(channels_[0], inL);
            const float outL = inL + (wetL * outputGain_ - inL) * mix_;
            audio.channels[0][i] = outL;
            peakL = std::max(peakL, std::fabs(outL));

            float outR = outL;
            if (numChannels > 1) {
                const float inR = audio.channels[1][i];
                const float wetR = shape(channels_[1], inR);
                outR = inR + (wetR * outputGain_ - inR) * mix_;
                audio.channels[1][i] = outR;
                peakR = std::max(peakR, std::fabs(outR));
            }
            scope_.write(outL, outR);
        }
        if (numChannels <= 1) peakR = peakL;

        constexpr float kMeterFloor = 1e-6f;
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, kMeterFloor)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, kMeterFloor)));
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
    struct Channel {
        analog::OtaFilter low{};
        analog::OtaFilter mid{};
        analog::OtaFilter high{};
        analog::DcBlocker dc{};

        void reset() noexcept {
            low.reset();
            mid.reset();
            high.reset();
            dc.reset();
        }
    };

    static float dbToGain(float db) noexcept { return std::pow(10.0f, db * 0.05f); }

    // Advance every smoother one control tick and cache the derived values.
    // Called on the global 16-sample grid so block boundaries never matter.
    void refreshControl() noexcept {
        for (int p = 0; p < kNumParams; ++p) {
            smoothed_[static_cast<std::size_t>(p)].setTarget(
                targets_[static_cast<std::size_t>(p)].load(std::memory_order_relaxed));
        }
        bassGain_ = dbToGain(smoothed_[kBass].next());
        midGain_ = dbToGain(smoothed_[kMid].next());
        trebleGain_ = dbToGain(smoothed_[kTreble].next());
        drive_ = smoothed_[kDrive].next();
        mix_ = smoothed_[kMix].next();
        outputGain_ = dbToGain(smoothed_[kOutput].next());
        driveGain_ = 1.0f + kDriveRange * drive_;
        makeup_ = 1.0f / (1.0f + 3.0f * drive_);
    }

    // One sample of the wet path for one channel.
    float shape(Channel& channel, float x) noexcept {
        // Tube-ish stage: asymmetric soft clip crossfaded in by drive, so
        // drive = 0 is bit-exact unity. The even term adds the octave-up
        // "organ" harmonic; the coupling cap removes its DC offset. The
        // shaper input is limited so absurd host values cannot overflow.
        const float pushed = std::clamp(x * driveGain_, -10.0f, 10.0f);
        const float p2 = pushed * pushed;
        const float even = 0.15f * drive_ * p2 / (1.0f + p2);
        const float shaped = analog::fastTanh(pushed) + even;
        float sat = (x + drive_ * (shaped - x)) * makeup_;
        sat = channel.dc.process(sat);

        float unusedBp = 0.0f;
        float unusedHp = 0.0f;
        const float low = channel.low.process(sat, unusedBp, unusedHp);
        float midBp = 0.0f;
        const float midLp = channel.mid.process(sat, midBp, unusedHp);
        (void)midLp;
        float highHp = 0.0f;
        const float highLp = channel.high.process(sat, unusedBp, highHp);
        (void)highLp;

        return sat + (bassGain_ - 1.0f) * low + (midGain_ - 1.0f) * midBandScale_ * midBp +
               (trebleGain_ - 1.0f) * highHp;
    }

    static constexpr float kLowFreqHz = 250.0f;
    static constexpr float kMidFreqHz = 1000.0f;
    static constexpr float kHighFreqHz = 3500.0f;
    static constexpr float kToneResonance = 0.3f;
    static constexpr float kDcCutoffHz = 8.0f;
    static constexpr float kDriveRange = 9.0f;

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;
    std::array<synth_foundation::SmoothedValue, kNumParams> smoothed_{};
    std::array<std::atomic<float>, kNumParams> targets_{};
    std::array<Channel, 2> channels_{};
    float midBandScale_ = 1.475f;
    std::uint32_t controlCounter_ = 0;
    // Cached control values, refreshed on the global 16-sample grid.
    float bassGain_ = 1.0f;
    float midGain_ = 1.0f;
    float trebleGain_ = 1.0f;
    float drive_ = 0.0f;
    float driveGain_ = 1.0f;
    float makeup_ = 1.0f;
    float mix_ = 1.0f;
    float outputGain_ = 1.0f;
    double sampleRate_ = kDefaultSampleRate;
};

} // namespace opk::plugins
