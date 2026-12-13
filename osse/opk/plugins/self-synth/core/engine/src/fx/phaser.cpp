#include "selfsynth/engine/fx/phaser.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine::fx {
namespace {

constexpr double pi = 3.14159265358979323846;
constexpr double two_pi = 6.28318530717958647692;
/// The sweep spans a decade: 200 Hz up to 2 kHz. Lower than the SVF's range on
/// purpose, because a phaser is a phase effect, not a filter.
constexpr double sweep_low_hz = 200.0;
constexpr double sweep_decades = 1.0;

} // namespace

void Phaser::prepare(double sample_rate) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    reset();
}

void Phaser::reset() noexcept {
    for (auto &stage : left_) {
        stage = Stage{};
    }
    for (auto &stage : right_) {
        stage = Stage{};
    }
    coefficient_left_ = 0.0;
    coefficient_right_ = 0.0;
    target_left_ = 0.0;
    target_right_ = 0.0;
    feedback_left_ = 0.0;
    feedback_right_ = 0.0;
    counter_ = 0;
    phase_ = 0.0;
}

void Phaser::set_params(const PhaserParams &params) noexcept {
    params_.mix = std::clamp(params.mix, 0.0, 1.0);
    params_.rate_hz = std::clamp(params.rate_hz, 0.01, 8.0);
    params_.depth = std::clamp(params.depth, 0.0, 1.0);
    params_.feedback = std::clamp(params.feedback, 0.0, 0.9);
}

auto Phaser::allpass_coefficient(double hz, double sample_rate) noexcept -> double {
    const auto clamped = std::clamp(hz, 20.0, sample_rate * 0.45);
    const auto tangent = std::tan(pi * clamped / sample_rate);
    // y[n] = a*x[n] + x[n-1] - a*y[n-1] is all-pass for |a| < 1 and flips the
    // phase by 180 degrees at `hz`, which is where the dry sum notches.
    return (tangent - 1.0) / (tangent + 1.0);
}

void Phaser::update_targets(double phase) noexcept {
    const auto lfo_left = 0.5 + 0.5 * std::sin(phase * two_pi);
    const auto lfo_right = 0.5 + 0.5 * std::sin((phase + 0.25) * two_pi);
    const auto sweep_left = sweep_low_hz * std::pow(10.0, sweep_decades * params_.depth * lfo_left);
    const auto sweep_right =
        sweep_low_hz * std::pow(10.0, sweep_decades * params_.depth * lfo_right);
    target_left_ = allpass_coefficient(sweep_left, sample_rate_);
    target_right_ = allpass_coefficient(sweep_right, sample_rate_);
}

void Phaser::process_stereo(Sample in_left, Sample in_right, Sample &out_left,
                            Sample &out_right) noexcept {
    if (params_.mix <= 0.0) {
        out_left = in_left;
        out_right = in_right;
        return;
    }

    if (counter_ <= 0) {
        update_targets(phase_);
        counter_ = control_interval;
    }
    --counter_;

    // One-pole glide onto the new coefficient: the notch travels rather than
    // stepping 32 samples at a time.
    const auto glide = 1.0 / static_cast<double>(control_interval);
    coefficient_left_ += (target_left_ - coefficient_left_) * glide;
    coefficient_right_ += (target_right_ - coefficient_right_) * glide;

    auto left = static_cast<double>(in_left) + params_.feedback * feedback_left_;
    auto right = static_cast<double>(in_right) + params_.feedback * feedback_right_;
    for (int stage = 0; stage < stages; ++stage) {
        auto &left_state = left_[static_cast<std::size_t>(stage)];
        const auto out_l =
            coefficient_left_ * left + left_state.x1 - coefficient_left_ * left_state.y1;
        left_state.x1 = left;
        left_state.y1 = out_l;
        left = out_l;

        auto &right_state = right_[static_cast<std::size_t>(stage)];
        const auto out_r =
            coefficient_right_ * right + right_state.x1 - coefficient_right_ * right_state.y1;
        right_state.x1 = right;
        right_state.y1 = out_r;
        right = out_r;
    }
    feedback_left_ = sanitise(static_cast<Sample>(left));
    feedback_right_ = sanitise(static_cast<Sample>(right));

    const auto mix = static_cast<Sample>(params_.mix);
    const auto dry = static_cast<Sample>(1.0 - params_.mix);
    out_left = sanitise(static_cast<Sample>(static_cast<double>(in_left) * dry +
                                            static_cast<double>(feedback_left_) * mix));
    out_right = sanitise(static_cast<Sample>(static_cast<double>(in_right) * dry +
                                             static_cast<double>(feedback_right_) * mix));

    phase_ += params_.rate_hz / sample_rate_;
    if (phase_ >= 1.0) {
        phase_ -= std::floor(phase_);
    }
}

} // namespace selfsynth::engine::fx
