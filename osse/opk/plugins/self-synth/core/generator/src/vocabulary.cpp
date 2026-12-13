#include "selfsynth/generator/vocabulary.hpp"

namespace selfsynth::generator {

auto token_chord(TokenId token) -> std::optional<music::Chord> {
    if (token >= token_count || token == end_token) {
        return std::nullopt;
    }
    return music::Chord{token_root(token), token_quality(token)};
}

auto chord_token_id(const music::Chord &chord) -> std::optional<TokenId> {
    if (chord.has_slash_bass()) {
        return std::nullopt;
    }
    return chord_token(chord.root(), chord.quality());
}

auto token_symbol(TokenId token) -> std::string {
    if (token == end_token) {
        return "<end>";
    }
    const auto chord = token_chord(token);
    if (!chord.has_value()) {
        return "<invalid>";
    }
    return chord->symbol();
}

auto parse_token(std::string_view text) -> std::optional<TokenId> {
    if (text == "<end>") {
        return end_token;
    }
    const auto chord = music::parse_chord(text);
    if (!chord.has_value()) {
        return std::nullopt;
    }
    return chord_token_id(*chord);
}

} // namespace selfsynth::generator
