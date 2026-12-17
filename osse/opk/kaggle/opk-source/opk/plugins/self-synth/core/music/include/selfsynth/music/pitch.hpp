#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace selfsynth::music {

/// The twelve pitch classes, spelled with sharps as the canonical form.
enum class PitchClass : std::uint8_t {
    c = 0,
    cSharp = 1,
    d = 2,
    dSharp = 3,
    e = 4,
    f = 5,
    fSharp = 6,
    g = 7,
    gSharp = 8,
    a = 9,
    aSharp = 10,
    b = 11,
};

inline constexpr std::uint8_t pitch_class_count = 12;

/// Canonical (sharp) name, e.g. "C#" or "A".
[[nodiscard]] auto pitch_class_name(PitchClass pitch_class) -> std::string_view;

/// Parse a note name ("C", "C#", "Db", "Bb", ...). Case-insensitive.
[[nodiscard]] auto parse_pitch_class(std::string_view text) -> std::optional<PitchClass>;

/// Transpose a pitch class by a number of semitones (may be negative).
[[nodiscard]] constexpr auto transpose_pitch_class(PitchClass pitch_class,
                                                   int semitones) noexcept -> PitchClass {
    const auto wrapped = ((static_cast<int>(pitch_class) + semitones) % 12 + 12) % 12;
    return static_cast<PitchClass>(wrapped);
}

/// A MIDI note in the inclusive range [0, 127].
class Note {
  public:
    constexpr Note() noexcept = default;

    /// Constructs a note, or returns `std::nullopt` when MIDI is out of range.
    [[nodiscard]] static constexpr auto from_midi(int midi) noexcept -> std::optional<Note> {
        if (midi < 0 || midi > 127) {
            return std::nullopt;
        }
        return Note{static_cast<std::uint8_t>(midi)};
    }

    [[nodiscard]] constexpr auto midi() const noexcept -> int { return midi_; }
    [[nodiscard]] constexpr auto pitch_class() const noexcept -> PitchClass {
        return static_cast<PitchClass>(midi_ % pitch_class_count);
    }
    /// Scientific pitch octave, where MIDI 60 is C4.
    [[nodiscard]] constexpr auto octave() const noexcept -> int { return midi_ / 12 - 1; }

    /// Equal-tempered frequency in Hz.
    [[nodiscard]] auto frequency(double a4_hz = 440.0) const noexcept -> double;

    friend constexpr auto operator==(Note lhs, Note rhs) noexcept -> bool {
        return lhs.midi_ == rhs.midi_;
    }
    friend constexpr auto operator!=(Note lhs, Note rhs) noexcept -> bool { return !(lhs == rhs); }
    friend constexpr auto operator<(Note lhs, Note rhs) noexcept -> bool {
        return lhs.midi_ < rhs.midi_;
    }

  private:
    explicit constexpr Note(std::uint8_t midi) noexcept : midi_(midi) {}
    std::uint8_t midi_{60};
};

/// Signed distance in semitones.
struct Interval {
    int semitones{0};

    friend constexpr auto operator==(Interval lhs, Interval rhs) noexcept -> bool {
        return lhs.semitones == rhs.semitones;
    }
};

/// Transposes a note by an interval, returning `std::nullopt` outside MIDI range.
[[nodiscard]] constexpr auto transpose_note(Note note,
                                            Interval interval) noexcept -> std::optional<Note> {
    return Note::from_midi(note.midi() + interval.semitones);
}

} // namespace selfsynth::music
