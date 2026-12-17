#pragma once

#include "smokin/music/progression.hpp"

namespace smokin::harmony {

/// Taste heuristic for a generated progression. Higher is better.
struct CoherenceReport {
    double score = 0.0;      // 0..1 weighted total
    double diversity = 0.0;  // distinct roots vs length
    double motion = 0.0;     // share of idiomatic root motions
    double cadence = 0.0;    // does the phrase land?
    double repetition = 0.0; // penalises long identical runs
};

[[nodiscard]] auto analyseCoherence(const music::Progression &progression) -> CoherenceReport;

[[nodiscard]] auto coherenceScore(const music::Progression &progression) -> double;

} // namespace smokin::harmony
