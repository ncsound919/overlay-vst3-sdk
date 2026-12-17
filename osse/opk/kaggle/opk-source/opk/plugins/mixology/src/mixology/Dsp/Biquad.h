#pragma once

// Ported verbatim from Mixology `Source/Dsp/Biquad.h` (JUCE-free).

#include "DspUtil.h"

namespace mixology
{
    enum class BiquadType { lowpass, highpass, peaking, lowshelf, highshelf };

    struct BiquadCoefficients
    {
        double b0 { 1.0 }, b1 { 0.0 }, b2 { 0.0 }, a1 { 0.0 }, a2 { 0.0 };
    };

    /// Exact Robert Bristow-Johnson Audio EQ Cookbook normalised coefficients.
    BiquadCoefficients computeRbjCoefficients (BiquadType type,
                                               double freqHz,
                                               double sampleRate,
                                               double qFactor,
                                               double gainDb);

    /// Analytic |H(e^jw)| in dB, used to verify filter responses in tests.
    double evaluateBiquadAnalyticMagnitudeDb (const BiquadCoefficients& coeffs,
                                              double freqHz,
                                              double sampleRate);

    /// Direct Form II Transposed biquad (zero allocation per sample).
    class DspBiquadFilter
    {
    public:
        void setCoefficients (const BiquadCoefficients& c) noexcept
        {
            b0_ = c.b0; b1_ = c.b1; b2_ = c.b2; a1_ = c.a1; a2_ = c.a2;
        }

        void reset() noexcept { z1_ = 0.0; z2_ = 0.0; }

        double processSample (double x) noexcept
        {
            const double y = b0_ * x + z1_;
            z1_ = sanitizeSample (b1_ * x - a1_ * y + z2_);
            z2_ = sanitizeSample (b2_ * x - a2_ * y);
            return sanitizeSample (y);
        }

    private:
        double b0_ { 1.0 }, b1_ { 0.0 }, b2_ { 0.0 }, a1_ { 0.0 }, a2_ { 0.0 };
        double z1_ { 0.0 }, z2_ { 0.0 };
    };
}
