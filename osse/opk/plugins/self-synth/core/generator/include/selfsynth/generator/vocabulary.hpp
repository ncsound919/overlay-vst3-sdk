#pragma once

#include "selfsynth/music/chord.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace selfsynth::generator {

/// Model tokens are chord identities, not notes: the model proposes harmony and
/// the harness materialises voicings. Token ids are part of the generation
/// contract, so their layout is fixed and pinned by tests.
using TokenId = std::uint16_t;

inline constexpr std::size_t quality_count = music::chord_quality_count;
inline constexpr std::size_t root_count = music::pitch_class_count;
inline constexpr std::size_t chord_token_count = root_count * quality_count;
inline constexpr TokenId end_token = static_cast<TokenId>(chord_token_count);
inline constexpr std::size_t token_count = chord_token_count + 1U;

/// `root * quality_count + quality`, roots and qualities in enum order.
[[nodiscard]] constexpr auto chord_token(music::PitchClass root,
                                         music::ChordQuality quality) noexcept -> TokenId {
    return static_cast<TokenId>(static_cast<std::size_t>(root) * quality_count +
                                static_cast<std::size_t>(quality));
}

/// Precondition: `token < chord_token_count`.
[[nodiscard]] constexpr auto token_root(TokenId token) noexcept -> music::PitchClass {
    return static_cast<music::PitchClass>(static_cast<std::size_t>(token) / quality_count);
}

/// Precondition: `token < chord_token_count`.
[[nodiscard]] constexpr auto token_quality(TokenId token) noexcept -> music::ChordQuality {
    return static_cast<music::ChordQuality>(static_cast<std::size_t>(token) % quality_count);
}

/// Chord for a token, or `std::nullopt` for the end token / unknown ids.
[[nodiscard]] auto token_chord(TokenId token) -> std::optional<music::Chord>;

/// Token for a chord. Slash chords are not part of the vocabulary: inversions
/// are a voicing decision made by the harness, not a harmony decision.
[[nodiscard]] auto chord_token_id(const music::Chord &chord) -> std::optional<TokenId>;

/// Stable textual form used by fixtures and the offline tooling; `"<end>"` for
/// the end token.
[[nodiscard]] auto token_symbol(TokenId token) -> std::string;

/// Parses `token_symbol` output; rejects slash chords.
[[nodiscard]] auto parse_token(std::string_view text) -> std::optional<TokenId>;

} // namespace selfsynth::generator
