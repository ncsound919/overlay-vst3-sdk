#include "selfsynth/engine/oscillator.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine {

void Oscillator::prepare(double sample_rate) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    set_frequency(frequency_);
}

void Oscillator::reset(double phase) noexcept {
    phase_ = phase - std::floor(phase);
}

void Oscillator::set_frequency(double hz) noexcept {
    frequency_ = std::clamp(hz, 0.0, sample_rate_ * 0.49);
    increment_ = frequency_ / sample_rate_;
}

void Oscillator::set_pulse_width(double width) noexcept {
    pulse_width_ = std::clamp(width, 0.05, 0.95);
}

auto Oscillator::poly_blep(double t, double dt) noexcept -> double {
    if (dt <= 0.0) {
        return 0.0;
    }
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0;
    }
    if (t > 1.0 - dt) {
        t = (t - 1.0) / dt;
        return t * t + t + t + 1.0;
    }
    return 0.0;
}

auto Oscillator::next(double phase_offset) noexcept -> Sample {
    const auto t = phase_ + phase_offset;
    const auto wrapped = t - std::floor(t);
    const auto dt = increment_;

    double value = 0.0;
    switch (waveform_) {
    case Waveform::sine:
        value = std::sin(2.0 * 3.14159265358979323846 * wrapped);
        break;
    case Waveform::saw:
        value = 2.0 * wrapped - 1.0 - poly_blep(wrapped, dt);
        break;
    case Waveform::square:
        value = wrapped < 0.5 ? 1.0 : -1.0;
        value += poly_blep(wrapped, dt);
        value -= poly_blep(std::fmod(wrapped + 0.5, 1.0), dt);
        break;
    case Waveform::triangle:
        value = 4.0 * std::abs(wrapped - 0.5) - 1.0;
        break;
    case Waveform::pulse: {
        value = wrapped < pulse_width_ ? 1.0 : -1.0;
        value += poly_blep(wrapped, dt);
        const auto shifted = std::fmod(wrapped - pulse_width_ + 1.0, 1.0);
        value -= poly_blep(shifted, dt);
        break;
    }
    }

    phase_ += increment_;
    if (phase_ >= 1.0) {
        phase_ -= std::floor(phase_);
    }
    return static_cast<Sample>(value);
}

} // namespace selfsynth::engine
