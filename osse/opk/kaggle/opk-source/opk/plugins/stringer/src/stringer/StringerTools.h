#pragma once

#include "StringerCompat.h"
#include <algorithm>
#include <cmath>

namespace forme::tools {

// String instrument helpers for waveguide/plucked-string modeling.

inline float pluckPositionCombGain(float position01, int harmonic) noexcept {
    position01 = juce::jlimit(0.02f, 0.98f, position01);
    harmonic = std::max(1, harmonic);
    return std::abs(std::sin(juce::MathConstants<float>::pi * static_cast<float>(harmonic) * position01));
}

inline float stringDampingFromBrightness(float brightnessNorm, float dampingBase) noexcept {
    brightnessNorm = juce::jlimit(0.0f, 1.0f, brightnessNorm);
    dampingBase = juce::jlimit(0.0f, 1.0f, dampingBase);
    return juce::jlimit(0.001f, 0.999f, dampingBase + (1.0f - brightnessNorm) * 0.25f);
}

inline float pickupToneCutoffHz(float toneNorm, float baseHz = 2500.0f) noexcept {
    toneNorm = juce::jlimit(0.0f, 1.0f, toneNorm);
    return juce::jlimit(200.0f, 20000.0f, 400.0f + toneNorm * (baseHz + 8000.0f));
}

inline float bodyResonanceGainDb(float bodyNorm) noexcept {
    bodyNorm = juce::jlimit(0.0f, 1.0f, bodyNorm);
    return 0.0f + 9.0f * bodyNorm;
}

inline float fretStiffnessScale(int fret, int maxFrets = 24) noexcept {
    fret = juce::jlimit(0, maxFrets, fret);
    return 1.0f + 0.0025f * static_cast<float>(fret);
}

inline float pickHardnessToExciter(float hardnessNorm) noexcept {
    hardnessNorm = juce::jlimit(0.0f, 1.0f, hardnessNorm);
    return 0.15f + 0.85f * hardnessNorm * hardnessNorm;
}

} // namespace forme::tools
