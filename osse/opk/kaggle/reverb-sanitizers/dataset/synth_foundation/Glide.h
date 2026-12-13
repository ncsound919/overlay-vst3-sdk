#pragma once

#include <algorithm>
#include <cmath>

namespace synth_foundation {

// Portamento/glide for monophonic or per-voice pitch targets.
// Works in linear units (Hz, MIDI note, or any unit) - caller decides.
class Glide {
public:
    void setSampleRate(double sampleRate) noexcept {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 44100.0;
        updateCoeff();
    }

    // 0 = no glide, otherwise exponential glide time in seconds.
    void setGlideTime(float seconds) noexcept {
        glideSeconds_ = std::max(0.0f, seconds);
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

    bool isActive() const noexcept { return std::abs(target_ - current_) >= 1e-6f; }

private:
    void updateCoeff() noexcept {
        if (glideSeconds_ <= 0.0f) { coeff_ = 0.0f; return; }
        const double samples = sampleRate_ * static_cast<double>(glideSeconds_);
        coeff_ = samples > 0.0 ? static_cast<float>(1.0 - std::exp(-1.0 / samples)) : 0.0f;
        coeff_ = std::clamp(coeff_, 0.0f, 1.0f);
    }

    double sampleRate_ = 44100.0;
    float glideSeconds_ = 0.0f;
    float coeff_ = 0.0f;
    float current_ = 0.0f;
    float target_ = 0.0f;
};

} // namespace synth_foundation
