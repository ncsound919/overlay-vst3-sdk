#pragma once

#include "selfsynth/music/chord.hpp"

#include <cstdint>
#include <vector>

namespace selfsynth::generator {

/// Pack-level aspects that shape a progression (PLATFORM.md §4 item 3). Seeds,
/// bar counts and harmonic vocabulary live here; per-session feedback does not.
struct Preset {
    /// Target progression length in bars.
    int bars{8};
    /// Bars between phrase boundaries, used for cadence planning.
    int phrase_bars{4};
    /// Model attempts before the deterministic fallback generator takes over.
    std::uint32_t max_attempts{4};
    /// Allowed chord qualities. Empty means the platform's default palette.
    std::vector<music::ChordQuality> qualities{};

    friend auto operator==(const Preset &, const Preset &) noexcept -> bool = default;
};

/// Genre-neutral palette: triads, sevenths, sixths, ninths and suspensions.
/// Packs narrow or widen it; augmented and altered extensions are excluded
/// because they need pack-specific context to sound intentional.
[[nodiscard]] auto default_qualities() -> std::vector<music::ChordQuality>;

/// Clamps untrusted preset values into ranges the generator can honour.
[[nodiscard]] auto sanitised(const Preset &preset) -> Preset;

} // namespace selfsynth::generator
