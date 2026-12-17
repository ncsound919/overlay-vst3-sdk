// Ported verbatim from Mixology `Source/Dsp/Biquad.cpp` (JUCE-free).

#include "Biquad.h"

#include <algorithm>

namespace mixology
{
    BiquadCoefficients computeRbjCoefficients (BiquadType type,
                                               double freqHz,
                                               double sampleRate,
                                               double qFactor,
                                               double gainDb)
    {
        const double w0 = (2.0 * 3.14159265358979323846 * freqHz) / sampleRate;
        const double cosW0 = std::cos (w0);
        const double sinW0 = std::sin (w0);
        const double alpha = sinW0 / (2.0 * qFactor);
        const double A = std::pow (10.0, gainDb / 40.0);

        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a0 = 1.0, a1 = 0.0, a2 = 0.0;

        switch (type)
        {
            case BiquadType::lowpass:
                b0 = (1.0 - cosW0) / 2.0;
                b1 = 1.0 - cosW0;
                b2 = (1.0 - cosW0) / 2.0;
                a0 = 1.0 + alpha;
                a1 = -2.0 * cosW0;
                a2 = 1.0 - alpha;
                break;

            case BiquadType::highpass:
                b0 = (1.0 + cosW0) / 2.0;
                b1 = -(1.0 + cosW0);
                b2 = (1.0 + cosW0) / 2.0;
                a0 = 1.0 + alpha;
                a1 = -2.0 * cosW0;
                a2 = 1.0 - alpha;
                break;

            case BiquadType::peaking:
                b0 = 1.0 + alpha * A;
                b1 = -2.0 * cosW0;
                b2 = 1.0 - alpha * A;
                a0 = 1.0 + alpha / A;
                a1 = -2.0 * cosW0;
                a2 = 1.0 - alpha / A;
                break;

            case BiquadType::lowshelf:
            {
                const double twoSqrtAAlpha = 2.0 * std::sqrt (A) * alpha;
                b0 = A * (A + 1.0 - (A - 1.0) * cosW0 + twoSqrtAAlpha);
                b1 = 2.0 * A * (A - 1.0 - (A + 1.0) * cosW0);
                b2 = A * (A + 1.0 - (A - 1.0) * cosW0 - twoSqrtAAlpha);
                a0 = A + 1.0 + (A - 1.0) * cosW0 + twoSqrtAAlpha;
                a1 = -2.0 * (A - 1.0 + (A + 1.0) * cosW0);
                a2 = A + 1.0 + (A - 1.0) * cosW0 - twoSqrtAAlpha;
                break;
            }

            case BiquadType::highshelf:
            {
                const double twoSqrtAAlpha = 2.0 * std::sqrt (A) * alpha;
                b0 = A * (A + 1.0 + (A - 1.0) * cosW0 + twoSqrtAAlpha);
                b1 = -2.0 * A * (A - 1.0 + (A + 1.0) * cosW0);
                b2 = A * (A + 1.0 + (A - 1.0) * cosW0 - twoSqrtAAlpha);
                a0 = A + 1.0 - (A - 1.0) * cosW0 + twoSqrtAAlpha;
                a1 = 2.0 * (A - 1.0 - (A + 1.0) * cosW0);
                a2 = A + 1.0 - (A - 1.0) * cosW0 - twoSqrtAAlpha;
                break;
            }
        }

        BiquadCoefficients c;
        c.b0 = b0 / a0;
        c.b1 = b1 / a0;
        c.b2 = b2 / a0;
        c.a1 = a1 / a0;
        c.a2 = a2 / a0;
        return c;
    }

    double evaluateBiquadAnalyticMagnitudeDb (const BiquadCoefficients& coeffs,
                                              double freqHz,
                                              double sampleRate)
    {
        const double w = (2.0 * 3.14159265358979323846 * freqHz) / sampleRate;
        const double cos1 = std::cos (w), sin1 = std::sin (w);
        const double cos2 = std::cos (2.0 * w), sin2 = std::sin (2.0 * w);

        const double numReal = coeffs.b0 + coeffs.b1 * cos1 + coeffs.b2 * cos2;
        const double numImag = -(coeffs.b1 * sin1 + coeffs.b2 * sin2);
        const double denReal = 1.0 + coeffs.a1 * cos1 + coeffs.a2 * cos2;
        const double denImag = -(coeffs.a1 * sin1 + coeffs.a2 * sin2);

        const double numMagSq = numReal * numReal + numImag * numImag;
        const double denMagSq = denReal * denReal + denImag * denImag;
        const double mag = std::sqrt (numMagSq / std::max (1e-24, denMagSq));
        return linearToDb (mag);
    }
}
