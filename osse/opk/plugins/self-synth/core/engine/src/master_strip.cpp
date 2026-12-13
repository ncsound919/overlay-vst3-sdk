#include "selfsynth/engine/master_strip.hpp"

namespace selfsynth::engine::fx {

void MasterStrip::prepare(double sample_rate) noexcept {
    sample_rate_ = sample_rate;
    compressor_.prepare(sample_rate);
    limiter_.prepare(sample_rate);
    retune();
    reset();
}

void MasterStrip::reset() noexcept {
    low_.reset();
    mid_.reset();
    high_.reset();
    compressor_.reset();
    limiter_.reset();
}

void MasterStrip::retune() noexcept {
    low_.set_low_shelf(sample_rate_, strip_low_hz, params_.low_db);
    mid_.set_peaking(sample_rate_, strip_mid_hz, strip_mid_q, params_.mid_db);
    high_.set_high_shelf(sample_rate_, strip_high_hz, params_.high_db);
}

void MasterStrip::set_params(const MasterStripParams &params) noexcept {
    if (params == params_) {
        return;
    }

    const bool eq_changed = params.low_db != params_.low_db || params.mid_db != params_.mid_db ||
                            params.high_db != params_.high_db;
    params_ = params;

    if (eq_changed) {
        retune();
    }
    compressor_.set_params(params_.comp);
    limiter_.set_params(params_.limiter);
}

void MasterStrip::process(double &left, double &right) noexcept {
    if (params_.eq_enabled) {
        left = high_.process(mid_.process(low_.process(left)));
        right = high_.process(mid_.process(low_.process(right)));
    }
    if (params_.comp_enabled) {
        compressor_.process(left, right);
    }
    if (params_.limiter_enabled) {
        limiter_.process(left, right);
    }
}

auto MasterStrip::gain_reduction_db() const noexcept -> double {
    return params_.comp_enabled ? compressor_.gain_reduction_db() : 0.0;
}

auto MasterStrip::limiter_gain_reduction_db() const noexcept -> double {
    return params_.limiter_enabled ? limiter_.gain_reduction_db() : 0.0;
}

} // namespace selfsynth::engine::fx
