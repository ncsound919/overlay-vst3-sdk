#include "Biquad.h"

#include <algorithm>

namespace vocalprep
{

void Biquad::setCoeffs (double b0, double b1, double b2,
                        double a0, double a1, double a2) noexcept
{
    b0_ = b0 / a0;
    b1_ = b1 / a0;
    b2_ = b2 / a0;
    a1_ = a1 / a0;
    a2_ = a2 / a0;
}

void Biquad::setPeaking (double f0Hz, double q, double gainDb) noexcept
{
    const double A     = std::pow (10.0, gainDb / 40.0);
    const double omega = 2.0 * kPi * f0Hz / sr_;
    const double cosw  = std::cos (omega);
    const double alpha = std::sin (omega) / (2.0 * q);

    setCoeffs (1.0 + alpha * A, -2.0 * cosw, 1.0 - alpha * A,
               1.0 + alpha / A, -2.0 * cosw, 1.0 - alpha / A);
}

// RBJ shelving forms. `q` is kept in the signature for API compatibility but
// is not part of the cookbook shelf equations: the transition shape is set by
// `slope` (S), which must be used inside alpha:
//   alpha = sin(w0)/2 * sqrt((A + 1/A) * (1/S - 1) + 2)
// The earlier version folded `slope` into the 2*sqrt(A)*alpha term and used the
// peaking alpha, which mistuned the shelf width and overshot the gain.
namespace
{
inline double shelfAlpha (double omega, double A, double slope) noexcept
{
    const double S      = std::min (10.0, std::max (0.1, slope));
    const double inside = (A + 1.0 / A) * (1.0 / S - 1.0) + 2.0;
    return std::sin (omega) * 0.5 * std::sqrt (std::max (0.0, inside));
}
}

void Biquad::setShelfLow (double f0Hz, double q, double gainDb, double slope) noexcept
{
    (void) q;
    const double A             = std::pow (10.0, gainDb / 40.0);
    const double omega         = 2.0 * kPi * f0Hz / sr_;
    const double cosw          = std::cos (omega);
    const double alpha         = shelfAlpha (omega, A, slope);
    const double twoSqrtAAlpha = 2.0 * std::sqrt (A) * alpha;

    setCoeffs (A * ((A + 1.0) - (A - 1.0) * cosw + twoSqrtAAlpha),
               2.0 * A * ((A - 1.0) - (A + 1.0) * cosw),
               A * ((A + 1.0) - (A - 1.0) * cosw - twoSqrtAAlpha),
               (A + 1.0) + (A - 1.0) * cosw + twoSqrtAAlpha,
               -2.0 * ((A - 1.0) + (A + 1.0) * cosw),
               (A + 1.0) + (A - 1.0) * cosw - twoSqrtAAlpha);
}

void Biquad::setShelfHigh (double f0Hz, double q, double gainDb, double slope) noexcept
{
    (void) q;
    const double A             = std::pow (10.0, gainDb / 40.0);
    const double omega         = 2.0 * kPi * f0Hz / sr_;
    const double cosw          = std::cos (omega);
    const double alpha         = shelfAlpha (omega, A, slope);
    const double twoSqrtAAlpha = 2.0 * std::sqrt (A) * alpha;

    setCoeffs (A * ((A + 1.0) + (A - 1.0) * cosw + twoSqrtAAlpha),
               -2.0 * A * ((A - 1.0) + (A + 1.0) * cosw),
               A * ((A + 1.0) + (A - 1.0) * cosw - twoSqrtAAlpha),
               (A + 1.0) - (A - 1.0) * cosw + twoSqrtAAlpha,
               2.0 * ((A - 1.0) - (A + 1.0) * cosw),
               (A + 1.0) - (A - 1.0) * cosw - twoSqrtAAlpha);
}

void Biquad::setLowPass (double f0Hz, double q) noexcept
{
    const double omega = 2.0 * kPi * f0Hz / sr_;
    const double cosw  = std::cos (omega);
    const double alpha = std::sin (omega) / (2.0 * q);
    const double b     = (1.0 - cosw) * 0.5;

    setCoeffs (b, 1.0 - cosw, b,
               1.0 + alpha, -2.0 * cosw, 1.0 - alpha);
}

void Biquad::setHighPass (double f0Hz, double q) noexcept
{
    const double omega = 2.0 * kPi * f0Hz / sr_;
    const double cosw  = std::cos (omega);
    const double alpha = std::sin (omega) / (2.0 * q);
    const double b     = (1.0 + cosw) * 0.5;

    setCoeffs (b, -(1.0 + cosw), b,
               1.0 + alpha, -2.0 * cosw, 1.0 - alpha);
}

double Biquad::magnitudeDb (double freqHz) const noexcept
{
    const double omega = 2.0 * kPi * freqHz / sr_;
    const double c1    = std::cos (omega);
    const double s1    = -std::sin (omega);
    const double c2    = std::cos (2.0 * omega);
    const double s2    = -std::sin (2.0 * omega);

    const double numRe = b0_ + b1_ * c1 + b2_ * c2;
    const double numIm = b1_ * s1 + b2_ * s2;
    const double denRe = 1.0 + a1_ * c1 + a2_ * c2;
    const double denIm = a1_ * s1 + a2_ * s2;

    const double num = numRe * numRe + numIm * numIm;
    const double den = denRe * denRe + denIm * denIm;
    return 10.0 * std::log10 (std::max (1.0e-24, num / std::max (1.0e-24, den)));
}

void Biquad::process (float* x, int n) noexcept
{
    for (int i = 0; i < n; ++i)
    {
        const double in = (double) x[i];
        const double v  = b0_ * in + (double) z1_;
        z1_             = (float) (b1_ * in + (double) z2_ - a1_ * v);
        z2_             = (float) (b2_ * in - a2_ * v);
        x[i]            = (float) v;
    }
}

} // namespace vocalprep
