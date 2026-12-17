#include "selfsynth/analysis/analyzer.hpp"

#include "selfsynth/analysis/spectrum.hpp"
#include "selfsynth/music/chord.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numeric>
#include <vector>

namespace selfsynth::analysis {
namespace {

constexpr std::size_t minimum_frames = 1024;
constexpr std::size_t envelope_frame = 2400; // 50 ms at 48 kHz
constexpr int maximum_segments = 64;

auto percentile(std::vector<double> values, double fraction) -> double {
    if (values.empty()) {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    const auto position = std::clamp(fraction, 0.0, 1.0) * static_cast<double>(values.size() - 1U);
    const auto lower = static_cast<std::size_t>(position);
    const auto upper = std::min(lower + 1U, values.size() - 1U);
    const auto blend = position - static_cast<double>(lower);
    return values[lower] * (1.0 - blend) + values[upper] * blend;
}

auto extension_of(int quality) -> double {
    switch (static_cast<music::ChordQuality>(quality)) {
    case music::ChordQuality::major:
    case music::ChordQuality::minor:
    case music::ChordQuality::diminished:
    case music::ChordQuality::augmented:
        return 0.0;
    case music::ChordQuality::sus2:
    case music::ChordQuality::sus4:
        return 0.5;
    case music::ChordQuality::major7:
    case music::ChordQuality::minor7:
    case music::ChordQuality::dominant7:
    case music::ChordQuality::minorMajor7:
    case music::ChordQuality::halfDiminished7:
    case music::ChordQuality::diminished7:
    case music::ChordQuality::major6:
    case music::ChordQuality::minor6:
        return 1.0;
    case music::ChordQuality::major9:
    case music::ChordQuality::minor9:
    case music::ChordQuality::dominant9:
    case music::ChordQuality::add9:
        return 2.0;
    case music::ChordQuality::minor11:
    case music::ChordQuality::dominant11:
        return 3.0;
    case music::ChordQuality::major13:
    case music::ChordQuality::dominant13:
        return 4.0;
    case music::ChordQuality::dominant7sus4:
        return 1.0;
    case music::ChordQuality::dominant7b9:
    case music::ChordQuality::dominant7sharp9:
    case music::ChordQuality::dominant7sharp11:
    case music::ChordQuality::dominant7sharp5:
    case music::ChordQuality::major7sharp11:
    case music::ChordQuality::minorMajor9:
        return 2.0;
    }
    return 0.0;
}

auto circular_distance(int first, int second) noexcept -> int {
    const auto difference = std::abs(first - second) % chroma_bins;
    return std::min(difference, chroma_bins - difference);
}

auto frame_rms(std::span<const float> mono, std::size_t frame) -> std::vector<double> {
    std::vector<double> levels;
    if (mono.size() < frame) {
        return levels;
    }
    const auto hop = frame / 2U;
    const auto count = (mono.size() - frame) / hop + 1U;
    levels.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        const auto start = index * hop;
        double energy = 0.0;
        for (std::size_t offset = 0; offset < frame; ++offset) {
            const auto sample = static_cast<double>(mono[start + offset]);
            energy += sample * sample;
        }
        levels.push_back(std::sqrt(energy / static_cast<double>(frame)));
    }
    return levels;
}

auto saturation_from_spectrum(const Spectrum &spectrum) -> double {
    // The fundamental is the lowest strong partial, not the loudest one: a
    // driven tone can have a third harmonic louder than its root, and taking
    // the global peak would then measure the wrong harmonic series.
    double peak = 0.0;
    for (std::size_t bin = 1; bin < spectrum.magnitude.size(); ++bin) {
        const auto frequency = spectrum.bin_hz(bin);
        if (frequency < 40.0 || frequency > 5000.0) {
            continue;
        }
        peak = std::max(peak, spectrum.magnitude[bin]);
    }
    if (!(peak > 0.0)) {
        return 0.0;
    }

    // Strongest local maximum below 1 kHz: the first bin over a threshold can
    // sit on the flank of the lobe, and extrapolating from a flank puts every
    // harmonic target several bins off.
    std::size_t fundamental_bin = 0;
    double fundamental_magnitude = 0.0;
    for (std::size_t bin = 2; bin + 1U < spectrum.magnitude.size(); ++bin) {
        const auto frequency = spectrum.bin_hz(bin);
        if (frequency < 40.0 || frequency > 1000.0) {
            continue;
        }
        if (spectrum.magnitude[bin] <= spectrum.magnitude[bin - 1U] ||
            spectrum.magnitude[bin] < spectrum.magnitude[bin + 1U] ||
            spectrum.magnitude[bin] < peak * 0.2) {
            continue;
        }
        if (spectrum.magnitude[bin] > fundamental_magnitude) {
            fundamental_magnitude = spectrum.magnitude[bin];
            fundamental_bin = bin;
        }
    }
    if (fundamental_bin == 0) {
        return 0.0;
    }

    // Interpolate the fundamental so the harmonic targets are not offset by a
    // fraction of a bin (which would miss every partial).
    const auto left = spectrum.magnitude[fundamental_bin - 1U];
    const auto centre = spectrum.magnitude[fundamental_bin];
    const auto right = spectrum.magnitude[fundamental_bin + 1U];
    const auto denominator = left - 2.0 * centre + right;
    const auto offset = denominator != 0.0 ? 0.5 * (left - right) / denominator : 0.0;
    const auto spacing = spectrum.bin_hz(1) - spectrum.bin_hz(0);
    const auto fundamental_hz = spectrum.bin_hz(fundamental_bin) + offset * spacing;
    if (!(fundamental_hz > 0.0)) {
        return 0.0;
    }

    double harmonics = 0.0;
    for (std::size_t harmonic = 2; harmonic <= 5; ++harmonic) {
        const auto target = fundamental_hz * static_cast<double>(harmonic);
        if (target >= spectrum.bin_hz(spectrum.magnitude.size() - 1U)) {
            break;
        }
        const auto approximate = target / spacing;
        const auto first = static_cast<std::size_t>(std::max(1.0, std::floor(approximate) - 1.0));
        const auto last = std::min(spectrum.magnitude.size() - 1U,
                                   static_cast<std::size_t>(std::floor(approximate) + 1.0));
        double best = 0.0;
        for (auto bin = first; bin <= last; ++bin) {
            best = std::max(best, spectrum.magnitude[bin]);
        }
        harmonics += best;
    }
    return unit(harmonics / (peak * 2.0));
}

auto analyse_harmony(std::span<const float> mono, double sample_rate,
                     double bpm) -> HarmonicStatistics {
    HarmonicStatistics harmony{};
    const auto bar_seconds = 4.0 * 60.0 / (bpm > 0.0 ? bpm : 120.0);
    const auto hop_seconds = bar_seconds / 2.0;
    const auto hop_samples = static_cast<std::size_t>(hop_seconds * sample_rate);
    if (hop_samples == 0 || mono.size() < spectrum_size) {
        return harmony;
    }

    std::vector<ChordEstimate> chords;
    std::vector<KeyEstimate> keys;
    const auto segments = std::min<std::size_t>(
        maximum_segments, mono.size() / std::max<std::size_t>(hop_samples, 1U));

    for (std::size_t segment = 0; segment < segments; ++segment) {
        const auto start = segment * hop_samples;
        if (start + spectrum_size > mono.size()) {
            break;
        }
        const auto window = mono.subspan(start, spectrum_size);
        const auto chroma =
            normalise_chroma(chroma_from_spectrum(compute_spectrum(window, sample_rate)));
        chords.push_back(estimate_chord(chroma));
        keys.push_back(estimate_key(chroma));
    }

    if (chords.size() < 2U) {
        return harmony;
    }

    int changes = 0;
    double extension_sum = 0.0;
    double motion_sum = 0.0;
    for (std::size_t index = 0; index < chords.size(); ++index) {
        extension_sum += extension_of(chords[index].quality);
        if (index > 0) {
            if (chords[index].root != chords[index - 1U].root ||
                chords[index].quality != chords[index - 1U].quality) {
                ++changes;
            }
            motion_sum +=
                static_cast<double>(circular_distance(chords[index].root, chords[index - 1U].root));
        }
    }

    int key_changes = 0;
    for (std::size_t index = 1; index < keys.size(); ++index) {
        if (keys[index].tonic != keys[index - 1U].tonic ||
            keys[index].minor != keys[index - 1U].minor) {
            ++key_changes;
        }
    }

    const auto bars = static_cast<double>(chords.size()) * 0.5;
    harmony.chords_per_bar = bars > 0.0 ? static_cast<double>(changes) / bars : 0.0;
    harmony.mean_extension = extension_sum / static_cast<double>(chords.size());
    harmony.mean_root_motion = motion_sum / static_cast<double>(chords.size() - 1U);
    harmony.modulation_rate =
        static_cast<double>(key_changes) / static_cast<double>(chords.size() - 1U);
    return harmony;
}

} // namespace

auto ReferenceAnalyzer::analyse(const StereoAudio &audio) const -> AnalysisFeatures {
    AnalysisFeatures features;
    if (!(audio.sample_rate > 0.0) || audio.frames() < minimum_frames ||
        audio.right.size() < audio.left.size()) {
        return features;
    }

    const auto frames = std::min(audio.left.size(), audio.right.size());
    std::vector<float> mono(frames, 0.0F);
    std::vector<double> levels;
    double left_energy = 0.0;
    double right_energy = 0.0;
    double mid_energy = 0.0;
    double side_energy = 0.0;
    double cross = 0.0;
    double peak = 0.0;

    for (std::size_t index = 0; index < frames; ++index) {
        const auto left = static_cast<double>(audio.left[index]);
        const auto right = static_cast<double>(audio.right[index]);
        mono[index] = static_cast<float>((left + right) * 0.5);
        left_energy += left * left;
        right_energy += right * right;
        cross += left * right;
        const auto mid = (left + right) * 0.5;
        const auto side = (left - right) * 0.5;
        mid_energy += mid * mid;
        side_energy += side * side;
        peak = std::max(peak, std::max(std::abs(left), std::abs(right)));
    }

    features.valid = true;
    features.frames = frames;

    const auto spectrum = compute_spectrum(mono, static_cast<double>(audio.sample_rate));
    const auto chroma = normalise_chroma(chroma_from_spectrum(spectrum));
    features.chroma = chroma;
    features.key = estimate_key(chroma);
    features.chord = estimate_chord(chroma);
    features.tempo = estimate_tempo(mono, static_cast<double>(audio.sample_rate));

    const auto low = band_fraction(spectrum, 20.0, 250.0);
    const auto mid = band_fraction(spectrum, 250.0, 2000.0);
    const auto high = band_fraction(spectrum, 2000.0, static_cast<double>(audio.sample_rate) * 0.5);
    const auto balance_total = low + mid + high;
    features.spectral.low = balance_total > 0.0 ? low / balance_total : 0.0;
    features.spectral.mid = balance_total > 0.0 ? mid / balance_total : 0.0;
    features.spectral.high = balance_total > 0.0 ? high / balance_total : 0.0;
    features.spectral.centroid_hz = spectral_centroid(spectrum);
    features.spectral.rolloff_hz = spectral_rolloff(spectrum, 0.95);
    features.spectral.flatness = spectral_flatness(spectrum);

    double energy = 0.0;
    for (const auto sample : mono) {
        energy += static_cast<double>(sample) * static_cast<double>(sample);
    }
    const auto rms = std::sqrt(energy / static_cast<double>(std::max<std::size_t>(1, frames)));
    features.dynamics.rms_db = 20.0 * std::log10(rms + 1.0e-9);
    features.dynamics.peak_db = 20.0 * std::log10(peak + 1.0e-9);
    features.dynamics.crest_db =
        std::max(0.0, features.dynamics.peak_db - features.dynamics.rms_db);

    levels = frame_rms(mono, envelope_frame);
    if (levels.size() >= 4U) {
        const auto low_level = percentile(levels, 0.1);
        const auto high_level = percentile(levels, 0.9);
        features.dynamics.dynamic_range_db =
            20.0 * std::log10((high_level + 1.0e-9) / (low_level + 1.0e-9));
    }

    features.stereo.width = unit(side_energy / (mid_energy + side_energy + 1.0e-12));
    features.stereo.correlation =
        std::clamp(cross / (std::sqrt(left_energy * right_energy) + 1.0e-12), -1.0, 1.0);
    features.stereo.balance = std::clamp(
        (right_energy - left_energy) / (right_energy + left_energy + 1.0e-12), -1.0, 1.0);

    if (!levels.empty()) {
        const auto loudest = percentile(levels, 0.95);
        const auto threshold = loudest * 0.1;
        std::size_t last_loud = 0;
        for (std::size_t index = 0; index < levels.size(); ++index) {
            if (levels[index] > threshold) {
                last_loud = index;
            }
        }
        if (last_loud + 1U < levels.size()) {
            double tail = 0.0;
            for (auto index = last_loud + 1U; index < levels.size(); ++index) {
                tail += levels[index];
            }
            tail /= static_cast<double>(levels.size() - last_loud - 1U);
            features.effects.reverb_amount = unit(tail / (loudest + 1.0e-12));
        }

        const auto mean_level =
            std::accumulate(levels.begin(), levels.end(), 0.0) / static_cast<double>(levels.size());
        double variance = 0.0;
        for (const auto level : levels) {
            variance += (level - mean_level) * (level - mean_level);
        }
        variance /= static_cast<double>(levels.size());
        features.effects.modulation_amount =
            unit(std::sqrt(variance) / (mean_level + 1.0e-9) * 0.5);
    }

    features.effects.saturation_amount = saturation_from_spectrum(spectrum);
    features.harmony =
        analyse_harmony(mono, static_cast<double>(audio.sample_rate), features.tempo.bpm);

    return features;
}

} // namespace selfsynth::analysis
