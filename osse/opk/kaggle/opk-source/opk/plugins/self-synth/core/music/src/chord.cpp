#include "selfsynth/music/chord.hpp"

#include <array>
#include <string>

namespace selfsynth::music {
namespace {

// Every interval set starts from the root (0). Keep the arrays in sync with the
// ChordQuality enum order; tests pin the mapping.
constexpr std::array<int, 3> major_intervals{0, 4, 7};
constexpr std::array<int, 3> minor_intervals{0, 3, 7};
constexpr std::array<int, 3> diminished_intervals{0, 3, 6};
constexpr std::array<int, 3> augmented_intervals{0, 4, 8};
constexpr std::array<int, 4> major7_intervals{0, 4, 7, 11};
constexpr std::array<int, 4> minor7_intervals{0, 3, 7, 10};
constexpr std::array<int, 4> dominant7_intervals{0, 4, 7, 10};
constexpr std::array<int, 4> minor_major7_intervals{0, 3, 7, 11};
constexpr std::array<int, 4> half_diminished7_intervals{0, 3, 6, 10};
constexpr std::array<int, 4> diminished7_intervals{0, 3, 6, 9};
constexpr std::array<int, 4> major6_intervals{0, 4, 7, 9};
constexpr std::array<int, 4> minor6_intervals{0, 3, 7, 9};
constexpr std::array<int, 5> major9_intervals{0, 4, 7, 11, 14};
constexpr std::array<int, 5> minor9_intervals{0, 3, 7, 10, 14};
constexpr std::array<int, 5> dominant9_intervals{0, 4, 7, 10, 14};
constexpr std::array<int, 3> sus2_intervals{0, 2, 7};
constexpr std::array<int, 3> sus4_intervals{0, 5, 7};
constexpr std::array<int, 4> add9_intervals{0, 4, 7, 14};
constexpr std::array<int, 6> minor11_intervals{0, 3, 7, 10, 14, 17};
constexpr std::array<int, 6> dominant11_intervals{0, 4, 7, 10, 14, 17};
constexpr std::array<int, 7> major13_intervals{0, 4, 7, 11, 14, 17, 21};
constexpr std::array<int, 4> dominant7sus4_intervals{0, 5, 7, 10};
constexpr std::array<int, 5> dominant7b9_intervals{0, 4, 7, 10, 13};
constexpr std::array<int, 5> dominant7sharp9_intervals{0, 4, 7, 10, 15};
constexpr std::array<int, 5> dominant7sharp11_intervals{0, 4, 7, 10, 18};
constexpr std::array<int, 4> dominant7sharp5_intervals{0, 4, 8, 10};
constexpr std::array<int, 5> major7sharp11_intervals{0, 4, 7, 11, 18};
constexpr std::array<int, 5> minor_major9_intervals{0, 3, 7, 11, 14};
constexpr std::array<int, 6> dominant13_intervals{0, 4, 7, 10, 14, 21};

struct QualityInfo {
    std::span<const int> intervals;
    std::string_view suffix;
};

template <std::size_t N>
constexpr auto make_span(const std::array<int, N> &values) noexcept -> std::span<const int> {
    return values;
}

constexpr std::array<QualityInfo, chord_quality_count> qualities{{
    {make_span(major_intervals), ""},
    {make_span(minor_intervals), "m"},
    {make_span(diminished_intervals), "dim"},
    {make_span(augmented_intervals), "aug"},
    {make_span(major7_intervals), "maj7"},
    {make_span(minor7_intervals), "m7"},
    {make_span(dominant7_intervals), "7"},
    {make_span(minor_major7_intervals), "mMaj7"},
    {make_span(half_diminished7_intervals), "m7b5"},
    {make_span(diminished7_intervals), "dim7"},
    {make_span(major6_intervals), "6"},
    {make_span(minor6_intervals), "m6"},
    {make_span(major9_intervals), "maj9"},
    {make_span(minor9_intervals), "m9"},
    {make_span(dominant9_intervals), "9"},
    {make_span(sus2_intervals), "sus2"},
    {make_span(sus4_intervals), "sus4"},
    {make_span(add9_intervals), "add9"},
    {make_span(minor11_intervals), "m11"},
    {make_span(dominant11_intervals), "11"},
    {make_span(major13_intervals), "maj13"},
    {make_span(dominant7sus4_intervals), "7sus4"},
    {make_span(dominant7b9_intervals), "7b9"},
    {make_span(dominant7sharp9_intervals), "7#9"},
    {make_span(dominant7sharp11_intervals), "7#11"},
    {make_span(dominant7sharp5_intervals), "7#5"},
    {make_span(major7sharp11_intervals), "maj7#11"},
    {make_span(minor_major9_intervals), "mMaj9"},
    {make_span(dominant13_intervals), "13"},
}};

} // namespace

auto chord_intervals(ChordQuality quality) noexcept -> std::span<const int> {
    return qualities[static_cast<std::size_t>(quality)].intervals;
}

auto chord_quality_suffix(ChordQuality quality) -> std::string_view {
    return qualities[static_cast<std::size_t>(quality)].suffix;
}

auto parse_chord_quality_suffix(std::string_view text) -> std::optional<ChordQuality> {
    for (std::size_t index = 0; index < qualities.size(); ++index) {
        if (qualities[index].suffix == text) {
            return static_cast<ChordQuality>(index);
        }
    }
    return std::nullopt;
}

auto Chord::symbol() const -> std::string {
    std::string result{pitch_class_name(root_)};
    result.append(chord_quality_suffix(quality_));
    if (slash_bass_.has_value()) {
        result.push_back('/');
        result.append(pitch_class_name(*slash_bass_));
    }
    return result;
}

auto parse_chord(std::string_view text) -> std::optional<Chord> {
    if (text.empty()) {
        return std::nullopt;
    }

    std::size_t root_length = 1;
    if (text.size() > 1 && (text[1] == '#' || text[1] == 'b')) {
        root_length = 2;
    }
    if (text.size() < root_length) {
        return std::nullopt;
    }

    const auto root = parse_pitch_class(text.substr(0, root_length));
    if (!root.has_value()) {
        return std::nullopt;
    }

    auto remainder = text.substr(root_length);
    std::optional<PitchClass> slash_bass;

    const auto slash = remainder.find('/');
    if (slash != std::string_view::npos) {
        const auto bass_text = remainder.substr(slash + 1);
        slash_bass = parse_pitch_class(bass_text);
        if (!slash_bass.has_value()) {
            return std::nullopt;
        }
        remainder = remainder.substr(0, slash);
    }

    const auto quality = parse_chord_quality_suffix(remainder);
    if (!quality.has_value()) {
        return std::nullopt;
    }

    if (slash_bass.has_value()) {
        return Chord{*root, *quality, *slash_bass};
    }
    return Chord{*root, *quality};
}

} // namespace selfsynth::music
