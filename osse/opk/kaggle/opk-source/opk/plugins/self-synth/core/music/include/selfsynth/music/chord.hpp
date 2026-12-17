#pragma once

#include "selfsynth/music/pitch.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace selfsynth::music {

/// Chord qualities used by the platform's packs. The order is part of the
/// stable serialization format and must not be reordered.
enum class ChordQuality : std::uint8_t {
    major = 0,
    minor,
    diminished,
    augmented,
    major7,
    minor7,
    dominant7,
    minorMajor7,
    halfDiminished7,
    diminished7,
    major6,
    minor6,
    major9,
    minor9,
    dominant9,
    sus2,
    sus4,
    add9,
    minor11,
    dominant11,
    major13,
    // Jazz vocabulary appended in v1.1. Order is still the serialization ABI:
    // never reorder, only append.
    dominant7sus4,
    dominant7b9,
    dominant7sharp9,
    dominant7sharp11,
    dominant7sharp5,
    major7sharp11,
    minorMajor9,
    dominant13,
};

inline constexpr std::uint8_t chord_quality_count = 29;

/// Semitone offsets from the chord root, low to high.
[[nodiscard]] auto chord_intervals(ChordQuality quality) noexcept -> std::span<const int>;

/// Short suffix used in chord symbols: "", "m", "maj7", "m7", "7", ...
[[nodiscard]] auto chord_quality_suffix(ChordQuality quality) -> std::string_view;

/// Parses a chord-symbol suffix; empty text means a major triad.
[[nodiscard]] auto parse_chord_quality_suffix(std::string_view text) -> std::optional<ChordQuality>;

/// A root-position chord with an optional slash bass.
class Chord {
  public:
    constexpr Chord(PitchClass root, ChordQuality quality) noexcept
        : root_(root), quality_(quality) {}

    constexpr Chord(PitchClass root, ChordQuality quality, PitchClass slash_bass) noexcept
        : root_(root), quality_(quality), slash_bass_(slash_bass) {}

    [[nodiscard]] constexpr auto root() const noexcept -> PitchClass { return root_; }
    [[nodiscard]] constexpr auto quality() const noexcept -> ChordQuality { return quality_; }
    [[nodiscard]] constexpr auto slash_bass() const noexcept -> std::optional<PitchClass> {
        return slash_bass_;
    }
    [[nodiscard]] constexpr auto has_slash_bass() const noexcept -> bool {
        return slash_bass_.has_value();
    }

    [[nodiscard]] auto symbol() const -> std::string;

    friend constexpr auto operator==(Chord lhs, Chord rhs) noexcept -> bool {
        return lhs.root_ == rhs.root_ && lhs.quality_ == rhs.quality_ &&
               lhs.slash_bass_ == rhs.slash_bass_;
    }
    friend constexpr auto operator!=(Chord lhs, Chord rhs) noexcept -> bool {
        return !(lhs == rhs);
    }

  private:
    PitchClass root_;
    ChordQuality quality_;
    std::optional<PitchClass> slash_bass_;
};

/// Parses a chord symbol such as "Cmaj7", "F#m9", "Bb/D".
[[nodiscard]] auto parse_chord(std::string_view text) -> std::optional<Chord>;

} // namespace selfsynth::music
