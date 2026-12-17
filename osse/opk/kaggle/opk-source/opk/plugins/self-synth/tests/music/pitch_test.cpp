#include "selfsynth/music/pitch.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace selfsynth::music;

TEST_CASE("Pitch classes have canonical names", "[music][pitch]") {
    REQUIRE(pitch_class_name(PitchClass::c) == "C");
    REQUIRE(pitch_class_name(PitchClass::cSharp) == "C#");
    REQUIRE(pitch_class_name(PitchClass::b) == "B");
}

TEST_CASE("Pitch classes parse sharps, flats and case", "[music][pitch]") {
    REQUIRE(parse_pitch_class("C") == PitchClass::c);
    REQUIRE(parse_pitch_class("c#") == PitchClass::cSharp);
    REQUIRE(parse_pitch_class("Db") == PitchClass::cSharp);
    REQUIRE(parse_pitch_class("Bb") == PitchClass::aSharp);
    REQUIRE(parse_pitch_class("H") == std::nullopt);
    REQUIRE(parse_pitch_class("") == std::nullopt);
    REQUIRE(parse_pitch_class("C##") == std::nullopt);
}

TEST_CASE("Transposing pitch classes wraps both directions", "[music][pitch]") {
    REQUIRE(transpose_pitch_class(PitchClass::b, 1) == PitchClass::c);
    REQUIRE(transpose_pitch_class(PitchClass::c, -1) == PitchClass::b);
    REQUIRE(transpose_pitch_class(PitchClass::c, 12) == PitchClass::c);
    REQUIRE(transpose_pitch_class(PitchClass::c, -13) == PitchClass::b);
}

TEST_CASE("Note validates MIDI range", "[music][pitch]") {
    REQUIRE(Note::from_midi(-1) == std::nullopt);
    REQUIRE(Note::from_midi(128) == std::nullopt);
    REQUIRE(Note::from_midi(60).has_value());
}

TEST_CASE("Note derives pitch class, octave and frequency", "[music][pitch]") {
    const auto a4 = Note::from_midi(69);
    REQUIRE(a4.has_value());
    REQUIRE(a4->pitch_class() == PitchClass::a);
    REQUIRE(a4->octave() == 4);
    REQUIRE(a4->frequency() == Catch::Approx(440.0));

    const auto c4 = Note::from_midi(60);
    REQUIRE(c4.has_value());
    REQUIRE(c4->pitch_class() == PitchClass::c);
    REQUIRE(c4->octave() == 4);
}

TEST_CASE("Transposing a note outside MIDI range is rejected", "[music][pitch]") {
    const auto note = Note::from_midi(127);
    REQUIRE(note.has_value());
    REQUIRE(transpose_note(*note, Interval{1}) == std::nullopt);

    const auto zero = Note::from_midi(0);
    REQUIRE(zero.has_value());
    REQUIRE(transpose_note(*zero, Interval{-1}) == std::nullopt);
}
