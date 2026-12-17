#pragma once

#include "selfsynth/music/pitch.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace selfsynth::music {

/// An ordered, low-to-high set of notes. Voicings are the unit the engine and
/// the harness exchange; they are validated at construction.
class Voicing {
  public:
    Voicing() = default;

    /// Constructs a voicing, or `std::nullopt` when empty or not ascending.
    [[nodiscard]] static auto from_notes(std::vector<Note> notes) -> std::optional<Voicing>;

    [[nodiscard]] auto notes() const noexcept -> std::span<const Note> { return notes_; }
    [[nodiscard]] auto empty() const noexcept -> bool { return notes_.empty(); }
    [[nodiscard]] auto size() const noexcept -> std::size_t { return notes_.size(); }
    [[nodiscard]] auto lowest() const noexcept -> Note { return notes_.front(); }
    [[nodiscard]] auto highest() const noexcept -> Note { return notes_.back(); }

    /// Distance between the lowest and highest note, in semitones.
    [[nodiscard]] auto span() const noexcept -> int;

    /// Transposes every note, or returns `std::nullopt` if any note leaves MIDI range.
    [[nodiscard]] auto transposed(Interval interval) const -> std::optional<Voicing>;

    friend auto operator==(const Voicing &lhs, const Voicing &rhs) noexcept -> bool = default;

  private:
    explicit Voicing(std::vector<Note> notes) : notes_(std::move(notes)) {}

    std::vector<Note> notes_;
};

/// Sum of nearest-note distances between two voicings (symmetric, deterministic).
[[nodiscard]] auto voice_leading_distance(const Voicing &from, const Voicing &to) noexcept -> int;

/// Standard ways of spreading a chord beyond close position. These change the
/// spacing, not the harmony; the rootless family intentionally omits the root.
enum class VoicingStyle : std::uint8_t {
    close = 0,
    open,
    drop2,
    drop3,
    rootless,
};

inline constexpr std::uint8_t voicing_style_count = 5;

[[nodiscard]] auto voicing_style_name(VoicingStyle style) noexcept -> std::string_view;

} // namespace selfsynth::music
