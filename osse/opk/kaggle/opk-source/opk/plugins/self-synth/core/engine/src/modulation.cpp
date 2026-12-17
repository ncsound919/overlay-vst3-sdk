#include "selfsynth/engine/modulation.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine {
namespace {

constexpr double two_pi = 6.28318530717958647692;

} // namespace

void Lfo::prepare(double sample_rate) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
}

void Lfo::reset(double phase) noexcept {
    phase_ = phase - std::floor(phase);
    held_ = 0.0F;
}

void Lfo::set_rate(double hz) noexcept {
    rate_hz_ = std::clamp(hz, 0.0, 40.0);
}

void Lfo::set_shape(LfoShape shape) noexcept {
    shape_ = shape;
}

void Lfo::set_seed(std::uint64_t seed) noexcept {
    rng_.reseed(seed);
}

auto Lfo::next() noexcept -> Sample {
    double value = 0.0;
    switch (shape_) {
    case LfoShape::sine:
        value = std::sin(phase_ * two_pi);
        break;
    case LfoShape::triangle:
        value = 1.0 - 4.0 * std::abs(phase_ - 0.5);
        break;
    case LfoShape::sample_and_hold:
        if (phase_ < rate_hz_ / sample_rate_) {
            held_ = static_cast<Sample>(rng_.unit() * 2.0 - 1.0);
        }
        value = held_;
        break;
    }

    phase_ += rate_hz_ / sample_rate_;
    if (phase_ >= 1.0) {
        phase_ -= std::floor(phase_);
    }
    return static_cast<Sample>(value);
}

void Drift::prepare(double sample_rate, std::uint64_t seed) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    rng_.reseed(seed == 0 ? 1 : seed);
    set_rate(0.7);
    reset();
}

void Drift::reset() noexcept {
    current_ = 0.0;
    target_ = static_cast<double>(rng_.unit() * 2.0 - 1.0);
}

void Drift::set_rate(double hz) noexcept {
    const auto samples = std::max(1.0, sample_rate_ / std::clamp(hz, 0.01, 20.0));
    coefficient_ = 1.0 - std::exp(-1.0 / samples);
}

void Drift::set_depth(double depth) noexcept {
    depth_ = std::clamp(depth, 0.0, 1.0);
}

auto Drift::next() noexcept -> Sample {
    current_ += (target_ - current_) * coefficient_;
    if (std::abs(target_ - current_) < 0.0005) {
        target_ = static_cast<double>(rng_.unit() * 2.0 - 1.0);
    }
    return static_cast<Sample>(current_ * depth_);
}

} // namespace selfsynth::engine
