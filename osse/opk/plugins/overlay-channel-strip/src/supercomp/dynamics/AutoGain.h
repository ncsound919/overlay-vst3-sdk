#pragma once

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

// Baseline auto-gain parity helper.
// Computes smoothed makeup gain from measured gain reduction so bypassed and
// compressed signals have comparable loudness when autoGain is enabled.
class AutoGain {
public:
    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 44100.0;
        reset();
    }
    void reset() noexcept { currentDb_ = 0.0f; }

    // grDb is positive gain reduction. Returns makeup gain in dB (>=0).
    [[nodiscard]] float process(float grDb, bool enabled, float releaseMs = 250.0f) noexcept {
        const float target = enabled ? std::max(0.0f, grDb) : 0.0f;
        const float relMs = std::max(1.0f, releaseMs);
        // Deterministic one-pole smoothing; attack fast, release slower.
        const float tauMs = target > currentDb_ ? 30.0f : relMs;
        const float coeff = static_cast<float>(std::exp(-1.0 / (sampleRate_ * (tauMs * 0.001))));
        currentDb_ = target + coeff * (currentDb_ - target);
        if (std::abs(currentDb_) < 1.0e-6f) currentDb_ = 0.0f;
        return currentDb_;
    }

    [[nodiscard]] float currentDb() const noexcept { return currentDb_; }

private:
    double sampleRate_ = 44100.0;
    float currentDb_ = 0.0f;
};

} // namespace supercomp::dsp