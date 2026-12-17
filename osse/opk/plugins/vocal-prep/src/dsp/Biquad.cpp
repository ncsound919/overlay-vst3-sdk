#include "Biquad.h"

#include <algorithm>

namespace vocalprep
{

void Biquad::setCoeffs (double b0, double b1, double b2,
                        double a0, double a1, double a2) noexcept
{
    const double nb0 = b0 / a0;
    const double nb1 = b1 / a0;
    const double nb2 = b2 / a0;
    const double na1 = a1 / a0;
    const double na2 = a2 / a0;

    // Identical target: do not disturb an in-flight ramp or re-arm it.
    if (nb0 == tb0_ && nb1 == tb1_ && nb2 == tb2_ && na1 == ta1_ && na2 == ta2_)
        return;

    tb0_ = nb0;
    tb1_ = nb1;
    tb2_ = nb2;
    ta1_ = na1;
    ta2_ = na2;

    if (rampSamples_ <= 0 || !hasProcessed_) {
        b0_ = nb0;
        b1_ = nb1;
        b2_ = nb2;
        a1_ = na1;
        a2_ = na2;
        rampPos_ = rampLen_ = 0;
        return;
    }

    // Start from the coefficients currently applied so a mid-ramp change
    // continues smoothly rather than jumping back to the previous design.
    fb0_ = b0_;
    fb1_ = b1_;
    fb2_ = b2_;
    fa1_ = a1_;
    fa2_ = a2_;
    rampPos_ = 0;
    rampLen_ = rampSamples_;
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
    hasProcessed_ = true;
    // Keep the state in locals so the filter recurrence stays in registers;
    // the float quantization points (and therefore the output) are unchanged.
    float z1 = z1_;
    float z2 = z2_;

    if (rampPos_ < rampLen_)
    {
        const double invLen = 1.0 / static_cast<double>(rampLen_);
        const double db0 = tb0_ - fb0_;
        const double db1 = tb1_ - fb1_;
        const double db2 = tb2_ - fb2_;
        const double da1 = ta1_ - fa1_;
        const double da2 = ta2_ - fa2_;
        for (int i = 0; i < n; ++i)
        {
            ++rampPos_;
            const double t = static_cast<double>(rampPos_) * invLen;
            if (rampPos_ >= rampLen_)
            {
                b0_ = tb0_;
                b1_ = tb1_;
                b2_ = tb2_;
                a1_ = ta1_;
                a2_ = ta2_;
            }
            else
            {
                b0_ = fb0_ + db0 * t;
                b1_ = fb1_ + db1 * t;
                b2_ = fb2_ + db2 * t;
                a1_ = fa1_ + da1 * t;
                a2_ = fa2_ + da2 * t;
            }

            const double in = (double) x[i];
            const double v  = b0_ * in + (double) z1;
            z1              = (float) (b1_ * in + (double) z2 - a1_ * v);
            z2              = (float) (b2_ * in - a2_ * v);
            x[i]            = (float) v;
        }
        z1_ = z1;
        z2_ = z2;
        return;
    }

    for (int i = 0; i < n; ++i)
    {
        const double in = (double) x[i];
        const double v  = b0_ * in + (double) z1;
        z1              = (float) (b1_ * in + (double) z2 - a1_ * v);
        z2              = (float) (b2_ * in - a2_ * v);
        x[i]            = (float) v;
    }
    z1_ = z1;
    z2_ = z2;
}

} // namespace vocalprep
