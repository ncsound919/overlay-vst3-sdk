#pragma once

#include "synth_foundation/SynthFoundation.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace selfsynth::engine::tools {

// Self-Synth specific helpers - generative/session-aware synth controls.

inline float styleBrightnessToCutoffHz(float brightness01, float baseHz = 1200.0f) noexcept {
    brightness01 = std::clamp(brightness01, 0.0f, 1.0f);
    return std::clamp(baseHz * std::pow(2.0f, -2.0f + 4.5f * brightness01), 40.0f, 20000.0f);
}

inline float styleWidthToStereoSpread(float width01) noexcept {
    width01 = std::clamp(width01, 0.0f, 1.0f);
    return std::clamp(width01 * 1.5f, 0.0f, 2.0f);
}

inline float characterToDrive(float character01) noexcept {
    character01 = std::clamp(character01, 0.0f, 1.0f);
    return 1.0f + character01 * character01 * 3.5f;
}

inline float macroCurve(float value01, float curve) noexcept {
    value01 = std::clamp(value01, 0.0f, 1.0f);
    if (curve <= 0.0f) return value01;
    // curve > 0 gives exponential-ish response
    const float k = 1.0f + curve * 4.0f;
    return std::pow(value01, k);
}

inline float safeVoiceGain(int activeVoices, int maxVoices) noexcept {
    activeVoices = std::max(1, activeVoices);
    maxVoices = std::max(1, maxVoices);
    const float n = static_cast<float>(std::min(activeVoices, maxVoices));
    return 1.0f / std::sqrt(n);
}

inline float sessionTempoScaleBpm(float bpm) noexcept {
    bpm = std::clamp(bpm, 20.0f, 300.0f);
    return bpm / 120.0f;
}

} // namespace selfsynth::engine::tools
