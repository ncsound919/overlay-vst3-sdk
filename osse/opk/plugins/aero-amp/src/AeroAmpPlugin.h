#pragma once

// Aero Amp on OPK: TS-808 style boost -> asymmetric triode stage -> amp model
// tone stack -> master saturation -> cab low-pass -> mix -> DC blocker.
//
// Ported from the JUCE plugin at E:\VST PLUGINS\Aero-Amp. No JUCE code is
// used: the DSP headers under aero/ are byte-identical copies of the
// original's JUCE-free DSP (pinned in PROVENANCE.md) and the surrounding
// JUCE shell (APVTS, SmoothedValue, AudioProcessor) is re-expressed on
// opk::Plugin / opk::ParamRegistry / synth_foundation::SmoothedValue.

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
#include <synth_foundation/SmoothedValue.h>

#include "aero/AmpModel.h"
#include "aero/ConvolutionCab.h"
#include "aero/Meter.h"
#include "aero/ToneStack.h"
#include "aero/TubeStage.h"
#include "opk_params.generated.h"

namespace opk::plugins {

class AeroAmpPlugin final : public Plugin {
  public:
    // Order is the original APVTS creation order and is permanent.
    enum Param : int {
        kGain = 0,
        kBass,
        kMid,
        kTreble,
        kPresence,
        kMaster,
        kSag,
        kModel,
        kCab,
        kTsEnable,
        kTsDrive,
        kTsTone,
        kTsLevel,
        kMix,
        kBypass,
        kNumParams,
    };

    AeroAmpPlugin() noexcept {
        static_assert(opk::generated::kAeroAmpParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerAeroAmpParams(params_);
        opk::generated::registerAeroAmpMeters(meters_);
        meterInL_ = meters_.find("in.l");
        meterInR_ = meters_.find("in.r");
        meterOutL_ = meters_.find("out.l");
        meterOutR_ = meters_.find("out.r");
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
        ampEngine_.prepare(sampleRate_);
        cabEngine_.prepare(sampleRate_);

        // Same initial TS tone filter as the original prepareToPlay().
        const float sr = static_cast<float>(sampleRate_);
        tsToneL_.setCoefficients(aero::dsp::Biquad::Type::peaking, 720.0f, 1.5f, 6.0f, sr);
        tsToneR_.setCoefficients(aero::dsp::Biquad::Type::peaking, 720.0f, 1.5f, 6.0f, sr);

        for (auto* smoother : {&driveGainSm_, &masterLinSm_, &mixSm_, &sagSm_, &tsDriveSm_}) {
            smoother->setSampleRate(sampleRate_);
            smoother->setSmoothTimeMs(20.0f);
        }

        // Log-frequency grid for the UI response curve.
        std::array<float, kResponsePoints> grid{};
        for (int i = 0; i < kResponsePoints; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(kResponsePoints - 1);
            responseFreqs_[static_cast<std::size_t>(i)] = 20.0 * std::pow(1000.0, t);
            grid[static_cast<std::size_t>(i)] =
                static_cast<float>(responseFreqs_[static_cast<std::size_t>(i)]);
        }
        response_.setFrequencyGrid(grid.data(), kResponsePoints);

        reset();
    }

    void reset() override {
        ampEngine_.reset();
        cabEngine_.reset();
        tubeL_.reset();
        tubeR_.reset();
        meter_.reset();
        dcX1L_ = dcY1L_ = dcX1R_ = dcY1R_ = 0.0f;

        // Prime the smoothers so the first block has no jump.
        driveGainSm_.setImmediate(1.0f + p(kGain) * 0.08f);
        masterLinSm_.setImmediate(std::pow(10.0f, p(kMaster) / 20.0f));
        mixSm_.setImmediate(p(kMix) * 0.01f);
        sagSm_.setImmediate(1.0f - p(kSag) * 0.01f * 0.35f);
        tsDriveSm_.setImmediate(1.0f + p(kTsDrive) * 0.15f);

        lastModel_ = -1;
        lastCab_ = -1;
        lastBass_ = lastMid_ = lastTreb_ = -1.0f;
        lastTsTone_ = -1.0f;
        lastTsActive_ = false;
        lastResponseHash_ = 0;
        responseCooldown_ = 0;

        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    // The whole chain is sample-aligned (the cab is an IIR low-pass, not an IR
    // convolver), so there is no latency to report.
    int latencySamples() const override { return 0; }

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

        // Bypass is bit-transparent: the buffer is left untouched.
        if (p(kBypass) > 0.5f) {
            meter_.reset();
            for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
            return;
        }

        const int numSamples = audio.numFrames;
        if (numSamples == 0) return;

        float* channelL = audio.channels[0];
        float* channelR = audio.numChannels > 1 ? audio.channels[1] : channelL;

        const float bassVal = p(kBass);
        const float midVal = p(kMid);
        const float trebVal = p(kTreble);
        const int modelIdx = static_cast<int>(p(kModel));
        const int cabIdx = static_cast<int>(p(kCab));
        const bool tsActive = p(kTsEnable) > 0.5f;
        const float tsToneVal = p(kTsTone);

        // Recompute coefficients only when the parameter actually changed.
        if (modelIdx != lastModel_ || bassVal != lastBass_ || midVal != lastMid_ ||
            trebVal != lastTreb_) {
            ampEngine_.updateToneStack(static_cast<aero::dsp::AmpModelEngine::Model>(modelIdx),
                                       bassVal, midVal, trebVal);
            lastModel_ = modelIdx;
            lastBass_ = bassVal;
            lastMid_ = midVal;
            lastTreb_ = trebVal;
        }
        if (cabIdx != lastCab_) {
            cabEngine_.setCab(static_cast<aero::dsp::ConvolutionCab::CabType>(cabIdx));
            lastCab_ = cabIdx;
        }
        // ts_tone drives the TS-808 post-clip peaking filter: 0-100 -> 300-4000 Hz.
        if (tsActive != lastTsActive_ || tsToneVal != lastTsTone_) {
            const float freq = 300.0f + (tsToneVal / 100.0f) * 3700.0f;
            const float sr = static_cast<float>(sampleRate_);
            tsToneL_.setCoefficients(aero::dsp::Biquad::Type::peaking, freq, 1.5f, 6.0f, sr);
            tsToneR_.setCoefficients(aero::dsp::Biquad::Type::peaking, freq, 1.5f, 6.0f, sr);
            lastTsTone_ = tsToneVal;
            lastTsActive_ = tsActive;
        }

        driveGainSm_.setTarget(1.0f + p(kGain) * 0.08f);
        masterLinSm_.setTarget(std::pow(10.0f, p(kMaster) / 20.0f));
        mixSm_.setTarget(p(kMix) * 0.01f);
        sagSm_.setTarget(1.0f - p(kSag) * 0.01f * 0.35f);
        tsDriveSm_.setTarget(1.0f + p(kTsDrive) * 0.15f);

        for (int i = 0; i < numSamples; ++i) {
            float dryL = channelL[i];
            float dryR = channelR[i];
            if (!std::isfinite(dryL)) dryL = 0.0f;
            if (!std::isfinite(dryR)) dryR = 0.0f;
            float sL = dryL;
            float sR = dryR;

            const float tsDriveVal = tsDriveSm_.next();
            if (tsActive) {
                sL = tsToneL_.processSample(aero::dsp::TubeStage::tanhSat(sL * tsDriveVal));
                sR = tsToneR_.processSample(aero::dsp::TubeStage::tanhSat(sR * tsDriveVal));
            }

            const float driveGain = driveGainSm_.next();
            const float sagFactor = sagSm_.next();
            sL = tubeL_.process(sL, driveGain, sagFactor);
            sR = tubeR_.process(sR, driveGain, sagFactor);

            ampEngine_.processStereo(sL, sR);

            const float masterLin = masterLinSm_.next();
            sL = aero::dsp::TubeStage::tanhSat(sL * masterLin);
            sR = aero::dsp::TubeStage::tanhSat(sR * masterLin);

            cabEngine_.processStereo(sL, sR);

            const float mixVal = mixSm_.next();
            float outL = dryL * (1.0f - mixVal) + sL * mixVal;
            float outR = dryR * (1.0f - mixVal) + sR * mixVal;
            if (!std::isfinite(outL)) outL = 0.0f;
            if (!std::isfinite(outR)) outR = 0.0f;

            // One-pole DC blocker: asymmetric saturation leaves an offset.
            const float dcl = outL - dcX1L_ + dcR_ * dcY1L_;
            const float dcr = outR - dcX1R_ + dcR_ * dcY1R_;
            dcX1L_ = outL;
            dcY1L_ = dcl;
            dcX1R_ = outR;
            dcY1R_ = dcr;

            channelL[i] = std::clamp(dcl, -1.0f, 1.0f);
            if (audio.numChannels > 1) channelR[i] = std::clamp(dcr, -1.0f, 1.0f);

            meter_.processSample(dryL, dryR, channelL[i], channelR[i]);
            scope_.write(channelL[i], channelR[i]);
        }

        meter_.updateReadouts();
        publishMeters();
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
        lastResponseHash_ = 0;
        return true;
    }

  private:
    static constexpr int kResponsePoints = 48;
    static constexpr int kResponseIrLength = 1024;

    float p(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    static float toDb(float linear) noexcept {
        return 20.0f * std::log10(std::max(linear, 1.0e-6f));
    }

    void publishMeters() noexcept {
        meters_.setValue(meterInL_, toDb(meter_.getInputPeakL()));
        meters_.setValue(meterInR_, toDb(meter_.getInputPeakR()));
        meters_.setValue(meterOutL_, toDb(meter_.getOutputPeakL()));
        meters_.setValue(meterOutR_, toDb(meter_.getOutputPeakR()));
    }

    // -- response curve ------------------------------------------------------
    // The linear part of the chain (tone stack + cab) is measured by pushing an
    // impulse through scratch copies of the live DSP objects, so the drawn
    // curve always matches the actual filters instead of a re-derived formula.

    std::uint64_t responseHash() const noexcept {
        std::uint64_t hash = 1469598103934665603ull;
        for (const int index : {kModel, kBass, kMid, kTreble, kCab}) {
            std::uint32_t bits = 0;
            const float value = p(index);
            std::memcpy(&bits, &value, sizeof(bits));
            hash ^= bits;
            hash *= 1099511628211ull;
        }
        return hash;
    }

    static double magnitudeDb(const float* ir, double freqHz, double sampleRate) noexcept {
        const double w = -2.0 * 3.14159265358979323846 * freqHz / sampleRate;
        const double c = std::cos(w);
        const double s = std::sin(w);
        double zr = 1.0;
        double zi = 0.0;
        double re = 0.0;
        double im = 0.0;
        for (int i = 0; i < kResponseIrLength; ++i) {
            re += static_cast<double>(ir[i]) * zr;
            im += static_cast<double>(ir[i]) * zi;
            const double nr = zr * c - zi * s;
            zi = zr * s + zi * c;
            zr = nr;
        }
        return 20.0 * std::log10(std::max(std::sqrt(re * re + im * im), 1.0e-9));
    }

    void updateResponse() noexcept {
        if (responseCooldown_ > 0) {
            --responseCooldown_;
            return;
        }
        const std::uint64_t hash = responseHash();
        if (hash == lastResponseHash_) return;
        lastResponseHash_ = hash;
        responseCooldown_ = 8;

        std::array<float, kResponseIrLength> irTone{};
        std::array<float, kResponseIrLength> irCab{};
        {
            aero::dsp::AmpModelEngine probe = ampEngine_;
            probe.reset();
            for (int n = 0; n < kResponseIrLength; ++n) {
                float l = n == 0 ? 1.0f : 0.0f;
                float r = 0.0f;
                probe.processStereo(l, r);
                irTone[static_cast<std::size_t>(n)] = l;
            }
        }
        {
            aero::dsp::ConvolutionCab probe = cabEngine_;
            probe.reset();
            for (int n = 0; n < kResponseIrLength; ++n) {
                float l = n == 0 ? 1.0f : 0.0f;
                float r = 0.0f;
                probe.processStereo(l, r);
                irCab[static_cast<std::size_t>(n)] = l;
            }
        }

        for (int i = 0; i < response_.pointCount(); ++i) {
            const double freq = responseFreqs_[static_cast<std::size_t>(i)];
            const double db = magnitudeDb(irTone.data(), freq, sampleRate_) +
                              magnitudeDb(irCab.data(), freq, sampleRate_);
            response_.setGainDb(i, static_cast<float>(db));
        }
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterInL_ = kInvalidMeter;
    MeterIndex meterInR_ = kInvalidMeter;
    MeterIndex meterOutL_ = kInvalidMeter;
    MeterIndex meterOutR_ = kInvalidMeter;
    Scope scope_;
    ResponseCurve response_;
    std::array<std::atomic<float>, kNumParams> targets_{};

    double sampleRate_ = kDefaultSampleRate;

    aero::dsp::AmpModelEngine ampEngine_;
    aero::dsp::TubeStage tubeL_, tubeR_;
    aero::dsp::Biquad tsToneL_, tsToneR_;
    aero::dsp::ConvolutionCab cabEngine_;
    aero::dsp::Meter meter_;

    // Cached state so coefficients are only recomputed when params change.
    int lastModel_ = -1;
    int lastCab_ = -1;
    float lastBass_ = -1.0f;
    float lastMid_ = -1.0f;
    float lastTreb_ = -1.0f;
    float lastTsTone_ = -1.0f;
    bool lastTsActive_ = false;

    // DC blocker (asymmetric tube saturation leaves an offset).
    float dcX1L_ = 0.0f;
    float dcY1L_ = 0.0f;
    float dcX1R_ = 0.0f;
    float dcY1R_ = 0.0f;
    float dcR_ = 0.995f;

    // Smoothed gain / mix / sag: no block-rate steps (zipper noise).
    synth_foundation::SmoothedValue driveGainSm_;
    synth_foundation::SmoothedValue masterLinSm_;
    synth_foundation::SmoothedValue mixSm_;
    synth_foundation::SmoothedValue sagSm_;
    synth_foundation::SmoothedValue tsDriveSm_;

    std::array<double, kResponsePoints> responseFreqs_{};
    std::uint64_t lastResponseHash_ = 0;
    int responseCooldown_ = 0;
};

} // namespace opk::plugins
