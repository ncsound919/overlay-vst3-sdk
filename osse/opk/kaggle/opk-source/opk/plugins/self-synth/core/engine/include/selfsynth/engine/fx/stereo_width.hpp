#pragma once

#include "selfsynth/engine/types.hpp"

#include <array>

namespace selfsynth::engine::fx {

/// Mid/side width with a mono-bass guard. The side signal is split at
/// `bass_mono_hz`: everything below the guard is forced to the centre so a
/// widened mix never smears the low end, everything above is scaled by `width`.
/// A `width` of exactly 1.0 is a hard bypass, so the factory rack — and every
/// golden fixture — renders bit-identically.
struct StereoWidthParams {
    /// 0 = mono, 1 = untouched, 2 = double. Values are clamped to 0..2.
    double width{1.0};
    /// Mono-bass guard corner, Hz. 60..400.
    double bass_mono_hz{120.0};

    friend bool operator==(const StereoWidthParams &, const StereoWidthParams &) noexcept = default;
};

class StereoWidth {
  public:
    void prepare(double sample_rate) noexcept;
    void reset() noexcept;

    void set_params(const StereoWidthParams &params) noexcept;
    [[nodiscard]] auto params() const noexcept -> StereoWidthParams { return params_; }
    [[nodiscard]] static auto engaged(double width) noexcept -> bool { return width != 1.0; }

    void process_stereo(Sample &left, Sample &right) noexcept;

  private:
    /// Four cascaded one-pole high-passes: 24 dB/oct of guard, so a 60 Hz side
    /// signal is 28 dB down instead of merely tilted. Cheap enough per sample
    /// that it never shows up in the block budget.
    static constexpr int guard_stages = 4;

    double sample_rate_{default_sample_rate};
    double coefficient_{0.0};
    std::array<double, guard_stages> guard_input_{};
    std::array<double, guard_stages> guard_output_{};
    StereoWidthParams params_{};
};

} // namespace selfsynth::engine::fx
