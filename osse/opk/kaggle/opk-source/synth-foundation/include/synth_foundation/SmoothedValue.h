#pragma once

#include <cmath>

namespace synth_foundation {

// Real-time-safe one-pole smoother for continuous parameters.
// Call setSampleRate() in prepare/reset; call setTarget()/setImmediate() on
// control thread or before audio block; call next() per sample/block as needed.
class SmoothedValue {
public:
    void setSampleRate(double sampleRate) noexcept {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 44100.0;
        updateCoeff();
    }

    void setSmoothTimeMs(float ms) noexcept {
        smoothMs_ = ms < 0.0f ? 0.0f : ms;
        updateCoeff();
    }

    void setImmediate(float value) noexcept {
        current_ = value;
        target_ = value;
    }

    void setTarget(float value) noexcept { target_ = value; }

    float getTarget() const noexcept { return target_; }
    float getCurrent() const noexcept { return current_; }

    float next() noexcept {
        if (coeff_ <= 0.0f || std::abs(target_ - current_) < 1e-6f) {
            current_ = target_;
            return current_;
        }
        current_ += (target_ - current_) * coeff_;
        return current_;
    }

    void skip(int numSamples) noexcept {
        if (numSamples <= 0) return;
        if (coeff_ <= 0.0f) { current_ = target_; return; }
        // Advance by numSamples in closed form.
        const float remain = target_ - current_;
        const float decay = std::pow(1.0f - coeff_, static_cast<float>(numSamples));
        current_ = target_ - remain * decay;
    }

private:
    void updateCoeff() noexcept {
        if (smoothMs_ <= 0.0f) { coeff_ = 0.0f; return; }
        const double samples = sampleRate_ * (static_cast<double>(smoothMs_) / 1000.0);
        coeff_ = samples > 0.0 ? static_cast<float>(1.0 - std::exp(-1.0 / samples)) : 0.0f;
        if (coeff_ < 0.0f) coeff_ = 0.0f;
        if (coeff_ > 1.0f) coeff_ = 1.0f;
    }

    double sampleRate_ = 44100.0;
    float smoothMs_ = 20.0f;
    float coeff_ = 0.0f;
    float current_ = 0.0f;
    float target_ = 0.0f;
};
} // namespace synth_foundation
