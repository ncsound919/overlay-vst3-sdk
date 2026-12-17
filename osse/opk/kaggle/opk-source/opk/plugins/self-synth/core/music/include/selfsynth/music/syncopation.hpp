#pragma once

#include "selfsynth/music/arrangement.hpp"

#include <span>

namespace selfsynth::music {

/// Summary of a rhythm's metric tension. `index` is a Longuet-Higgins/Lee-style
/// weighted sum: a weak onset followed by a rest on a stronger position adds
/// the difference between the two metric weights. `normalised` maps that sum to
/// 0-100 using four points per onset as the practical ceiling.
struct SyncopationScore {
    int index{0};
    int normalised{0};
    int onsets{0};
    int offbeat_onsets{0};
    int anticipations{0};
    int suspensions{0};
};

/// Metric weight of a 16th-grid position. 0 is the downbeat (5), beats 2-4 are
/// 3-4, off-beat eighths are 2, and sixteenths are 1. Values wrap at the bar.
[[nodiscard]] auto metric_weight(int step) noexcept -> int;

/// Scores a set of unique onset positions. Duplicate positions count once.
[[nodiscard]] auto syncopation_index(std::span<const int> onset_steps) noexcept -> SyncopationScore;

/// Scores every note and drum onset in a built bar. This is an onset-based
/// measure; it does not model velocity, articulation or microtiming.
[[nodiscard]] auto bar_syncopation(const BarArrangement &bar) noexcept -> SyncopationScore;

} // namespace selfsynth::music
