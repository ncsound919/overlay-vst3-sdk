#include "selfsynth/analysis/analyzer.hpp"

#include "selfsynth/music/chord.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace selfsynth::analysis {
namespace {

// Krumhansl-Kessler key profiles: perceived stability of each scale degree.
constexpr std::array<double, chroma_bins> major_profile{6.35, 2.23, 3.48, 2.33, 4.38, 4.09,
                                                        2.52, 5.19, 2.39, 3.66, 2.29, 2.88};
constexpr std::array<double, chroma_bins> minor_profile{6.33, 2.68, 3.52, 5.38, 2.60, 3.53,
                                                        2.54, 4.75, 3.98, 2.69, 3.34, 3.17};

auto pearson(const ChromaVector &chroma, const std::array<double, chroma_bins> &profile,
             int rotation) -> double {
    double chroma_mean = 0.0;
    double profile_mean = 0.0;
    for (int index = 0; index < chroma_bins; ++index) {
        chroma_mean += chroma[static_cast<std::size_t>((rotation + index) % chroma_bins)];
        profile_mean += profile[static_cast<std::size_t>(index)];
    }
    chroma_mean /= static_cast<double>(chroma_bins);
    profile_mean /= static_cast<double>(chroma_bins);

    double covariance = 0.0;
    double chroma_variance = 0.0;
    double profile_variance = 0.0;
    for (int index = 0; index < chroma_bins; ++index) {
        const auto x =
            chroma[static_cast<std::size_t>((rotation + index) % chroma_bins)] - chroma_mean;
        const auto y = profile[static_cast<std::size_t>(index)] - profile_mean;
        covariance += x * y;
        chroma_variance += x * x;
        profile_variance += y * y;
    }
    if (!(chroma_variance > 0.0) || !(profile_variance > 0.0)) {
        return -2.0;
    }
    return covariance / std::sqrt(chroma_variance * profile_variance);
}

} // namespace

auto estimate_key(const ChromaVector &chroma) -> KeyEstimate {
    const auto total = std::accumulate(chroma.begin(), chroma.end(), 0.0);
    if (!(total > 0.0)) {
        return KeyEstimate{};
    }

    KeyEstimate best{};
    double best_score = -2.0;
    double runner_up = -2.0;

    for (const auto minor : {false, true}) {
        const auto &profile = minor ? minor_profile : major_profile;
        for (int tonic = 0; tonic < chroma_bins; ++tonic) {
            const auto score = pearson(chroma, profile, tonic);
            if (score > best_score) {
                runner_up = best_score;
                best_score = score;
                best.tonic = tonic;
                best.minor = minor;
            } else if (score > runner_up) {
                runner_up = score;
            }
        }
    }

    const auto margin = best_score - std::max(runner_up, -1.0);
    best.confidence = unit(margin * 2.0);
    return best;
}

auto estimate_chord(const ChromaVector &chroma) -> ChordEstimate {
    const auto total = std::accumulate(chroma.begin(), chroma.end(), 0.0);
    if (!(total > 0.0)) {
        return ChordEstimate{};
    }

    ChordEstimate best{};
    double best_score = -1.0;
    double runner_up = -1.0;

    for (int root = 0; root < chroma_bins; ++root) {
        for (int quality = 0; quality < quality_count; ++quality) {
            const auto intervals =
                music::chord_intervals(static_cast<music::ChordQuality>(quality));
            std::array<bool, chroma_bins> tones{};
            for (const auto interval : intervals) {
                const auto pitch_class =
                    ((root + interval) % chroma_bins + chroma_bins) % chroma_bins;
                tones[static_cast<std::size_t>(pitch_class)] = true;
            }

            double inside = 0.0;
            int tone_count = 0;
            for (int pitch_class = 0; pitch_class < chroma_bins; ++pitch_class) {
                if (tones[static_cast<std::size_t>(pitch_class)]) {
                    inside += chroma[static_cast<std::size_t>(pitch_class)];
                    ++tone_count;
                }
            }
            if (tone_count == 0) {
                continue;
            }

            // Fraction of energy explained by the chord, minus a small penalty
            // for templates that cover most of the chroma (which would
            // otherwise let every extension win on a uniform spectrum).
            const auto coverage =
                static_cast<double>(tone_count) / static_cast<double>(chroma_bins);
            const auto score = inside / total - 0.15 * coverage;

            if (score > best_score) {
                runner_up = best_score;
                best_score = score;
                best.root = root;
                best.quality = quality;
            } else if (score > runner_up) {
                runner_up = score;
            }
        }
    }

    best.confidence = unit((best_score - std::max(runner_up, 0.0)) * 4.0);
    return best;
}

} // namespace selfsynth::analysis
