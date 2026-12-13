#include "selfsynth/engine/filter.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine {

void StateVariableFilter::prepare(double sample_rate) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    cutoff_.prepare(sample_rate_, 0.005);
    cutoff_.reset(cutoff_hz_);
    update_coefficients(cutoff_hz_);
    reset();
}

void StateVariableFilter::reset() noexcept {
    ic1eq_ = 0.0;
    ic2eq_ = 0.0;
}

void StateVariableFilter::set_cutoff(double hz) noexcept {
    cutoff_hz_ = std::clamp(hz, 20.0, sample_rate_ * 0.45);
    cutoff_.reset(cutoff_hz_);
    update_coefficients(cutoff_hz_);
}

void StateVariableFilter::set_resonance(double resonance) noexcept {
    resonance_ = std::clamp(resonance, 0.0, 0.95);
    k_ = 2.0 - 2.0 * resonance_;
    update_coefficients(cutoff_.current());
}

void StateVariableFilter::set_cutoff_smoothing(double seconds) noexcept {
    cutoff_.prepare(sample_rate_, seconds);
}

void StateVariableFilter::update_coefficients(double cutoff_hz) noexcept {
    const auto clamped = std::clamp(cutoff_hz, 20.0, sample_rate_ * 0.45);
    g_ = std::tan(3.14159265358979323846 * clamped / sample_rate_);
    a1_ = 1.0 / (1.0 + g_ * (g_ + k_));
    a2_ = g_ * a1_;
    a3_ = g_ * a2_;
}

auto StateVariableFilter::process(Sample input) noexcept -> Sample {
    const auto cutoff_hz = cutoff_.next();
    if (std::abs(cutoff_hz - cutoff_hz_) > 0.5) {
        cutoff_hz_ = cutoff_hz;
        update_coefficients(cutoff_hz_);
    }

    const auto v0 = static_cast<double>(input);
    const auto v3 = v0 - ic2eq_;
    const auto v1 = a1_ * ic1eq_ + a2_ * v3;
    const auto v2 = ic2eq_ + a2_ * ic1eq_ + a3_ * v3;
    ic1eq_ = 2.0 * v1 - ic1eq_;
    ic2eq_ = 2.0 * v2 - ic2eq_;

    double output = 0.0;
    switch (mode_) {
    case FilterMode::lowpass:
        output = v2;
        break;
    case FilterMode::highpass:
        output = v0 - k_ * v1 - v2;
        break;
    case FilterMode::bandpass:
        output = v1;
        break;
    }
    return sanitise(static_cast<Sample>(output));
}

} // namespace selfsynth::engine
