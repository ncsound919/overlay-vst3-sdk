#include "selfsynth/engine/fx/flanger.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine::fx {
namespace {

constexpr double two_pi = 6.28318530717958647692;
/// The delay window the sweep is mapped onto: a classic flange never reaches the
/// chorus's 15 ms, so the comb stays in the audible "jet" range.
constexpr double base_delay_ms = 0.7;
constexpr double sweep_delay_ms = 4.3;

} // namespace

void Flanger::prepare(double sample_rate) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    reset();
}

void Flanger::reset() noexcept {
    buffer_.fill(0.0F);
    write_index_ = 0;
    phase_ = 0.0;
}

void Flanger::set_params(const FlangerParams &params) noexcept {
    params_.mix = std::clamp(params.mix, 0.0, 1.0);
    params_.rate_hz = std::clamp(params.rate_hz, 0.01, 8.0);
    params_.depth = std::clamp(params.depth, 0.0, 1.0);
    params_.feedback = std::clamp(params.feedback, -0.9, 0.9);
}

auto Flanger::read(double delay_samples) const noexcept -> Sample {
    const auto clamped = std::clamp(delay_samples, 1.0, static_cast<double>(max_delay_samples - 2));
    auto position = static_cast<double>(write_index_) - clamped;
    while (position < 0.0) {
        position += max_delay_samples;
    }
    const auto index = static_cast<int>(position);
    const auto fraction = static_cast<Sample>(position - index);
    const auto a = buffer_[static_cast<std::size_t>(index) % max_delay_samples];
    const auto b = buffer_[static_cast<std::size_t>(index + 1) % max_delay_samples];
    return a + (b - a) * fraction;
}

void Flanger::process_stereo(Sample in_left, Sample in_right, Sample &out_left,
                             Sample &out_right) noexcept {
    if (params_.mix <= 0.0) {
        // A disengaged module is not a quiet module: it is the signal itself.
        out_left = in_left;
        out_right = in_right;
        return;
    }

    // Quadrature taps: the two channels comb at different delays, which is what
    // gives the module its sideways motion without touching the dry image.
    const auto lfo_left = 0.5 + 0.5 * std::sin(phase_ * two_pi);
    const auto lfo_right = 0.5 + 0.5 * std::sin((phase_ + 0.25) * two_pi);
    const auto window = (base_delay_ms + sweep_delay_ms * params_.depth) * sample_rate_ * 0.001;
    const auto wet_left = read(1.0 + window * lfo_left);
    const auto wet_right = read(1.0 + window * lfo_right);

    const auto mid = 0.5F * (in_left + in_right);
    buffer_[static_cast<std::size_t>(write_index_)] =
        sanitise(static_cast<Sample>(mid + params_.feedback * 0.5 * (wet_left + wet_right)));
    write_index_ = (write_index_ + 1) % max_delay_samples;

    const auto mix = static_cast<Sample>(params_.mix);
    const auto dry = static_cast<Sample>(1.0 - params_.mix);
    out_left = sanitise(in_left * dry + wet_left * mix);
    out_right = sanitise(in_right * dry + wet_right * mix);

    phase_ += params_.rate_hz / sample_rate_;
    if (phase_ >= 1.0) {
        phase_ -= std::floor(phase_);
    }
}

} // namespace selfsynth::engine::fx
