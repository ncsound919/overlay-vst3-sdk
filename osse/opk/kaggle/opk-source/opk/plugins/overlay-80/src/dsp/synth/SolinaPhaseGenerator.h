#pragma once
#include "../Compat.h"
#include <cmath>

namespace overlay80::stringmodel {

// Circuit-level model of the Solina's 3-phase modulation generator, following
// JH. Haible's analysis of the Triple Chorus:
//
//   - a square-wave oscillator is heavily filtered into an approximated sine
//     ("0 deg" output)
//   - an inverting one-pole low-pass with DC gain 1.83 produces unity gain and
//     roughly 120 degrees of phase shift at the oscillator frequency
//     ("120 deg" output)
//   - a plain inverting adder derives "240 deg" = -(0 deg + 120 deg)
//
// The three outputs are nominally 120 degrees apart, but the circuit's shared
// filter and component tolerances make the balance imperfect - that
// imperfection is part of the Solina sound.
class SolinaPhaseGenerator
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate > 0.0 ? sampleRate : 48000.0;
        setRate (rateHz);
    }

    void setRate (double hz)
    {
        rateHz = juce::jlimit (0.01, 30.0, hz);

        // Sine shaper: two cascaded one-poles at 1.2x the oscillator rate.
        shaperCoeff = onePoleCoeff ((float) rateHz * 1.2f);

        // Phase network: unity gain at the oscillator rate with a DC gain of
        // 1.83 => corner at rate / sqrt(1.83^2 - 1).
        phaseCoeff = onePoleCoeff ((float) rateHz * 0.6528f);
    }

    void reset() noexcept
    {
        phase = 0.0;
        shaper1 = 0.0f;
        shaper2 = 0.0f;
        net120 = 0.0f;
    }

    void advance() noexcept
    {
        const float sq = phase < 0.5 ? 1.0f : -1.0f;

        shaper1 += shaperCoeff * (sq - shaper1);
        shaper2 += shaperCoeff * (shaper1 - shaper2);

        // Inverting one-pole: DC gain -1.83.
        net120 += phaseCoeff * (-1.83f * shaper2 - net120);

        phase += rateHz / sr;
        if (phase >= 1.0)
            phase -= 1.0;
    }

    // Normalised so the fundamental of the "0 deg" output is ~unity.
    float getPhase0() const noexcept { return shaper2 * 1.33f; }
    float getPhase120() const noexcept { return net120 * 1.33f; }
    float getPhase240() const noexcept { return -(getPhase0() + getPhase120()); }

private:
    float onePoleCoeff (float cutoffHz) const noexcept
    {
        return 1.0f - std::exp (-juce::MathConstants<float>::twoPi
                               * juce::jlimit (0.001f, 10.0f, cutoffHz) / (float) sr);
    }

    double sr = 48000.0;
    double rateHz = 0.6;
    double phase = 0.0;
    float shaperCoeff = 0.1f;
    float phaseCoeff = 0.1f;
    float shaper1 = 0.0f;
    float shaper2 = 0.0f;
    float net120 = 0.0f;
};

} // namespace overlay80::stringmodel
