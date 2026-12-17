#include "selfsynth/generator/preset.hpp"

#include <algorithm>

namespace selfsynth::generator {

auto default_qualities() -> std::vector<music::ChordQuality> {
    return {
        music::ChordQuality::major,
        music::ChordQuality::minor,
        music::ChordQuality::major7,
        music::ChordQuality::minor7,
        music::ChordQuality::dominant7,
        music::ChordQuality::minorMajor7,
        music::ChordQuality::halfDiminished7,
        music::ChordQuality::diminished7,
        music::ChordQuality::major6,
        music::ChordQuality::minor6,
        music::ChordQuality::major9,
        music::ChordQuality::minor9,
        music::ChordQuality::dominant9,
        music::ChordQuality::sus2,
        music::ChordQuality::sus4,
        music::ChordQuality::add9,
        music::ChordQuality::major13,
    };
}

auto sanitised(const Preset &preset) -> Preset {
    Preset result = preset;
    result.bars = std::clamp(preset.bars, 1, 64);
    result.phrase_bars = std::clamp(preset.phrase_bars, 1, result.bars);
    result.max_attempts = std::clamp(preset.max_attempts, 1U, 16U);
    if (result.qualities.empty()) {
        result.qualities = default_qualities();
    }
    return result;
}

} // namespace selfsynth::generator
