#pragma once

#include <algorithm>
#include <cmath>

namespace overlay80::combinator {

struct MorphWeights
{
    float a = 0.25f;
    float b = 0.25f;
    float c = 0.25f;
    float d = 0.25f;
};

inline float clamp01 (float v) { return std::clamp (v, 0.0f, 1.0f); }

// Canonical morph law for JUCE DSP.
// UI shows corners: A(top-left), B(top-right), C(bottom-left), D(bottom-right).
// X: 0 => left (A/C), 100 => right (B/D)
// Y: 0 => top (A/B),  100 => bottom (C/D)
// True bilinear blend keeps behavior predictable and testable.
inline MorphWeights computeMorphWeightsBilinear (float morphX0to100, float morphY0to100)
{
    const float x = clamp01 (morphX0to100 / 100.0f);
    const float y = clamp01 (morphY0to100 / 100.0f);

    return {
        (1.0f - x) * (1.0f - y), // A
        x * (1.0f - y),          // B
        (1.0f - x) * y,          // C
        x * y                    // D
    };
}

// Optional biased variant (closer to the web demo feel): keeps some presence.
inline MorphWeights computeMorphWeightsBiased (float morphX0to100, float morphY0to100)
{
    const float x = clamp01 (morphX0to100 / 100.0f);
    const float y = clamp01 (morphY0to100 / 100.0f);
    const auto w = MorphWeights {
        (1.0f - x * 0.45f) * (1.0f - y * 0.45f),
        (0.55f + x * 0.45f) * (1.0f - y * 0.45f),
        (1.0f - x * 0.45f) * (0.55f + y * 0.45f),
        (0.55f + x * 0.45f) * (0.55f + y * 0.45f)
    };
    return w;
}

inline float levelToLinearGain (float level0to100)
{
    // Matches the UI's fader law (0 => -inf, 78 => 0dB, 100 => +6dB approx).
    const float level = std::clamp (level0to100, 0.0f, 100.0f);
    if (level <= 0.5f)
        return 0.0f;

    const float db = (level >= 78.0f)
        ? ((level - 78.0f) / 22.0f) * 6.0f
        : -48.0f * std::pow (1.0f - (level / 78.0f), 1.45f);

    return std::pow (10.0f, db / 20.0f);
}

inline float panToLeftGain (float pan0to100)
{
    // 0 = hard left, 50 = center, 100 = hard right. Equal-power.
    const float p = clamp01 (pan0to100 / 100.0f);
    return std::cos (p * juce::MathConstants<float>::halfPi);
}

inline float panToRightGain (float pan0to100)
{
    const float p = clamp01 (pan0to100 / 100.0f);
    return std::sin (p * juce::MathConstants<float>::halfPi);
}

inline int masterTransposeSemitones (float masterTranspose0to100)
{
    // UI: 50 = 0st, range -24..+24
    return (int) std::round (((std::clamp (masterTranspose0to100, 0.0f, 100.0f) - 50.0f) / 50.0f) * 24.0f);
}

inline float masterPitchCents (float masterPitch0to100)
{
    // UI: 50 = 0 cents, range -100..+100
    return ((std::clamp (masterPitch0to100, 0.0f, 100.0f) - 50.0f) * 2.0f);
}

} // namespace overlay80::combinator
