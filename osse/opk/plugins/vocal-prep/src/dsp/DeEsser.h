#pragma once
// Split-band de-esser: a band-pass at the sibilance frequency is attenuated
// when its own envelope passes a threshold derived from Amount, so the rest of
// the voice is untouched.

#include "Svf.h"

#include <algorithm>
#include <cmath>

namespace vocalprep {

class DeEsser {
  public:
    void prepare(double sampleRate) {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        attackCoeff_ = 1.0f - std::exp(-1.0f / (0.001f * static_cast<float>(sampleRate_)));
        releaseCoeff_ = 1.0f - std::exp(-1.0f / (0.060f * static_cast<float>(sampleRate_)));
        reset();
        set(7000.0f, 0.0f, 1.2f);
    }

    void reset() {
        bandState_.reset();
        detectorState_.reset();
        envelope_ = 0.0f;
        gain_ = 1.0f;
    }

    void set(float freqHz, float amountPct, float qValue) {
        freq_ = std::clamp(freqHz, 1000.0f, static_cast<float>(sampleRate_ * 0.45));
        amount_ = std::clamp(amountPct / 100.0f, 0.0f, 1.0f);
        q_ = std::clamp(qValue, 0.2f, 12.0f);
        const double tanW = dyneq::prewarp(freq_, sampleRate_);
        bandCoeffs_ = dyneq::designEq(dyneq::FilterType::BandPass, tanW, q_, 0.0);
        detectorCoeffs_ = dyneq::designEq(dyneq::FilterType::BandPass, tanW, q_, 0.0);
    }

    void process(float* x, int n) {
        if (amount_ <= 0.0001f) return;

        // More amount lowers the threshold and raises the reduction ceiling.
        const float thresholdDb = -20.0f - amount_ * 26.0f;
        const float maxReductionDb = amount_ * 18.0f;

        for (int i = 0; i < n; ++i) {
            const float dry = x[i];
            const float band = static_cast<float>(bandState_.process(dry, bandCoeffs_));
            const float detected =
                std::fabs(static_cast<float>(detectorState_.process(dry, detectorCoeffs_)));

            envelope_ +=
                (detected - envelope_) * (detected > envelope_ ? attackCoeff_ : releaseCoeff_);
            const float levelDb = 20.0f * std::log10(std::max(envelope_, 1.0e-6f));

            float reductionDb = 0.0f;
            if (levelDb > thresholdDb) reductionDb = (levelDb - thresholdDb) * 0.75f;
            reductionDb = std::min({ reductionDb, maxReductionDb, 24.0f });

            const float target = std::pow(10.0f, -reductionDb / 20.0f);
            gain_ += (target - gain_) * (target < gain_ ? attackCoeff_ : releaseCoeff_);

            x[i] = dry - band * (1.0f - gain_);
        }
    }

  private:
    dyneq::Svf bandState_;
    dyneq::Svf detectorState_;
    dyneq::SvfCoeffs bandCoeffs_{};
    dyneq::SvfCoeffs detectorCoeffs_{};
    float attackCoeff_ = 0.0f;
    float releaseCoeff_ = 0.0f;
    float envelope_ = 0.0f;
    float gain_ = 1.0f;
    float freq_ = 7000.0f;
    float amount_ = 0.0f;
    float q_ = 1.2f;
    double sampleRate_ = 48000.0;
};

} // namespace vocalprep
