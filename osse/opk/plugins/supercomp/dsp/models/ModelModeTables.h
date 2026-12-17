#pragma once

#include "../dynamics/CompressorTypes.h"

#include <array>

namespace supercomp::dsp {

// Single source of truth for the per-model mode/secondary option slots.
// The plugin parameter layer and the DSP tests both read this table, so the
// WebView index, the APVTS choice and the DSP token can never drift apart.
//
// cosmetic  : the option only changes meter/display behavior, not audio.
// knownDead : documented gap; the option currently has no DSP effect. The
//             coverage test asserts it stays dead until the owning fix lands,
//             then fails so the entry is removed.
struct ModelControlOption {
    const char* token = "";
    bool cosmetic = false;
    const char* knownDead = nullptr;
    float testFreqHz = 1000.0f; // coverage-test excitation; low for HP-SC style controls
};

struct ModelControlSet {
    std::array<ModelControlOption, 8> mode{};
    std::array<ModelControlOption, 8> secondary{};
};

[[nodiscard]] const ModelControlSet& modelControls(ModelId id) noexcept;
[[nodiscard]] int modeOptionCount(ModelId id) noexcept;
[[nodiscard]] int secondaryOptionCount(ModelId id) noexcept;

} // namespace supercomp::dsp
