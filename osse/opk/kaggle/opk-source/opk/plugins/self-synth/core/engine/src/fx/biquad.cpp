#include "selfsynth/engine/fx/biquad.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine::fx {
namespace {

constexpr double pi = 3.14159265358979323846;
// Butterworth Q for a second-order shelf section (1/sqrt(2)).
constexpr double kButterworthQ = 0.7071067811865476;

/// Any corner at or above this fraction of the sample rate is pulled down before
/// the bilinear transform: sin(w0) collapses at Nyquist, and a NaN coefficient
/// would silence the whole strip.
constexpr double max_normalised_frequency = 0.45;

/// w0 for the RBJ cookbook equations. Those coefficients already include the
/// bilinear transform with w0 prewarped, so the tangent must not be applied a
/// second time: w0 = 2 pi f / fs is the whole prewarp.
auto omega(double hz, double sample_rate) noexcept -> double {
    const double limit = max_normalised_frequency * sample_rate;
    const double corner = std::clamp(hz, 1.0, limit);
    return 2.0 * pi * corner / sample_rate;
}

} // namespace

void Biquad::set_normalised(double b0, double b1, double b2, double a0, double a1,
                            double a2) noexcept {
    if (!std::isfinite(a0) || a0 == 0.0) {
        // A degenerate coefficient set is a passthrough, not silence.
        b0_ = 1.0;
        b1_ = 0.0;
        b2_ = 0.0;
        a1_ = 0.0;
        a2_ = 0.0;
        return;
    }

    b0_ = b0 / a0;
    b1_ = b1 / a0;
    b2_ = b2 / a0;
    a1_ = a1 / a0;
    a2_ = a2 / a0;
}

void Biquad::set_low_shelf(double sample_rate, double hz, double gain_db) noexcept {
    const double w0 = omega(hz, sample_rate);
    const double cosw = std::cos(w0);
    const double alpha = std::sin(w0) * kButterworthQ;
    const double a = std::pow(10.0, gain_db / 40.0);

    const double b0 = a * ((a + 1.0) - (a - 1.0) * cosw + 2.0 * std::sqrt(a) * alpha);
    const double b1 = 2.0 * a * ((a - 1.0) - (a + 1.0) * cosw);
    const double b2 = a * ((a + 1.0) - (a - 1.0) * cosw - 2.0 * std::sqrt(a) * alpha);
    const double a0 = (a + 1.0) + (a - 1.0) * cosw + 2.0 * std::sqrt(a) * alpha;
    const double a1 = -2.0 * ((a - 1.0) + (a + 1.0) * cosw);
    const double a2 = (a + 1.0) + (a - 1.0) * cosw - 2.0 * std::sqrt(a) * alpha;

    set_normalised(b0, b1, b2, a0, a1, a2);
}

void Biquad::set_peaking(double sample_rate, double hz, double q, double gain_db) noexcept {
    const double w0 = omega(hz, sample_rate);
    const double cosw = std::cos(w0);
    const double alpha = std::sin(w0) / (2.0 * std::max(q, 0.05));
    const double a = std::pow(10.0, gain_db / 40.0);

    const double b0 = 1.0 + alpha * a;
    const double b1 = -2.0 * cosw;
    const double b2 = 1.0 - alpha * a;
    const double a0 = 1.0 + alpha / a;
    const double a1 = -2.0 * cosw;
    const double a2 = 1.0 - alpha / a;

    set_normalised(b0, b1, b2, a0, a1, a2);
}

void Biquad::set_high_shelf(double sample_rate, double hz, double gain_db) noexcept {
    const double w0 = omega(hz, sample_rate);
    const double cosw = std::cos(w0);
    const double alpha = std::sin(w0) * kButterworthQ;
    const double a = std::pow(10.0, gain_db / 40.0);

    const double b0 = a * ((a + 1.0) + (a - 1.0) * cosw + 2.0 * std::sqrt(a) * alpha);
    const double b1 = -2.0 * a * ((a - 1.0) + (a + 1.0) * cosw);
    const double b2 = a * ((a + 1.0) + (a - 1.0) * cosw - 2.0 * std::sqrt(a) * alpha);
    const double a0 = (a + 1.0) - (a - 1.0) * cosw + 2.0 * std::sqrt(a) * alpha;
    const double a1 = 2.0 * ((a - 1.0) - (a + 1.0) * cosw);
    const double a2 = (a + 1.0) - (a - 1.0) * cosw - 2.0 * std::sqrt(a) * alpha;

    set_normalised(b0, b1, b2, a0, a1, a2);
}

void Biquad::set_high_pass(double sample_rate, double hz, double q) noexcept {
    const double w0 = omega(hz, sample_rate);
    const double cosw = std::cos(w0);
    const double alpha = std::sin(w0) / (2.0 * std::max(q, 0.05));

    const double b0 = (1.0 + cosw) * 0.5;
    const double b1 = -(1.0 + cosw);
    const double b2 = (1.0 + cosw) * 0.5;
    const double a0 = 1.0 + alpha;
    const double a1 = -2.0 * cosw;
    const double a2 = 1.0 - alpha;

    set_normalised(b0, b1, b2, a0, a1, a2);
}

} // namespace selfsynth::engine::fx
