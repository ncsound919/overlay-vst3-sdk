#pragma once

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

inline constexpr float kMinDb = -100.0f;
inline constexpr float kMinLinear = 1.0e-5f;

[[nodiscard]] inline float dbToLinear(float db) noexcept {
    return std::pow(10.0f, db / 20.0f);
}

[[nodiscard]] inline float linearToDb(float linear) noexcept {
    return 20.0f * std::log10(std::max(linear, kMinLinear));
}

[[nodiscard]] inline float clampDb(float db, float lo = kMinDb, float hi = 24.0f) noexcept {
    return std::clamp(db, lo, hi);
}

} // namespace supercomp::dsp
