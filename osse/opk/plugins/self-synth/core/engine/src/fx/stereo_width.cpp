#include "selfsynth/engine/fx/stereo_width.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine::fx {
namespace {

constexpr double two_pi = 6.28318530717958647692;

} // namespace

void StereoWidth::prepare(double sample_rate) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    set_params(params_);
    reset();
}

void StereoWidth::reset() noexcept {
    guard_input_.fill(0.0);
    guard_output_.fill(0.0);
}

void StereoWidth::set_params(const StereoWidthParams &params) noexcept {
    params_.width = std::clamp(params.width, 0.0, 2.0);
    params_.bass_mono_hz = std::clamp(params.bass_mono_hz, 60.0, 400.0);
    // One-pole high-pass coefficient for the guard's corner: y = a*(y + x -
    // x_prev) puts the -3 dB point at roughly the requested frequency per stage.
    coefficient_ = 1.0 / (1.0 + two_pi * params_.bass_mono_hz / sample_rate_);
}

void StereoWidth::process_stereo(Sample &left, Sample &right) noexcept {
    if (!engaged(params_.width)) {
        return;
    }

    const auto mid = 0.5 * (static_cast<double>(left) + static_cast<double>(right));
    const auto side = 0.5 * (static_cast<double>(left) - static_cast<double>(right));

    // Everything below the guard is taken out of the side channel, which is
    // what keeps the bass centred while the rest of the mix widens.
    auto side_high = side;
    for (int stage = 0; stage < guard_stages; ++stage) {
        auto &previous_input = guard_input_[static_cast<std::size_t>(stage)];
        auto &previous_output = guard_output_[static_cast<std::size_t>(stage)];
        previous_output = coefficient_ * (previous_output + side_high - previous_input);
        previous_input = side_high;
        side_high = previous_output;
    }

    const auto scaled = params_.width * side_high;
    left = sanitise(static_cast<Sample>(mid + scaled));
    right = sanitise(static_cast<Sample>(mid - scaled));
}

} // namespace selfsynth::engine::fx
