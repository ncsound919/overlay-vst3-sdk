#pragma once

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

// Simple one-pole smoother for control parameters. RT-safe.
class SmoothedParam {
public:
    void prepare(double sampleRate, float smoothMs = 20.0f) noexcept {
        sampleRate_ = std::max(1.0, sampleRate);
        setSmoothTimeMs(smoothMs);
        current_ = target_;
    }

    void reset(float value) noexcept { current_ = target_ = value; }

    void setSmoothTimeMs(float ms) noexcept {
        const float m = std::max(0.1f, ms);
        coeff_ = static_cast<float>(std::exp(-1.0 / (0.001 * m * sampleRate_)));
    }

    void setTarget(float value) noexcept { target_ = value; }
    [[nodiscard]] float target() const noexcept { return target_; }
    [[nodiscard]] float current() const noexcept { return current_; }

    [[nodiscard]] float next() noexcept {
        current_ = target_ + coeff_ * (current_ - target_);
        return current_;
    }

    [[nodiscard]] bool isSmoothing() const noexcept {
        return std::abs(current_ - target_) > 1.0e-6f;
    }

private:
    double sampleRate_ = 44100.0;
    float coeff_ = 0.0f;
    float current_ = 0.0f;
    float target_ = 0.0f;
};

} // namespace supercomp::dsp
