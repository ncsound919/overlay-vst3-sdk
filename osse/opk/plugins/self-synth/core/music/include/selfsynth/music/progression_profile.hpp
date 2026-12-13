#pragma once

#include "selfsynth/music/progression.hpp"

#include <array>
#include <string>

namespace selfsynth::music {

/// Relative harmonic fingerprint. Root motion, scale-degree and quality-family
/// histograms are transposition-invariant; the Roman-numeral string is kept for
/// inspection and the scalar fields make gross shape differences visible.
struct ProgressionProfile {
    int events{0};
    int bars{0};
    int distinct_roots{0};
    int chromatic_roots{0};
    int repeated_roots{0};
    int cadence_strength{0};
    std::array<int, 12> root_motion_histogram{};
    std::array<int, 8> degree_histogram{};
    std::array<int, 6> quality_family{};
    std::string roman_fingerprint{};

    friend auto operator==(const ProgressionProfile &,
                           const ProgressionProfile &) noexcept -> bool = default;
};

[[nodiscard]] auto profile_progression(const Progression &progression) -> ProgressionProfile;

/// Weighted L1 distance over the relative features. Identical or transposed
/// progressions score 0; different harmonic shapes score above it.
[[nodiscard]] auto progression_distance(const ProgressionProfile &from,
                                        const ProgressionProfile &to) noexcept -> int;

[[nodiscard]] auto progression_distance(const Progression &from, const Progression &to) -> int;

/// A convenience predicate for callers filtering near-duplicate candidates.
[[nodiscard]] auto is_distinct(const Progression &from, const Progression &to,
                               int threshold = 1) -> bool;

} // namespace selfsynth::music
