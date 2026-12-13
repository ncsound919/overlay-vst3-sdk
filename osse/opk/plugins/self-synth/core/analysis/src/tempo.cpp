#include "selfsynth/analysis/analyzer.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace selfsynth::analysis {
namespace {

constexpr std::size_t onset_frame = 1024;
constexpr std::size_t onset_hop = 256;

auto interpolate(const std::vector<double> &values, double position) -> double {
    if (values.empty() || position < 0.0) {
        return 0.0;
    }
    const auto lower = static_cast<std::size_t>(std::floor(position));
    const auto upper = lower + 1U;
    if (lower >= values.size()) {
        return 0.0;
    }
    const auto fraction = position - static_cast<double>(lower);
    const auto high = upper < values.size() ? values[upper] : 0.0;
    return values[lower] * (1.0 - fraction) + high * fraction;
}

auto onset_envelope(std::span<const float> mono) -> std::vector<double> {
    if (mono.size() < onset_frame) {
        return {};
    }

    const auto frames = (mono.size() - onset_frame) / onset_hop + 1U;
    std::vector<double> energy(frames, 0.0);
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const auto start = frame * onset_hop;
        double sum = 0.0;
        for (std::size_t index = 0; index < onset_frame; ++index) {
            const auto sample = static_cast<double>(mono[start + index]);
            sum += sample * sample;
        }
        energy[frame] = sum;
    }

    std::vector<double> flux(frames, 0.0);
    auto peak = 0.0;
    for (std::size_t frame = 1; frame < frames; ++frame) {
        flux[frame] = std::max(0.0, energy[frame] - energy[frame - 1U]);
        peak = std::max(peak, flux[frame]);
    }
    if (peak > 0.0) {
        for (auto &value : flux) {
            value /= peak;
        }
    }
    return flux;
}

} // namespace

auto estimate_tempo(std::span<const float> mono, double sample_rate) -> TempoEstimate {
    TempoEstimate estimate{};
    if (!(sample_rate > 0.0) || mono.size() < onset_frame * 2U) {
        return estimate;
    }

    const auto flux = onset_envelope(mono);
    if (flux.size() < 8U) {
        return estimate;
    }

    const auto hop_seconds = static_cast<double>(onset_hop) / sample_rate;
    const auto duration = static_cast<double>(mono.size()) / sample_rate;

    double best_score = -1.0;
    double best_bpm = 0.0;
    double score_sum = 0.0;
    int score_count = 0;

    for (auto bpm = 50.0; bpm <= 200.0; bpm += 0.25) {
        const auto lag = (60.0 / bpm) / hop_seconds;
        // Weight the one-beat lag and the two-beat lag together: a pure
        // autocorrelation peak at half the tempo must not win.
        const auto score = interpolate(flux, lag) + 0.5 * interpolate(flux, 2.0 * lag) -
                           0.25 * interpolate(flux, lag * 0.5);
        score_sum += score;
        ++score_count;
        if (score > best_score) {
            best_score = score;
            best_bpm = bpm;
        }
    }

    const auto mean_score = score_count > 0 ? score_sum / static_cast<double>(score_count) : 0.0;
    estimate.bpm = best_bpm;
    estimate.confidence = unit((best_score - mean_score) * 8.0);

    double flux_sum = 0.0;
    for (const auto value : flux) {
        flux_sum += value;
    }
    const auto mean_flux = flux_sum / static_cast<double>(flux.size());
    estimate.beat_strength = unit(mean_flux * 4.0);

    // Onsets: local maxima clearly above the mean.
    std::vector<std::size_t> onsets;
    for (std::size_t frame = 1; frame + 1U < flux.size(); ++frame) {
        if (flux[frame] > mean_flux * 1.5 && flux[frame] >= flux[frame - 1U] &&
            flux[frame] > flux[frame + 1U]) {
            onsets.push_back(frame);
        }
    }
    estimate.onset_density = duration > 0.0 ? static_cast<double>(onsets.size()) / duration : 0.0;

    if (onsets.size() >= 3U) {
        std::vector<double> intervals;
        intervals.reserve(onsets.size() - 1U);
        for (std::size_t index = 1; index < onsets.size(); ++index) {
            const auto difference =
                static_cast<double>(onsets[index] - onsets[index - 1U]) * hop_seconds;
            if (difference > 0.02) {
                intervals.push_back(difference);
            }
        }

        double swing_sum = 0.0;
        int swing_count = 0;
        for (std::size_t index = 0; index + 1U < intervals.size(); ++index) {
            const auto first = intervals[index];
            const auto second = intervals[index + 1U];
            const auto short_interval = std::min(first, second);
            const auto long_interval = std::max(first, second);
            const auto ratio = short_interval / long_interval;
            // Only clearly uneven neighbour pairs carry groove information.
            if (ratio > 0.3 && ratio < 0.97) {
                swing_sum += 1.0 / (1.0 + ratio);
                ++swing_count;
            }
        }
        if (swing_count > 0) {
            estimate.swing = std::clamp(swing_sum / static_cast<double>(swing_count), 0.5, 0.75);
        }
    }

    return estimate;
}

} // namespace selfsynth::analysis
