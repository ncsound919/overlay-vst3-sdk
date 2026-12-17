#include "selfsynth/analysis/profile.hpp"

#include "selfsynth/analysis/spectrum.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <utility>

namespace selfsynth::analysis {
namespace {

constexpr std::size_t key_bins = 24;
constexpr std::size_t chord_bins =
    static_cast<std::size_t>(chroma_bins) * static_cast<std::size_t>(quality_count);

auto key_slot(const KeyEstimate &key) noexcept -> std::size_t {
    const auto tonic =
        static_cast<std::size_t>(((key.tonic % chroma_bins) + chroma_bins) % chroma_bins);
    return tonic + (key.minor ? static_cast<std::size_t>(chroma_bins) : 0U);
}

auto chord_slot(const ChordEstimate &chord) noexcept -> std::size_t {
    const auto root =
        static_cast<std::size_t>(((chord.root % chroma_bins) + chroma_bins) % chroma_bins);
    const auto quality = static_cast<std::size_t>(std::clamp(chord.quality, 0, quality_count - 1));
    return root * static_cast<std::size_t>(quality_count) + quality;
}

auto argmax(const std::array<double, key_bins> &histogram) noexcept -> std::size_t {
    std::size_t best = 0;
    for (std::size_t index = 1; index < histogram.size(); ++index) {
        if (histogram[index] > histogram[best]) {
            best = index;
        }
    }
    return best;
}

auto argmax(const std::array<double, chord_bins> &histogram) noexcept -> std::size_t {
    std::size_t best = 0;
    for (std::size_t index = 1; index < histogram.size(); ++index) {
        if (histogram[index] > histogram[best]) {
            best = index;
        }
    }
    return best;
}

} // namespace

void InspirationProfile::add(std::string id, const AnalysisFeatures &features, double weight) {
    if (id.empty() || !(weight > 0.0) || !features.valid) {
        return;
    }
    for (auto &entry : entries_) {
        if (entry.id == id) {
            entry.features = features;
            entry.weight = weight;
            return;
        }
    }
    entries_.push_back(ProfileEntry{std::move(id), features, weight});
}

auto InspirationProfile::remove(std::string_view id) -> bool {
    const auto found = std::find_if(entries_.begin(), entries_.end(),
                                    [id](const ProfileEntry &entry) { return entry.id == id; });
    if (found == entries_.end()) {
        return false;
    }
    entries_.erase(found);
    return true;
}

void InspirationProfile::clear() noexcept {
    entries_.clear();
}

auto InspirationProfile::total_weight() const noexcept -> double {
    double total = 0.0;
    for (const auto &entry : entries_) {
        if (entry.features.valid) {
            total += entry.weight;
        }
    }
    return total;
}

auto InspirationProfile::find(std::string_view id) const -> const ProfileEntry * {
    for (const auto &entry : entries_) {
        if (entry.id == id) {
            return &entry;
        }
    }
    return nullptr;
}

auto InspirationProfile::features() const -> AnalysisFeatures {
    AnalysisFeatures out;
    std::array<double, key_bins> key_histogram{};
    std::array<double, chord_bins> chord_histogram{};
    ChromaVector chroma{};
    double weight_sum = 0.0;

    // Several feature structs default to a musically sensible value (swing 0.5,
    // correlation 1, one chord per bar). A weighted mean needs a zero base, or
    // that default is counted once on top of the entries.
    out.tempo.swing = 0.0;
    out.dynamics.rms_db = 0.0;
    out.dynamics.peak_db = 0.0;
    out.stereo.correlation = 0.0;
    out.harmony.chords_per_bar = 0.0;

    for (const auto &entry : entries_) {
        const auto &source = entry.features;
        if (!source.valid || !(entry.weight > 0.0)) {
            continue;
        }
        const auto weight = entry.weight;
        weight_sum += weight;

        out.frames += source.frames;

        out.tempo.bpm += source.tempo.bpm * weight;
        out.tempo.confidence += source.tempo.confidence * weight;
        out.tempo.beat_strength += source.tempo.beat_strength * weight;
        out.tempo.swing += source.tempo.swing * weight;
        out.tempo.onset_density += source.tempo.onset_density * weight;

        out.spectral.low += source.spectral.low * weight;
        out.spectral.mid += source.spectral.mid * weight;
        out.spectral.high += source.spectral.high * weight;
        out.spectral.centroid_hz += source.spectral.centroid_hz * weight;
        out.spectral.rolloff_hz += source.spectral.rolloff_hz * weight;
        out.spectral.flatness += source.spectral.flatness * weight;

        out.dynamics.rms_db += source.dynamics.rms_db * weight;
        out.dynamics.peak_db += source.dynamics.peak_db * weight;
        out.dynamics.crest_db += source.dynamics.crest_db * weight;
        out.dynamics.dynamic_range_db += source.dynamics.dynamic_range_db * weight;

        out.stereo.width += source.stereo.width * weight;
        out.stereo.correlation += source.stereo.correlation * weight;
        out.stereo.balance += source.stereo.balance * weight;

        out.effects.reverb_amount += source.effects.reverb_amount * weight;
        out.effects.modulation_amount += source.effects.modulation_amount * weight;
        out.effects.saturation_amount += source.effects.saturation_amount * weight;

        out.harmony.chords_per_bar += source.harmony.chords_per_bar * weight;
        out.harmony.mean_extension += source.harmony.mean_extension * weight;
        out.harmony.mean_root_motion += source.harmony.mean_root_motion * weight;
        out.harmony.modulation_rate += source.harmony.modulation_rate * weight;

        key_histogram[key_slot(source.key)] += weight * (0.25 + unit(source.key.confidence));
        chord_histogram[chord_slot(source.chord)] +=
            weight * (0.25 + unit(source.chord.confidence));

        for (std::size_t index = 0; index < chroma.size(); ++index) {
            chroma[index] += source.chroma[index] * weight;
        }
    }

    if (!(weight_sum > 0.0)) {
        return AnalysisFeatures{};
    }

    const auto normalise = [weight_sum](double &value) { value /= weight_sum; };
    normalise(out.tempo.bpm);
    normalise(out.tempo.confidence);
    normalise(out.tempo.beat_strength);
    normalise(out.tempo.swing);
    normalise(out.tempo.onset_density);
    normalise(out.spectral.low);
    normalise(out.spectral.mid);
    normalise(out.spectral.high);
    normalise(out.spectral.centroid_hz);
    normalise(out.spectral.rolloff_hz);
    normalise(out.spectral.flatness);
    normalise(out.dynamics.rms_db);
    normalise(out.dynamics.peak_db);
    normalise(out.dynamics.crest_db);
    normalise(out.dynamics.dynamic_range_db);
    normalise(out.stereo.width);
    normalise(out.stereo.correlation);
    normalise(out.stereo.balance);
    normalise(out.effects.reverb_amount);
    normalise(out.effects.modulation_amount);
    normalise(out.effects.saturation_amount);
    normalise(out.harmony.chords_per_bar);
    normalise(out.harmony.mean_extension);
    normalise(out.harmony.mean_root_motion);
    normalise(out.harmony.modulation_rate);

    const auto best_key = argmax(key_histogram);
    out.key.tonic = static_cast<int>(best_key % static_cast<std::size_t>(chroma_bins));
    out.key.minor = best_key >= static_cast<std::size_t>(chroma_bins);
    out.key.confidence = unit(key_histogram[best_key] / weight_sum);

    const auto best_chord = argmax(chord_histogram);
    out.chord.root = static_cast<int>(best_chord / static_cast<std::size_t>(quality_count));
    out.chord.quality = static_cast<int>(best_chord % static_cast<std::size_t>(quality_count));
    out.chord.confidence = unit(chord_histogram[best_chord] / weight_sum);

    out.chroma = normalise_chroma(chroma);
    out.valid = true;
    return out;
}

auto InspirationProfile::harmony() const -> HarmonicStatistics {
    return features().harmony;
}

auto InspirationProfile::taste_bias() const -> taste::TasteBias {
    const auto combined = features();
    if (!combined.valid) {
        return taste::TasteBias{};
    }

    taste::TasteBias bias{};
    bias.harmonic_colour = unit(combined.harmony.mean_extension / 3.0);
    bias.root_motion = unit(combined.harmony.mean_root_motion / 7.0);
    bias.chord_density = unit(combined.harmony.chords_per_bar / 4.0);
    bias.key_lift = unit(combined.harmony.modulation_rate);
    bias.swing = unit((combined.tempo.swing - 0.5) * 4.0);
    bias.brightness = unit(combined.spectral.centroid_hz / 8000.0);
    bias.width = unit(combined.stereo.width);
    bias.temperature = std::clamp(0.55 + 0.35 * unit(combined.effects.modulation_amount), 0.0, 1.0);
    return bias;
}

auto blend_towards_profile(const taste::TasteBias &base, const InspirationProfile &profile,
                           double strength) -> taste::TasteBias {
    if (profile.empty()) {
        return base;
    }

    const auto mix = unit(strength);
    if (mix <= 0.0) {
        return base;
    }

    const auto target = profile.taste_bias();
    // Full strength adopts the profile exactly: interpolating would leave a
    // rounding residue in every dimension, and "adopt" should mean adopt.
    if (mix >= 1.0) {
        return target;
    }
    const auto lerp = [mix](double from, double to) { return from + (to - from) * mix; };

    taste::TasteBias out;
    out.harmonic_colour = lerp(base.harmonic_colour, target.harmonic_colour);
    out.root_motion = lerp(base.root_motion, target.root_motion);
    out.chord_density = lerp(base.chord_density, target.chord_density);
    out.key_lift = lerp(base.key_lift, target.key_lift);
    out.swing = lerp(base.swing, target.swing);
    out.brightness = lerp(base.brightness, target.brightness);
    out.width = lerp(base.width, target.width);
    out.temperature = lerp(base.temperature, target.temperature);
    return out;
}

auto InspirationProfile::blend(const InspirationProfile &other,
                               double ratio) const -> InspirationProfile {
    const auto mix = unit(ratio);
    InspirationProfile out;
    for (const auto &entry : entries_) {
        out.add(entry.id, entry.features, entry.weight * (1.0 - mix));
    }
    for (const auto &entry : other.entries_) {
        out.add(entry.id + "@ported", entry.features, entry.weight * mix);
    }
    return out;
}

} // namespace selfsynth::analysis
