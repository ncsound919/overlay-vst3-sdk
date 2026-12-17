#pragma once
#include "../Compat.h"
#include <cmath>

namespace overlay80::stringmodel {

// Band-limited pulse oscillator using PolyBLEP correction. Used as the
// divide-down-style tone source for the Solina ensemble mode.
class PolyBlepOscillator
{
public:
    void prepare (double newSampleRate) noexcept
    {
        sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
    }

    void reset (double phase01 = 0.0) noexcept
    {
        phase = phase01 - std::floor (phase01);
    }

    void setFrequency (float hz) noexcept
    {
        increment = (float) juce::jlimit (0.0, sampleRate * 0.45, (double) hz) / (float) sampleRate;
    }

    void setPulseWidth (float pw) noexcept
    {
        width = juce::jlimit (0.05f, 0.95f, pw);
    }

    // sawMix morphs the pulse (0) toward a band-limited sawtooth (1), matching
    // the pointy sawtooth shaped by the original register gates.
    float getNextSample (float sawMix = 0.0f) noexcept
    {
        const float t = (float) phase;
        float value = t < width ? 1.0f : -1.0f;

        // Rising edge at phase 0, falling edge at phase = width.
        value += polyBlep (t, increment);

        float falling = t - width;
        if (falling < 0.0f)
            falling += 1.0f;
        value -= polyBlep (falling, increment);

        if (sawMix > 0.0f)
        {
            const float saw = 2.0f * t - 1.0f - polyBlep (t, increment);
            value += juce::jlimit (0.0f, 1.0f, sawMix) * (saw - value);
        }

        phase += (double) increment;
        if (phase >= 1.0)
            phase -= 1.0;

        return value;
    }

private:
    static float polyBlep (float t, float dt) noexcept
    {
        if (dt <= 0.0f)
            return 0.0f;

        if (t < dt)
        {
            t /= dt;
            return t + t - t * t - 1.0f;
        }

        if (t > 1.0f - dt)
        {
            t = (t - 1.0f) / dt;
            return t * t + t + t + 1.0f;
        }

        return 0.0f;
    }

    double sampleRate = 48000.0;
    double phase = 0.0;
    float increment = 0.0f;
    float width = 0.5f;
};

} // namespace overlay80::stringmodel
