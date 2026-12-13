#pragma once

#include <cstdint>
#include <string_view>

namespace synth_foundation {

enum class ParamKind : uint8_t {
    Continuous = 0,
    Bool,
    Choice,
    Int,
};

struct ParamMeta {
    std::string_view id;          // stable, never repurposed
    std::string_view label;
    std::string_view unit;
    ParamKind kind = ParamKind::Continuous;
    float min = 0.0f;
    float max = 1.0f;
    float defaultValue = 0.0f;
    float skew = 1.0f;            // 1 = linear
    float smoothMs = 20.0f;       // 0 = no smoothing
    bool automatable = true;
    bool modulatable = true;
};

constexpr float clampToMeta(const ParamMeta& m, float v) noexcept {
    return v < m.min ? m.min : (v > m.max ? m.max : v);
}

constexpr float normalizeMeta(const ParamMeta& m, float v) noexcept {
    const float clamped = clampToMeta(m, v);
    const float range = m.max - m.min;
    return range <= 0.0f ? 0.0f : (clamped - m.min) / range;
}

} // namespace synth_foundation
