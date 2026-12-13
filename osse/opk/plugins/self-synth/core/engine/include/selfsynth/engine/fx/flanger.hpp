#pragma once

#include "selfsynth/engine/types.hpp"

#include <array>

namespace selfsynth::engine::fx {

/// The rack's flanger: one short modulated delay line, two quadrature taps and a
/// feedback path. `mix` of exactly 0 is a hard bypass, so a rack that never
/// engages the module renders bit-identically to an engine without it.
struct FlangerParams {
    double mix{0.0};
    /// Sweep rate, Hz.
    double rate_hz{0.25};
    /// Sweep depth, 0..1, mapped onto the module's 0.7..5 ms delay window.
    double depth{0.6};
    /// Feedback, -0.9..0.9. Positive tightens the comb, negative hollows it.
    double feedback{0.35};

    friend auto operator==(const FlangerParams &, const FlangerParams &) noexcept -> bool = default;
};

/// Stereo flanger. Both taps read one delay line fed by the mid signal, so the
/// mixer's pan decisions survive and the two channels stay coherent.
class Flanger {
  public:
    void prepare(double sample_rate) noexcept;
    void reset() noexcept;

    void set_params(const FlangerParams &params) noexcept;
    [[nodiscard]] auto params() const noexcept -> FlangerParams { return params_; }

    void process_stereo(Sample in_left, Sample in_right, Sample &out_left,
                        Sample &out_right) noexcept;

  private:
    static constexpr int max_delay_samples = 4096;

    [[nodiscard]] auto read(double delay_samples) const noexcept -> Sample;

    std::array<Sample, max_delay_samples> buffer_{};
    int write_index_{0};
    double sample_rate_{default_sample_rate};
    double phase_{0.0};
    FlangerParams params_{};
};

} // namespace selfsynth::engine::fx
