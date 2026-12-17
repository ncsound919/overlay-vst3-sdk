#pragma once

#include "selfsynth/engine/fx/biquad.hpp"
#include "selfsynth/engine/fx/dynamics.hpp"

namespace selfsynth::engine::fx {

/// Master bus strip, ported from the VoxStudio channel strip: three-band EQ into
/// a stereo-linked glue compressor into a safety limiter.
///
/// Every stage is off or exactly transparent at its default, so an engine that
/// never touches the strip renders bit-identical audio to one without it. The
/// EQ stays in the graph at 0 dB because that is an exact passthrough; enabling
/// it is a parameter, not a structural change.
struct MasterStripParams {
    bool eq_enabled{true};
    double low_db{0.0};
    double mid_db{0.0};
    double high_db{0.0};

    bool comp_enabled{false};
    CompressorParams comp{};

    bool limiter_enabled{false};
    LimiterParams limiter{};

    friend auto operator==(const MasterStripParams &,
                           const MasterStripParams &) noexcept -> bool = default;
};

/// Fixed EQ corners chosen for a full mix rather than a voice: a low shelf that
/// lifts or trims the bass without muddying the kick, a broad presence peak, and
/// an air shelf above the cymbals.
inline constexpr double strip_low_hz = 120.0;
inline constexpr double strip_mid_hz = 1100.0;
inline constexpr double strip_mid_q = 0.9;
inline constexpr double strip_high_hz = 6000.0;

class MasterStrip {
  public:
    void prepare(double sample_rate) noexcept;
    void reset() noexcept;

    void set_params(const MasterStripParams &params) noexcept;
    void process(double &left, double &right) noexcept;

    [[nodiscard]] auto params() const noexcept -> MasterStripParams { return params_; }
    [[nodiscard]] auto gain_reduction_db() const noexcept -> double;
    [[nodiscard]] auto limiter_gain_reduction_db() const noexcept -> double;

  private:
    void retune() noexcept;

    Biquad low_{};
    Biquad mid_{};
    Biquad high_{};
    Compressor compressor_{};
    Limiter limiter_{};
    MasterStripParams params_{};
    double sample_rate_{48000.0};
};

} // namespace selfsynth::engine::fx
