#include "selfsynth/analysis/similarity.hpp"

#include "selfsynth/analysis/features.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace selfsynth::analysis {
namespace {

constexpr std::size_t vocabulary =
    static_cast<std::size_t>(chroma_bins) * static_cast<std::size_t>(quality_count) + 1U;

auto token_of(const music::Chord &chord) noexcept -> std::size_t {
    const auto root = static_cast<std::size_t>(
        ((static_cast<int>(chord.root()) % chroma_bins) + chroma_bins) % chroma_bins);
    const auto quality = static_cast<std::size_t>(
        std::clamp(static_cast<int>(chord.quality()), 0, quality_count - 1));
    return root * static_cast<std::size_t>(quality_count) + quality;
}

auto bigram_histogram(std::span<const music::ChordEvent> events) -> std::vector<double> {
    std::vector<double> histogram(vocabulary * vocabulary, 0.0);
    if (events.empty()) {
        return histogram;
    }
    auto previous = token_of(events.front().chord);
    for (std::size_t index = 0; index < events.size(); ++index) {
        const auto current = token_of(events[index].chord);
        auto &slot = histogram[previous * vocabulary + current];
        slot += 1.0;
        previous = current;
    }
    return histogram;
}

auto cosine(const std::vector<double> &first, const std::vector<double> &second) -> double {
    double dot = 0.0;
    double first_norm = 0.0;
    double second_norm = 0.0;
    const auto count = std::min(first.size(), second.size());
    for (std::size_t index = 0; index < count; ++index) {
        dot += first[index] * second[index];
        first_norm += first[index] * first[index];
        second_norm += second[index] * second[index];
    }
    if (!(first_norm > 0.0) || !(second_norm > 0.0)) {
        return 0.0;
    }
    return std::clamp(dot / std::sqrt(first_norm * second_norm), 0.0, 1.0);
}

} // namespace

auto longest_common_chord_run(const music::Progression &candidate,
                              const music::Progression &source) -> std::size_t {
    const auto left = candidate.events();
    const auto right = source.events();
    if (left.empty() || right.empty()) {
        return 0;
    }

    std::vector<std::size_t> previous(right.size() + 1U, 0);
    std::vector<std::size_t> current(right.size() + 1U, 0);
    std::size_t best = 0;

    for (std::size_t i = 1; i <= left.size(); ++i) {
        std::fill(current.begin(), current.end(), 0);
        for (std::size_t j = 1; j <= right.size(); ++j) {
            if (token_of(left[i - 1U].chord) == token_of(right[j - 1U].chord)) {
                current[j] = previous[j - 1U] + 1U;
                best = std::max(best, current[j]);
            }
        }
        std::swap(previous, current);
    }
    return best;
}

auto compare_progressions(const music::Progression &candidate,
                          const music::Progression &source) -> SimilarityReport {
    SimilarityReport report;
    const auto candidate_events = candidate.events();
    if (candidate_events.empty() || source.events().empty()) {
        return report;
    }

    report.longest_run = static_cast<double>(longest_common_chord_run(candidate, source)) /
                         static_cast<double>(candidate_events.size());
    report.chord_cosine =
        cosine(bigram_histogram(candidate_events), bigram_histogram(source.events()));
    report.risk = unit(0.7 * report.longest_run + 0.3 * report.chord_cosine);
    return report;
}

} // namespace selfsynth::analysis
