#pragma once

#include "selfsynth/engine/types.hpp"

#include <array>

namespace selfsynth::engine::fx {

/// The rack's phaser: six first-order all-pass stages per channel with a swept
/// break frequency and a feedback path. `mix` of exactly 0 is a hard bypass, so
/// a rack that never engages the module renders bit-identically to an engine
/// without it.
struct PhaserParams {
    double mix{0.0};
    /// Sweep rate, Hz.
    double rate_hz{0.30};
    /// Sweep depth, 0..1: 0 pins the notches, 1 sweeps a full decade.
    double depth{0.5};
    /// Feedback, 0..0.9. More feedback sharpens the notches.
    double feedback{0.20};

    friend auto operator==(const PhaserParams &, const PhaserParams &) noexcept -> bool = default;
};

class Phaser {
  public:
    void prepare(double sample_rate) noexcept;
    void reset() noexcept;

    void set_params(const PhaserParams &params) noexcept;
    [[nodiscard]] auto params() const noexcept -> PhaserParams { return params_; }

    void process_stereo(Sample in_left, Sample in_right, Sample &out_left,
                        Sample &out_right) noexcept;

  private:
    static constexpr int stages = 6;
    /// The LFO is slow and the ears are not, so the all-pass coefficient is
    /// recomputed once per 32 samples and interpolated in between: two `tan`
    /// calls per control tick instead of two per sample.
    static constexpr int control_interval = 32;

    struct Stage {
        double x1{0.0};
        double y1{0.0};
    };

    void update_targets(double phase) noexcept;
    [[nodiscard]] static auto allpass_coefficient(double hz, double sample_rate) noexcept -> double;

    std::array<Stage, stages> left_{};
    std::array<Stage, stages> right_{};
    double coefficient_left_{0.0};
    double coefficient_right_{0.0};
    double target_left_{0.0};
    double target_right_{0.0};
    double feedback_left_{0.0};
    double feedback_right_{0.0};
    int counter_{0};
    double sample_rate_{default_sample_rate};
    double phase_{0.0};
    PhaserParams params_{};
};

} // namespace selfsynth::engine::fx
