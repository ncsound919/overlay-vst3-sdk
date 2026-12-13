#pragma once

#include "selfsynth/music/progression.hpp"

#include <cstddef>

namespace selfsynth::analysis {

/// Result of the "features in, nothing recognizable out" check.
struct SimilarityReport {
    /// Cosine similarity of chord bigram histograms, 0..1.
    double chord_cosine{0.0};
    /// Longest identical chord run as a fraction of the candidate length, 0..1.
    double longest_run{0.0};
    /// Combined risk, 0..1.
    double risk{0.0};

    /// The threshold below which an output is considered non-reproducing.
    static constexpr double identifiable_threshold = 0.6;

    [[nodiscard]] auto identifiable() const noexcept -> bool {
        return risk >= identifiable_threshold;
    }

    friend auto operator==(const SimilarityReport &,
                           const SimilarityReport &) noexcept -> bool = default;
};

/// Compares a generated progression against a reference progression. The check
/// looks for recognisable chord material only — never audio — and is used by the
/// acceptance tests and by dev-mode inspection.
[[nodiscard]] auto compare_progressions(const music::Progression &candidate,
                                        const music::Progression &source) -> SimilarityReport;

/// Longest identical chord run, in events (not bars).
[[nodiscard]] auto longest_common_chord_run(const music::Progression &candidate,
                                            const music::Progression &source) -> std::size_t;

} // namespace selfsynth::analysis
