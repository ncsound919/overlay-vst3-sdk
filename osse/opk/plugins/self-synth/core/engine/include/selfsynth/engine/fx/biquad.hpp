#pragma once

namespace selfsynth::engine::fx {

/// One RBJ-cookbook biquad in transposed direct form II.
///
/// Ported from the VoxStudio channel strip (`rvm::fx::Biquad`): the same
/// prewarped cookbook coefficients, the same Nyquist clamp, the same TDF-II
/// state. TDF-II keeps rounding noise low while a shelf sits at 0 dB for long
/// stretches, which is the normal case for a strip nobody has touched.
///
/// A 0 dB shelf is an exact passthrough, not merely a near one: with a = 1 the
/// numerator and denominator are identical, so b0 = 1, b1 = a1, b2 = a2 and the
/// state stays at zero. That property is what lets the master strip run by
/// default without changing a single rendered sample.
///
/// Allocation-free, noexcept, safe to call from the audio thread once prepared.
class Biquad {
  public:
    void reset() noexcept {
        z1_ = 0.0;
        z2_ = 0.0;
    }

    /// Low shelf with the RBJ slope of 1 (S = 1). `gain_db` may be negative.
    void set_low_shelf(double sample_rate, double hz, double gain_db) noexcept;

    /// Peaking band with an explicit Q.
    void set_peaking(double sample_rate, double hz, double q, double gain_db) noexcept;

    /// High shelf with the RBJ slope of 1.
    void set_high_shelf(double sample_rate, double hz, double gain_db) noexcept;

    /// 2-pole high-pass with an explicit Q.
    void set_high_pass(double sample_rate, double hz, double q) noexcept;

    [[nodiscard]] auto process(double input) noexcept -> double {
        const double output = b0_ * input + z1_;
        z1_ = b1_ * input - a1_ * output + z2_;
        z2_ = b2_ * input - a2_ * output;
        return output;
    }

  private:
    void set_normalised(double b0, double b1, double b2, double a0, double a1, double a2) noexcept;

    double b0_{1.0};
    double b1_{0.0};
    double b2_{0.0};
    double a1_{0.0};
    double a2_{0.0};
    double z1_{0.0};
    double z2_{0.0};
};

} // namespace selfsynth::engine::fx
