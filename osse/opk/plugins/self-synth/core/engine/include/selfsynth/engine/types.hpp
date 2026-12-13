#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace selfsynth::engine {

using Sample = float;
using Frame = std::uint64_t;

/// Concert pitch used by the engine frequency conversions.
inline constexpr double concert_a_hz = 440.0;

/// Fallback rate for a host that has not called prepare() yet.
inline constexpr double default_sample_rate = 48.0e3;
inline constexpr int default_block_size = 128;
inline constexpr int max_block_size = 512;
inline constexpr int max_voices = 16;

/// One-pole parameter smoother. Audio-thread safe: no allocation, no locks.
class SmoothedValue {
  public:
    constexpr SmoothedValue() noexcept = default;

    void prepare(double sample_rate, double time_seconds) noexcept {
        const auto samples = std::max(1.0, sample_rate * time_seconds);
        coefficient_ = 1.0 - std::exp(-1.0 / samples);
    }

    void reset(double value) noexcept {
        current_ = value;
        target_ = value;
    }

    void set_target(double value) noexcept { target_ = value; }

    [[nodiscard]] auto next() noexcept -> double {
        current_ += (target_ - current_) * coefficient_;
        return current_;
    }

    [[nodiscard]] auto current() const noexcept -> double { return current_; }
    [[nodiscard]] auto target() const noexcept -> double { return target_; }

  private:
    double current_{0.0};
    double target_{0.0};
    double coefficient_{1.0};
};

/// Flushes denormals and non-finite values without branching into undefined
/// territory. Used at every effect boundary.
[[nodiscard]] inline auto sanitise(Sample value) noexcept -> Sample {
    if (!std::isfinite(value)) {
        return 0.0F;
    }
    if (std::abs(value) < 1.0e-20F) {
        return 0.0F;
    }
    return std::clamp(value, -16.0F, 16.0F);
}

[[nodiscard]] inline auto midi_to_frequency(double midi) noexcept -> double {
    return concert_a_hz * std::pow(2.0, (midi - 69.0) / 12.0);
}

} // namespace selfsynth::engine
