#include "selfsynth/engine/fx/delay.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine::fx {
namespace {

constexpr double two_pi = 6.28318530717958647692;

} // namespace

void Delay::prepare(double sample_rate) {
    if (!std::isfinite(sample_rate) || sample_rate < 8000.0) {
        return;
    }
    sample_rate_ = sample_rate;
    const auto length = static_cast<std::size_t>(max_time_ms * 0.001 * sample_rate_) + 4;
    left_.assign(length, 0.0);
    right_.assign(length, 0.0);
    write_index_ = 0;
    damping_left_ = 0.0;
    damping_right_ = 0.0;
    damping_coefficient_ = 1.0 - std::exp(-two_pi * params_.tone_hz / sample_rate_);
}

void Delay::reset() noexcept {
    std::fill(left_.begin(), left_.end(), 0.0);
    std::fill(right_.begin(), right_.end(), 0.0);
    write_index_ = 0;
    damping_left_ = 0.0;
    damping_right_ = 0.0;
}

void Delay::set_params(const DelayParams &params) noexcept {
    if (params == params_) {
        return;
    }
    params_ = params;
    damping_coefficient_ =
        1.0 - std::exp(-two_pi * std::clamp(params_.tone_hz, 500.0, 16000.0) / sample_rate_);
}

void Delay::process_send(double in_left, double in_right, double &wet_left,
                         double &wet_right) noexcept {
    wet_left = 0.0;
    wet_right = 0.0;
    if (!params_.enabled || left_.size() < 4) {
        return;
    }

    const auto requested = static_cast<std::size_t>(params_.time_ms * 0.001 * sample_rate_);
    const std::size_t delay_samples = std::clamp<std::size_t>(requested, 1, left_.size() - 2);
    const std::size_t read_index = (write_index_ + left_.size() - delay_samples) % left_.size();

    const double read_left = left_[read_index];
    const double read_right = right_[read_index];

    damping_left_ += (read_left - damping_left_) * damping_coefficient_;
    damping_right_ += (read_right - damping_right_) * damping_coefficient_;

    const double feedback = std::clamp(params_.feedback, 0.0, 0.9);
    const double feedback_left = damping_left_ * feedback;
    const double feedback_right = damping_right_ * feedback;

    if (params_.ping_pong >= 0.5) {
        left_[write_index_] = in_left + feedback_right;
        right_[write_index_] = in_right + feedback_left;
    } else {
        left_[write_index_] = in_left + feedback_left;
        right_[write_index_] = in_right + feedback_right;
    }
    write_index_ = (write_index_ + 1) % left_.size();

    const double level = std::clamp(params_.mix, 0.0, 1.0);
    wet_left = read_left * level;
    wet_right = read_right * level;
}

} // namespace selfsynth::engine::fx
