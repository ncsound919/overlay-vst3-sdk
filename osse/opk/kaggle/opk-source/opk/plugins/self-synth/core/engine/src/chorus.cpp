#include "selfsynth/engine/chorus.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine {
namespace {

constexpr double two_pi = 6.28318530717958647692;

} // namespace

void Chorus::prepare(double sample_rate) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    base_delay_samples_ = 0.012 * sample_rate_;
    set_depth(4.0);
    reset();
}

void Chorus::reset() noexcept {
    buffer_.fill(0.0F);
    write_index_ = 0;
    phase_ = 0.0;
    last_left_ = 0.0F;
    last_right_ = 0.0F;
}

void Chorus::set_rate(double hz) noexcept {
    rate_hz_ = std::clamp(hz, 0.01, 8.0);
}

void Chorus::set_depth(double milliseconds) noexcept {
    depth_samples_ = std::clamp(milliseconds, 0.1, 20.0) * sample_rate_ * 0.001;
}

void Chorus::set_mix(double mix) noexcept {
    mix_ = std::clamp(mix, 0.0, 1.0);
}

void Chorus::set_feedback(double feedback) noexcept {
    feedback_ = std::clamp(feedback, -0.9, 0.9);
}

auto Chorus::read(double delay_samples) const noexcept -> Sample {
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

void Chorus::process(Sample input, Sample &out_left, Sample &out_right) noexcept {
    process_stereo(input, input, out_left, out_right);
}

void Chorus::process_stereo(Sample in_left, Sample in_right, Sample &out_left,
                            Sample &out_right) noexcept {
    const auto lfo_left = 0.5 + 0.5 * std::sin(phase_ * two_pi);
    const auto lfo_right = 0.5 + 0.5 * std::sin((phase_ + 0.25) * two_pi);

    const auto delay_left = base_delay_samples_ + depth_samples_ * lfo_left;
    const auto delay_right = base_delay_samples_ + depth_samples_ * lfo_right;

    const auto wet_left = read(delay_left);
    const auto wet_right = read(delay_right);

    // One shared delay line fed by the mid keeps the two taps coherent; the
    // per-channel dry signal is what preserves the mixer's pan decisions.
    const auto mid = 0.5F * (in_left + in_right);
    buffer_[static_cast<std::size_t>(write_index_)] =
        sanitise(static_cast<Sample>(mid + feedback_ * 0.5F * (last_left_ + last_right_)));
    write_index_ = (write_index_ + 1) % max_delay_samples;

    last_left_ = wet_left;
    last_right_ = wet_right;

    const auto mix = static_cast<Sample>(mix_);
    const auto dry = static_cast<Sample>(1.0 - mix_);
    out_left = sanitise(in_left * dry + wet_left * mix);
    out_right = sanitise(in_right * dry + wet_right * mix);

    phase_ += rate_hz_ / sample_rate_;
    if (phase_ >= 1.0) {
        phase_ -= std::floor(phase_);
    }
}

} // namespace selfsynth::engine
