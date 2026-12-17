#pragma once

// Peak limiter, the framework-free replacement for juce::dsp::Limiter in the
// port. Stereo-linked gain, fast attack, exponential release; no lookahead.
// Threshold is in dBFS and the output is hard-clamped to the threshold so
// extreme grain settings cannot clip the host.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace romp {

class Limiter {
  public:
    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 44100.0;
        updateCoeffs();
        reset();
    }

    void setThreshold(float dB) noexcept { thresholdDb_ = dB; }
    void setRelease(float ms) noexcept {
        releaseMs_ = std::max(0.1f, ms);
        updateCoeffs();
    }

    void reset() noexcept { gain_ = 1.0f; }

    void process(float* left, float* right, int numSamples) noexcept {
        if (left == nullptr) return;
        const float threshold = std::pow(10.0f, thresholdDb_ / 20.0f);

        for (int i = 0; i < numSamples; ++i) {
            const float l = left[i];
            const float r = right != nullptr ? right[i] : l;
            const float peak = std::max(std::abs(l), std::abs(r));

            // Desired gain: unity below threshold, otherwise exactly enough to
            // bring the peak down to it.
            const float desired = peak > threshold ? threshold / peak : 1.0f;
            const float coeff = desired < gain_ ? attackCoeff_ : releaseCoeff_;
            gain_ += (desired - gain_) * coeff;
            if (gain_ > 1.0f) gain_ = 1.0f;

            left[i] = std::clamp(l * gain_, -threshold, threshold);
            if (right != nullptr) right[i] = std::clamp(r * gain_, -threshold, threshold);
        }
    }

  private:
    void updateCoeffs() noexcept {
        attackCoeff_ = 1.0f - std::exp(-1.0f / (0.001f * static_cast<float>(sampleRate_)));
        releaseCoeff_ =
            1.0f - std::exp(-1.0f / (releaseMs_ * 0.001f * static_cast<float>(sampleRate_)));
    }

    double sampleRate_ = 44100.0;
    float thresholdDb_ = -1.0f;
    float releaseMs_ = 50.0f;
    float attackCoeff_ = 0.0f;
    float releaseCoeff_ = 0.0f;
    float gain_ = 1.0f;
};

} // namespace romp
