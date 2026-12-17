#include "selfsynth/music/pitch.hpp"

#include <array>
#include <cctype>
#include <cmath>

namespace selfsynth::music {
namespace {

constexpr std::array<std::string_view, pitch_class_count> names{
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B",
};

constexpr auto letter_to_semitone(char letter) noexcept -> int {
    const auto lower =
        (letter >= 'A' && letter <= 'Z') ? static_cast<char>(letter - 'A' + 'a') : letter;
    switch (lower) {
    case 'c':
        return 0;
    case 'd':
        return 2;
    case 'e':
        return 4;
    case 'f':
        return 5;
    case 'g':
        return 7;
    case 'a':
        return 9;
    case 'b':
        return 11;
    default:
        return -1;
    }
}

} // namespace

auto pitch_class_name(PitchClass pitch_class) -> std::string_view {
    return names[static_cast<std::size_t>(pitch_class)];
}

auto parse_pitch_class(std::string_view text) -> std::optional<PitchClass> {
    if (text.empty()) {
        return std::nullopt;
    }

    const auto base = letter_to_semitone(text.front());
    if (base < 0) {
        return std::nullopt;
    }

    auto semitone = base;
    if (text.size() > 1) {
        const auto accidental = text[1];
        if (accidental == '#') {
            ++semitone;
        } else if (accidental == 'b') {
            --semitone;
        } else {
            return std::nullopt;
        }
    }
    if (text.size() > 2) {
        return std::nullopt;
    }

    semitone = ((semitone % 12) + 12) % 12;
    return static_cast<PitchClass>(semitone);
}

auto Note::frequency(double a4_hz) const noexcept -> double {
    constexpr int a4_midi = 69;
    constexpr int semitones_per_octave = 12;
    const auto distance = static_cast<double>(midi_ - a4_midi) / semitones_per_octave;
    return a4_hz * std::pow(2.0, distance);
}

} // namespace selfsynth::music
