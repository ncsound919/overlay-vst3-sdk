#include "selfsynth/analysis/features.hpp"

#include "selfsynth/music/chord.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace selfsynth::analysis {
namespace {

constexpr std::array<const char *, 12> pitch_names{"C",  "C#", "D",  "D#", "E",  "F",
                                                   "F#", "G",  "G#", "A",  "A#", "B"};

auto pitch_name(int pitch_class) noexcept -> const char * {
    const auto index = ((pitch_class % 12) + 12) % 12;
    return pitch_names[static_cast<std::size_t>(index)];
}

} // namespace

auto unit(double value) noexcept -> double {
    if (!std::isfinite(value)) {
        return 0.0;
    }
    return std::clamp(value, 0.0, 1.0);
}

auto KeyEstimate::label() const -> std::string {
    return std::string{pitch_name(tonic)} + (minor ? " minor" : " major");
}

auto ChordEstimate::label() const -> std::string {
    const auto clamped = std::clamp(quality, 0, quality_count - 1);
    const auto suffix = music::chord_quality_suffix(static_cast<music::ChordQuality>(clamped));
    return std::string{pitch_name(root)} + std::string{suffix};
}

auto to_vector(const AnalysisFeatures &features) -> std::array<double, feature_dimensions> {
    std::array<double, feature_dimensions> out{};
    out[0] = unit(features.spectral.centroid_hz / 8000.0);
    out[1] = unit(features.spectral.low);
    out[2] = unit(features.spectral.mid);
    out[3] = unit(features.spectral.high);
    out[4] = unit(features.spectral.flatness);
    out[5] = unit(features.dynamics.crest_db / 24.0);
    out[6] = unit((features.dynamics.rms_db + 60.0) / 60.0);
    out[7] = unit(features.stereo.width);
    out[8] = unit((features.stereo.correlation + 1.0) * 0.5);
    out[9] = unit((features.stereo.balance + 1.0) * 0.5);
    out[10] = unit(features.effects.reverb_amount);
    out[11] = unit(features.effects.modulation_amount);
    out[12] = unit(features.effects.saturation_amount);
    out[13] = unit((features.tempo.bpm - 50.0) / 150.0);
    out[14] = unit((features.tempo.swing - 0.5) * 4.0);
    out[15] = unit(features.tempo.onset_density / 8.0);
    return out;
}

} // namespace selfsynth::analysis
