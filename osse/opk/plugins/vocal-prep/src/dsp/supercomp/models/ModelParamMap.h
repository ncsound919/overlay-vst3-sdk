#pragma once

#include "../dynamics/CompressorTypes.h"

#include <array>
#include <cstdint>

namespace supercomp::dsp {

// Baseline param visibility/remap metadata for model parity.
// UI/plugin layers can use this to hide irrelevant controls and remap generic
// parameter ranges to model-native ranges.
enum class ParamId : uint8_t {
    InputGain,
    Threshold,
    Ratio,
    Attack,
    Release,
    Knee,
    OutputGain,
    Saturation,
    SaturationMode,
    Mix,
    AutoGain,
    Bypass,
    ModeSwitch,
    SecondarySwitch,
    Count
};

struct ParamVisibility {
    bool inputGain = true;
    bool threshold = true;
    bool ratio = true;
    bool attack = true;
    bool release = true;
    bool knee = true;
    bool outputGain = true;
    bool saturation = true;
    bool saturationMode = true;
    bool mix = true;
    bool autoGain = true;
    bool bypass = true;
    bool modeSwitch = false;
    bool secondarySwitch = false;
};

struct ParamRange {
    float min = 0.0f;
    float max = 1.0f;
    float defaultValue = 0.0f;
};

// Remap a normalized [0,1] value into a physical range.
[[nodiscard]] inline float remapNormalized(float n01, const ParamRange& r) noexcept {
    const float t = n01 < 0.0f ? 0.0f : (n01 > 1.0f ? 1.0f : n01);
    return r.min + t * (r.max - r.min);
}

// Remap a physical value back to normalized [0,1].
[[nodiscard]] inline float normalizeValue(float v, const ParamRange& r) noexcept {
    const float denom = r.max - r.min;
    if (denom == 0.0f) return 0.0f;
    const float t = (v - r.min) / denom;
    return t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
}

[[nodiscard]] inline ParamVisibility visibilityForModel(ModelId id) noexcept {
    ParamVisibility v{};
    switch (id) {
        case ModelId::Ua1176:
            v.knee = false; v.modeSwitch = true; v.secondarySwitch = true; break; // ratio/all-buttons
        case ModelId::La2a:
            v.threshold = false; v.ratio = false; v.attack = false; v.release = false; v.knee = false;
            v.modeSwitch = true; break; // limit/compress
        case ModelId::La3a:
            v.threshold = false; v.ratio = false; v.attack = false; v.release = false; v.knee = false;
            v.modeSwitch = true; break;
        case ModelId::Cl1b:
            v.ratio = false; v.knee = false; v.modeSwitch = true; v.secondarySwitch = true; break;
        case ModelId::Fairchild670:
            v.ratio = false; v.attack = false; v.release = false; v.knee = false;
            v.modeSwitch = true; v.secondarySwitch = true; break;
        case ModelId::ManleyVariMu:
            v.ratio = false; v.knee = false; v.modeSwitch = true; break;
        case ModelId::SslGBus:
            v.knee = false; v.modeSwitch = true; v.secondarySwitch = true; break; // auto-release/fade
        case ModelId::Dbx160:
            v.attack = false; v.release = false; v.knee = false; v.modeSwitch = true; break; // OverEasy
        case ModelId::Api2500:
            v.knee = false; v.modeSwitch = true; v.secondarySwitch = true; break; // thrust/tone
        case ModelId::Neve33609:
            v.knee = false; v.modeSwitch = true; v.secondarySwitch = true; break; // limiter/recovery
        default: break;
    }
    return v;
}

[[nodiscard]] inline ParamRange rangeForParam(ModelId /*id*/, ParamId p) noexcept {
    switch (p) {
        case ParamId::InputGain:   return {-24.0f, 24.0f, 0.0f};
        case ParamId::Threshold:   return {-60.0f, 0.0f, -18.0f};
        case ParamId::Ratio:       return {1.0f, 20.0f, 4.0f};
        case ParamId::Attack:      return {0.1f, 200.0f, 10.0f};
        case ParamId::Release:     return {10.0f, 2000.0f, 100.0f};
        case ParamId::Knee:        return {0.0f, 24.0f, 6.0f};
        case ParamId::OutputGain:  return {-24.0f, 24.0f, 0.0f};
        case ParamId::Saturation:  return {0.0f, 100.0f, 0.0f};
        case ParamId::Mix:         return {0.0f, 100.0f, 100.0f};
        default:                   return {0.0f, 1.0f, 0.0f};
    }
}

} // namespace supercomp::dsp