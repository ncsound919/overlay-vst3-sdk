#include "selfsynth/engine/reverb.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine {
namespace {

constexpr double two_pi = 6.28318530717958647692;

// Comb delays (seconds) chosen to be mutually prime-ish so the tail has no
// flutter echo. The right channel is a few samples longer, which is what makes
// the reverb wide without any modulation.
constexpr std::array<double, 4> comb_seconds_left{0.0319, 0.0337, 0.0303, 0.0291};
constexpr std::array<double, 4> comb_seconds_right{0.0322, 0.0341, 0.0307, 0.0295};
constexpr std::array<double, 2> allpass_seconds_left{0.0047, 0.0117};
constexpr std::array<double, 2> allpass_seconds_right{0.0050, 0.0121};

constexpr double allpass_gain = 0.5;

[[nodiscard]] auto scaled_length(double seconds, double scale, double sample_rate) noexcept -> int {
    const auto samples = static_cast<int>(seconds * scale * sample_rate);
    return std::clamp(samples, 32, 4094);
}

} // namespace

auto Reverb::CombLine::process(Sample input, double feedback, double damping) noexcept -> Sample {
    const auto output = buffer[static_cast<std::size_t>(index)];
    // Damping low-passes the loop, so the tail darkens as it decays. The state
    // is bounded by the output, keeping the loop gain below `feedback`.
    const auto state = damp_state + (static_cast<double>(output) - damp_state) * damping;
    damp_state = state;
    buffer[static_cast<std::size_t>(index)] =
        sanitise(static_cast<Sample>(static_cast<double>(input) + state * feedback));
    index = (index + 1) % length;
    return output;
}

auto Reverb::AllpassLine::process(Sample input, double gain) noexcept -> Sample {
    const auto buffered = buffer[static_cast<std::size_t>(index)];
    const auto output = static_cast<double>(buffered) - static_cast<double>(input);
    buffer[static_cast<std::size_t>(index)] =
        sanitise(static_cast<Sample>(static_cast<double>(input) + output * gain));
    index = (index + 1) % length;
    return sanitise(static_cast<Sample>(output));
}

void Reverb::prepare(double sample_rate) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    update_lengths();
    reset();
}

void Reverb::reset() noexcept {
    for (auto &comb : combs_left_) {
        comb.buffer.fill(0.0F);
        comb.index = 0;
        comb.damp_state = 0.0;
    }
    for (auto &comb : combs_right_) {
        comb.buffer.fill(0.0F);
        comb.index = 0;
        comb.damp_state = 0.0;
    }
    for (auto &allpass : allpass_left_) {
        allpass.buffer.fill(0.0F);
        allpass.index = 0;
    }
    for (auto &allpass : allpass_right_) {
        allpass.buffer.fill(0.0F);
        allpass.index = 0;
    }
}

void Reverb::update_lengths() noexcept {
    const auto scale = 0.55 + 0.60 * std::clamp(size_, 0.0, 1.0);
    for (int comb = 0; comb < comb_count; ++comb) {
        const auto slot = static_cast<std::size_t>(comb);
        combs_left_[slot].length = scaled_length(comb_seconds_left[slot], scale, sample_rate_);
        combs_right_[slot].length = scaled_length(comb_seconds_right[slot], scale, sample_rate_);
        if (combs_left_[slot].index >= combs_left_[slot].length) {
            combs_left_[slot].index = 0;
        }
        if (combs_right_[slot].index >= combs_right_[slot].length) {
            combs_right_[slot].index = 0;
        }
    }
    for (int allpass = 0; allpass < allpass_count; ++allpass) {
        const auto slot = static_cast<std::size_t>(allpass);
        allpass_left_[slot].length = scaled_length(allpass_seconds_left[slot], 1.0, sample_rate_);
        allpass_right_[slot].length = scaled_length(allpass_seconds_right[slot], 1.0, sample_rate_);
        if (allpass_left_[slot].index >= allpass_left_[slot].length) {
            allpass_left_[slot].index = 0;
        }
        if (allpass_right_[slot].index >= allpass_right_[slot].length) {
            allpass_right_[slot].index = 0;
        }
    }

    // RT60 ~= 1.2 s at size 0 .. 2.4 s at size 1, always with a stable loop.
    feedback_ = std::clamp(0.70 + 0.18 * size_, 0.0, 0.90);
    const auto corner_hz = 8500.0 * std::pow(0.10, std::clamp(damping_, 0.0, 1.0));
    damp_coefficient_ = 1.0 - std::exp(-two_pi * corner_hz / sample_rate_);
}

void Reverb::set_size(double size) noexcept {
    size_ = std::clamp(size, 0.0, 1.0);
    update_lengths();
}

void Reverb::set_damping(double damping) noexcept {
    damping_ = std::clamp(damping, 0.0, 1.0);
    update_lengths();
}

auto Reverb::process_channel(std::array<CombLine, comb_count> &combs,
                             std::array<AllpassLine, allpass_count> &allpasses, Sample input,
                             double feedback, double damping) noexcept -> Sample {
    // Parallel combs: the classic Schroeder/Moorer front end.
    double sum = 0.0;
    for (auto &comb : combs) {
        sum += static_cast<double>(comb.process(input, feedback, damping));
    }
    auto value = static_cast<Sample>(sum * 0.25);

    // Series allpasses flatten the comb resonances into a diffuse tail.
    for (auto &allpass : allpasses) {
        value = allpass.process(value, allpass_gain);
    }
    return value;
}

void Reverb::process_send(Sample in_left, Sample in_right, Sample &wet_left,
                          Sample &wet_right) noexcept {
    wet_left = process_channel(combs_left_, allpass_left_, in_left, feedback_, damp_coefficient_);
    wet_right =
        process_channel(combs_right_, allpass_right_, in_right, feedback_, damp_coefficient_);
}

} // namespace selfsynth::engine
