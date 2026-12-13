#pragma once

#include "selfsynth/engine/fx/biquad.hpp"

#include <cstdint>

namespace selfsynth::engine::fx {

/// Compressor curve models, ported from the VoxStudio channel strip.
///
/// These rescale the knee, attack, release and ratio slope; they are curve
/// models, not circuit models. Nothing here simulates a component, transformer
/// or valve — the names describe the shape a listener hears.
enum class CompressorType : std::uint8_t {
    clean = 0,
    fet,
    opto,
    vari_mu,
};

struct CompressorParams {
    double threshold_db{-18.0};
    double ratio{2.5};
    double attack_ms{20.0};
    double release_ms{180.0};
    double knee_db{8.0};
    double makeup_db{0.0};
    CompressorType type{CompressorType::clean};

    friend auto operator==(const CompressorParams &,
                           const CompressorParams &) noexcept -> bool = default;
};

/// Stereo-linked peak compressor with a soft knee.
///
/// The detector is the louder of the two channels and one gain is applied to
/// both: compressing channels independently moves the phantom centre whenever
/// the material moves, which is worse than a little lost width. The gain is
/// smoothed in dB, so attack and release mean the same thing at every ratio.
class Compressor {
  public:
    void prepare(double sample_rate) noexcept;
    void reset() noexcept;

    void set_params(const CompressorParams &params) noexcept;
    void process(double &left, double &right) noexcept;

    [[nodiscard]] auto gain_reduction_db() const noexcept -> double { return -gain_db_; }
    [[nodiscard]] auto params() const noexcept -> CompressorParams { return params_; }

  private:
    [[nodiscard]] auto time_coefficient(double milliseconds) const noexcept -> double;
    void retune() noexcept;

    CompressorParams params_{};
    double sample_rate_{48000.0};
    double envelope_{0.0};
    double gain_db_{0.0};
    double attack_coefficient_{1.0};
    double release_coefficient_{1.0};
    double makeup_gain_{1.0};
    double knee_db_{8.0};
    double ratio_{2.5};
};

/// Bypass lives on the owning strip (`MasterStripParams::limiter_enabled`), so a
/// limiter in the graph always limits. Two gates on one stage is how a safety
/// ends up silently doing nothing.
struct LimiterParams {
    double ceiling_db{-1.0};
    double release_ms{80.0};

    friend auto operator==(const LimiterParams &, const LimiterParams &) noexcept -> bool = default;
};

/// Peak limiter that catches what the strip has already done.
///
/// Attack is a fixed 1 ms rather than a control: a faster attack needs lookahead
/// to avoid distorting the first cycle, and lookahead needs latency reported to
/// the host. A 1 ms attack plus a hard clamp at the ceiling is honest about what
/// it is — a safety, not a mastering limiter.
class Limiter {
  public:
    void prepare(double sample_rate) noexcept;
    void reset() noexcept;

    void set_params(const LimiterParams &params) noexcept;
    void process(double &left, double &right) noexcept;

    [[nodiscard]] auto gain_reduction_db() const noexcept -> double;
    [[nodiscard]] auto params() const noexcept -> LimiterParams { return params_; }

  private:
    LimiterParams params_{};
    double sample_rate_{48000.0};
    double ceiling_{0.8912509381337456};
    double envelope_{0.0};
    double gain_{1.0};
    double attack_coefficient_{1.0};
    double release_coefficient_{0.0};
};

} // namespace selfsynth::engine::fx
