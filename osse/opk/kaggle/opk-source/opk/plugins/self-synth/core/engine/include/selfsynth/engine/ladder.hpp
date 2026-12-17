#pragma once

#include "selfsynth/engine/types.hpp"

namespace selfsynth::engine {

enum class LadderMode : std::uint8_t {
    twelve_db = 0,
    twenty_four_db,
};

/// Zero-delay-feedback four-pole ladder low-pass, written from first principles
/// on the engine's own primitives: four topology-preserving one-pole stages in
/// cascade, with the resonance feedback solved algebraically inside the sample
/// (the classic implicit-solve treatment, cf. Zavalishin's TPT book) so the
/// self-resonance bump stays put under fast cutoff sweeps instead of ringing
/// one sample late. No oversampling inside the filter: the voice drive stage
/// after it is where aliasing enters, and the master tape stage owns that.
///
/// Resonance uses the same 0..1 scale as `StateVariableFilter`; internally it
/// becomes the feedback gain k (self-oscillation lands just past 4, so the
/// control clamps below it). Drive saturates the loop input, but only engages
/// its nonlinearity past 1.0 so a drive of exactly 1.0 is a linear filter and
/// the default tone stays bit-identical to the SVF path's loudness expectations.
class LadderFilter {
  public:
    void prepare(double sample_rate) noexcept;
    void reset() noexcept;

    void set_cutoff(double hz) noexcept;
    void set_resonance(double resonance) noexcept;
    void set_drive(double drive) noexcept;
    void set_mode(LadderMode mode) noexcept { mode_ = mode; }
    void set_cutoff_target(double hz) noexcept { cutoff_.set_target(hz); }

    [[nodiscard]] auto process(Sample input) noexcept -> Sample;

  private:
    void update_coefficients(double cutoff_hz) noexcept;

    double sample_rate_{default_sample_rate};
    double cutoff_hz_{1000.0};
    double resonance_{0.2};
    double drive_{1.0};
    double g_{0.065};
    double big_g_{0.061};
    double feedback_k_{0.8};
    double s1_{0.0};
    double s2_{0.0};
    double s3_{0.0};
    double s4_{0.0};
    LadderMode mode_{LadderMode::twenty_four_db};
    SmoothedValue cutoff_;
};

} // namespace selfsynth::engine
