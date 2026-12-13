#pragma once

#include "CalibrationProfile.h"

#include <array>
#include <cstdint>
#include <string_view>

namespace supercomp::dsp {

// Formalized calibration keys for T2 device blocks and color stages.
// Keys live in CalibrationProfile maps: hiddenTrims, detector, gainElement, color.
struct CalibrationKey {
    std::string_view map;   // "hiddenTrims" | "detector" | "gainElement" | "color"
    std::string_view key;
    float defaultValue;
    float minValue;
    float maxValue;
    std::string_view unit;  // descriptive (ms, dB, ohm, ratio, etc.)
    std::string_view note;
};

class CalibrationSchema {
public:
    static const std::array<CalibrationKey, 74>& keys() noexcept;

    // Fill missing keys with defaults (does not overwrite existing keys).
    static void applyDefaults(CalibrationProfile& profile);

    // Clamp existing known keys to schema ranges. Returns number of clamped/invalid keys fixed.
    static int clampToSchema(CalibrationProfile& profile);

    // Validate required profile fields and key ranges. Returns false if invalid; outError receives summary.
    static bool validate(const CalibrationProfile& profile, std::string& outError);

    [[nodiscard]] static float defaultFor(std::string_view map, std::string_view key, float fallback = 0.0f) noexcept;
};

} // namespace supercomp::dsp

