#pragma once

#include "selfsynth/music/pitch.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace selfsynth::music {

/// Modes supported by the universal harness. Additional modes are pack
/// concerns, not core types.
enum class Mode : std::uint8_t {
    major = 0,
    naturalMinor,
    harmonicMinor,
    melodicMinor,
    dorian,
    mixolydian,
};

inline constexpr std::uint8_t mode_count = 6;

[[nodiscard]] auto mode_name(Mode mode) -> std::string_view;
[[nodiscard]] auto parse_mode(std::string_view text) -> std::optional<Mode>;

/// Scale degrees as semitone offsets from the tonic.
[[nodiscard]] auto scale_intervals(Mode mode) noexcept -> std::span<const int>;

/// A key centre: tonic pitch class plus mode.
class Key {
  public:
    constexpr Key(PitchClass tonic, Mode mode) noexcept : tonic_(tonic), mode_(mode) {}

    [[nodiscard]] constexpr auto tonic() const noexcept -> PitchClass { return tonic_; }
    [[nodiscard]] constexpr auto mode() const noexcept -> Mode { return mode_; }

    /// True when the pitch class belongs to this key's scale.
    [[nodiscard]] auto contains(PitchClass pitch_class) const noexcept -> bool;

    /// Scale degree (1-7) of a pitch class, or 0 when it is chromatic.
    [[nodiscard]] auto degree_of(PitchClass pitch_class) const noexcept -> int;

    /// Stable textual form, e.g. "C:major".
    [[nodiscard]] auto to_string() const -> std::string;

    friend constexpr auto operator==(Key lhs, Key rhs) noexcept -> bool {
        return lhs.tonic_ == rhs.tonic_ && lhs.mode_ == rhs.mode_;
    }
    friend constexpr auto operator!=(Key lhs, Key rhs) noexcept -> bool { return !(lhs == rhs); }

  private:
    PitchClass tonic_;
    Mode mode_;
};

/// Parses the stable form produced by `Key::to_string`.
[[nodiscard]] auto parse_key(std::string_view text) -> std::optional<Key>;

} // namespace selfsynth::music
