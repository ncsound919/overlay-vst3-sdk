#include "selfsynth/engine/fx/dynamics.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine::fx {
namespace {

constexpr double silence = 1.0e-9;
constexpr double ln10_over_20 = 0.11512925464970229;

/// One-pole coefficient for a time constant in milliseconds. Named with a
/// `_for_ms` suffix so a member function of the same concept can never shadow it
/// inside Compressor::retune().
auto coefficient_for_ms(double milliseconds, double sample_rate) noexcept -> double {
    if (!(milliseconds > 0.0)) {
        return 1.0;
    }
    const double samples = milliseconds * 0.001 * sample_rate;
    return 1.0 - std::exp(-1.0 / std::max(samples, 1.0));
}

auto db_to_linear(double decibels) noexcept -> double {
    return std::exp(decibels * ln10_over_20);
}

/// How each type rescales the user's controls. Curve model, not circuit model;
/// the tests measure the ordering it produces (FET attacks fastest, opto
/// releases slowest) rather than a claimed device.
struct TypeShape {
    double knee_scale{1.0};
    double attack_scale{1.0};
    double release_scale{1.0};
    double ratio_scale{1.0};
};

auto shape_for(CompressorType type) noexcept -> TypeShape {
    switch (type) {
    case CompressorType::fet:
        return {0.15, 0.25, 0.65, 1.25};
    case CompressorType::opto:
        return {1.8, 1.6, 3.0, 0.55};
    case CompressorType::vari_mu:
        return {2.4, 1.2, 1.8, 0.75};
    case CompressorType::clean:
        break;
    }
    return {1.0, 1.0, 1.0, 1.0};
}

} // namespace

// ─── Compressor ─────────────────────────────────────────────────────────────

void Compressor::prepare(double sample_rate) noexcept {
    if (!std::isfinite(sample_rate) || sample_rate < 8000.0) {
        return;
    }
    sample_rate_ = sample_rate;
    retune();
}

void Compressor::retune() noexcept {
    const TypeShape shape = shape_for(params_.type);
    knee_db_ = std::clamp(params_.knee_db * shape.knee_scale, 0.0, 36.0);
    ratio_ = std::clamp(1.0 + (params_.ratio - 1.0) * shape.ratio_scale, 1.0, 30.0);
    attack_coefficient_ = coefficient_for_ms(params_.attack_ms * shape.attack_scale, sample_rate_);
    release_coefficient_ =
        coefficient_for_ms(params_.release_ms * shape.release_scale, sample_rate_);
    makeup_gain_ = db_to_linear(std::clamp(params_.makeup_db, 0.0, 24.0));
}

void Compressor::set_params(const CompressorParams &params) noexcept {
    if (params == params_) {
        return;
    }
    params_ = params;
    retune();
}

void Compressor::reset() noexcept {
    envelope_ = 0.0;
    gain_db_ = 0.0;
}

void Compressor::process(double &left, double &right) noexcept {
    const double peak = std::max(std::abs(left), std::abs(right));

    const double detector = peak > envelope_ ? attack_coefficient_ : release_coefficient_;
    envelope_ += (peak - envelope_) * detector;

    const double level_db = 20.0 * std::log10(envelope_ + silence);
    const double over = level_db - params_.threshold_db;
    const double slope = 1.0 - 1.0 / ratio_;
    const double half_knee = knee_db_ * 0.5;

    double reduction_db = 0.0;
    if (knee_db_ > 0.0 && over > -half_knee && over < half_knee) {
        const double knee_input = over + half_knee;
        reduction_db = slope * knee_input * knee_input / (2.0 * knee_db_);
    } else if (over >= half_knee) {
        reduction_db = over * slope;
    }

    const double target_db = -reduction_db;
    const double gain_coefficient =
        target_db < gain_db_ ? attack_coefficient_ : release_coefficient_;
    gain_db_ += (target_db - gain_db_) * gain_coefficient;

    const double gain = db_to_linear(gain_db_) * makeup_gain_;
    left *= gain;
    right *= gain;
}

// ─── Limiter ────────────────────────────────────────────────────────────────

void Limiter::prepare(double sample_rate) noexcept {
    if (!std::isfinite(sample_rate) || sample_rate < 8000.0) {
        return;
    }
    sample_rate_ = sample_rate;
    attack_coefficient_ = coefficient_for_ms(1.0, sample_rate);
    release_coefficient_ =
        coefficient_for_ms(std::clamp(params_.release_ms, 10.0, 500.0), sample_rate_);
}

void Limiter::set_params(const LimiterParams &params) noexcept {
    if (params == params_) {
        return;
    }
    params_ = params;
    ceiling_ = db_to_linear(std::clamp(params_.ceiling_db, -12.0, 0.0));
    release_coefficient_ =
        coefficient_for_ms(std::clamp(params_.release_ms, 10.0, 500.0), sample_rate_);
}

void Limiter::reset() noexcept {
    envelope_ = 0.0;
    gain_ = 1.0;
}

void Limiter::process(double &left, double &right) noexcept {
    const double peak = std::max(std::abs(left), std::abs(right));
    const double detector = peak > envelope_ ? attack_coefficient_ : release_coefficient_;
    envelope_ += (peak - envelope_) * detector;

    const double target = envelope_ > ceiling_ ? ceiling_ / envelope_ : 1.0;
    const double gain_coefficient = target < gain_ ? attack_coefficient_ : release_coefficient_;
    gain_ += (target - gain_) * gain_coefficient;
    gain_ = std::clamp(gain_, 0.0, 1.0);

    // The clamp is the guarantee: the smoothed gain handles the body, the clamp
    // catches a transient the 1 ms attack could not.
    left = std::clamp(left * gain_, -ceiling_, ceiling_);
    right = std::clamp(right * gain_, -ceiling_, ceiling_);
}

auto Limiter::gain_reduction_db() const noexcept -> double {
    if (!(gain_ > 0.0)) {
        return 0.0;
    }
    return -20.0 * std::log10(gain_);
}

} // namespace selfsynth::engine::fx
