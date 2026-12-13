#include "selfsynth/music/chord.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace selfsynth::music;

TEST_CASE("Chord interval sets match their qualities", "[music][chord]") {
    const auto major = chord_intervals(ChordQuality::major);
    REQUIRE(major.size() == 3);
    REQUIRE(major[0] == 0);
    REQUIRE(major[1] == 4);
    REQUIRE(major[2] == 7);

    const auto minor9 = chord_intervals(ChordQuality::minor9);
    REQUIRE(minor9.size() == 5);
    REQUIRE(minor9[4] == 14);
}

TEST_CASE("Every chord quality round-trips through its suffix", "[music][chord]") {
    for (std::uint8_t raw = 0; raw < chord_quality_count; ++raw) {
        const auto quality = static_cast<ChordQuality>(raw);
        const auto suffix = chord_quality_suffix(quality);
        const auto parsed = parse_chord_quality_suffix(suffix);
        REQUIRE(parsed.has_value());
        REQUIRE(*parsed == quality);
    }
}

TEST_CASE("Chord symbols render roots, qualities and slash bass", "[music][chord]") {
    REQUIRE(Chord{PitchClass::c, ChordQuality::major}.symbol() == "C");
    REQUIRE(Chord{PitchClass::fSharp, ChordQuality::minor9}.symbol() == "F#m9");
    REQUIRE(Chord{PitchClass::aSharp, ChordQuality::major7, PitchClass::d}.symbol() == "A#maj7/D");
}

TEST_CASE("Chord symbols parse back to the same chord", "[music][chord]") {
    const auto chord = parse_chord("Bb/D");
    REQUIRE(chord.has_value());
    REQUIRE(chord->root() == PitchClass::aSharp);
    REQUIRE(chord->quality() == ChordQuality::major);
    REQUIRE(chord->slash_bass() == PitchClass::d);

    const auto complex = parse_chord("F#m7b5");
    REQUIRE(complex.has_value());
    REQUIRE(complex->root() == PitchClass::fSharp);
    REQUIRE(complex->quality() == ChordQuality::halfDiminished7);
}

TEST_CASE("Invalid chord symbols are rejected", "[music][chord]") {
    REQUIRE(parse_chord("") == std::nullopt);
    REQUIRE(parse_chord("Hmaj7") == std::nullopt);
    REQUIRE(parse_chord("Cxyz") == std::nullopt);
    REQUIRE(parse_chord("C/") == std::nullopt);
}

TEST_CASE("Jazz chord qualities expose the expected extensions", "[music][chord][jazz]") {
    REQUIRE(chord_quality_count == 29);

    const auto sus = chord_intervals(ChordQuality::dominant7sus4);
    REQUIRE(sus.size() == 4);
    REQUIRE(sus[1] == 5);
    REQUIRE(sus[3] == 10);

    const auto flat_nine = chord_intervals(ChordQuality::dominant7b9);
    REQUIRE(flat_nine.back() == 13);

    const auto sharp_nine = chord_intervals(ChordQuality::dominant7sharp9);
    REQUIRE(sharp_nine.back() == 15);

    const auto sharp_eleven = chord_intervals(ChordQuality::dominant7sharp11);
    REQUIRE(sharp_eleven.back() == 18);

    const auto sharp_five = chord_intervals(ChordQuality::dominant7sharp5);
    REQUIRE(sharp_five.size() == 4);
    REQUIRE(sharp_five[2] == 8);
    REQUIRE(sharp_five.back() == 10);

    const auto major_sharp_eleven = chord_intervals(ChordQuality::major7sharp11);
    REQUIRE(major_sharp_eleven.size() == 5);
    REQUIRE(major_sharp_eleven[3] == 11);
    REQUIRE(major_sharp_eleven.back() == 18);

    const auto minor_major_nine = chord_intervals(ChordQuality::minorMajor9);
    REQUIRE(minor_major_nine.size() == 5);
    REQUIRE(minor_major_nine[1] == 3);
    REQUIRE(minor_major_nine[3] == 11);
    REQUIRE(minor_major_nine.back() == 14);

    const auto thirteenth = chord_intervals(ChordQuality::dominant13);
    REQUIRE(thirteenth.size() == 6);
    REQUIRE(thirteenth.back() == 21);
}

TEST_CASE("Jazz chord symbols parse without ambiguity", "[music][chord][jazz]") {
    const auto sus = parse_chord("C7sus4");
    REQUIRE(sus.has_value());
    REQUIRE(sus->quality() == ChordQuality::dominant7sus4);

    const auto altered = parse_chord("G7#9");
    REQUIRE(altered.has_value());
    REQUIRE(altered->quality() == ChordQuality::dominant7sharp9);

    const auto thirteenth = parse_chord("F13");
    REQUIRE(thirteenth.has_value());
    REQUIRE(thirteenth->quality() == ChordQuality::dominant13);

    const auto augmented = parse_chord("C7#5");
    REQUIRE(augmented.has_value());
    REQUIRE(augmented->quality() == ChordQuality::dominant7sharp5);

    const auto lydian_dominant = parse_chord("Cmaj7#11");
    REQUIRE(lydian_dominant.has_value());
    REQUIRE(lydian_dominant->quality() == ChordQuality::major7sharp11);

    const auto minor_major = parse_chord("CmMaj9");
    REQUIRE(minor_major.has_value());
    REQUIRE(minor_major->quality() == ChordQuality::minorMajor9);
}
