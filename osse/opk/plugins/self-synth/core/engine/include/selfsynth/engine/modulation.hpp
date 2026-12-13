#pragma once

#include "selfsynth/common/rng.hpp"
#include "selfsynth/engine/types.hpp"

namespace selfsynth::engine {

enum class LfoShape : std::uint8_t {
    sine = 0,
    triangle,
    sample_and_hold,
};

class Lfo {
  public:
    void prepare(double sample_rate) noexcept;
    void reset(double phase = 0.0) noexcept;

    void set_rate(double hz) noexcept;
    void set_shape(LfoShape shape) noexcept;
    void set_seed(std::uint64_t seed) noexcept;

    [[nodiscard]] auto next() noexcept -> Sample;

  private:
    double sample_rate_{default_sample_rate};
    double rate_hz_{1.0};
    double phase_{0.0};
    LfoShape shape_{LfoShape::sine};
    Sample held_{0.0F};
    common::Rng rng_{0};
};

/// Slow, seeded pitch/filter wander. Two low-pass filtered noise streams give
/// each voice a stable but non-periodic drift.
class Drift {
  public:
    void prepare(double sample_rate, std::uint64_t seed) noexcept;
    void reset() noexcept;

    void set_rate(double hz) noexcept;
    void set_depth(double depth) noexcept;

    [[nodiscard]] auto next() noexcept -> Sample;

  private:
    double sample_rate_{default_sample_rate};
    double coefficient_{0.0001};
    double depth_{1.0};
    double current_{0.0};
    double target_{0.0};
    common::Rng rng_{0};
};

} // namespace selfsynth::engine
