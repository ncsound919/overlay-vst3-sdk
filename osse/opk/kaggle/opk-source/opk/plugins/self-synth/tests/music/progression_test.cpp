#include "selfsynth/music/serialization.hpp"
#include "selfsynth/music/theory.hpp"

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>

using namespace selfsynth::music;

namespace {

auto make_progression() -> Progression {
    return Progression{
        Key{PitchClass::c, Mode::major},
        {ChordEvent{Chord{PitchClass::c, ChordQuality::major7}, 2, std::nullopt},
         ChordEvent{Chord{PitchClass::a, ChordQuality::minor7}, 2, std::nullopt}}};
}

} // namespace

TEST_CASE("Progression computes total bars", "[music][progression]") {
    const auto progression = make_progression();
    REQUIRE(progression.bars() == 4);
    REQUIRE(progression.events().size() == 2);
}

TEST_CASE("Progression rejects empty and zero-bar events", "[music][progression]") {
    REQUIRE_THROWS_AS(Progression(Key{PitchClass::c, Mode::major}, {}), std::invalid_argument);
    REQUIRE_THROWS_AS(
        Progression(Key{PitchClass::c, Mode::major},
                    {ChordEvent{Chord{PitchClass::c, ChordQuality::major}, 0, std::nullopt}}),
        std::invalid_argument);
}

TEST_CASE("Progression serializes to the stable format", "[music][progression]") {
    const auto text = serialize(make_progression());
    REQUIRE(text == "selfsynth.progression.v1\n"
                    "key=C:major\n"
                    "event=Cmaj7:2\n"
                    "event=Am7:2\n");
}

TEST_CASE("Progression round-trips losslessly", "[music][progression]") {
    const auto original = make_progression();
    const auto parsed = deserialize(serialize(original));
    REQUIRE(parsed.has_value());
    REQUIRE(*parsed == original);
}

TEST_CASE("Voicings survive serialization", "[music][progression]") {
    const auto c = *Note::from_midi(60);
    const auto e = *Note::from_midi(64);
    const auto g = *Note::from_midi(67);
    const auto voicing = *Voicing::from_notes({c, e, g});

    const Progression original{Key{PitchClass::c, Mode::major},
                               {ChordEvent{Chord{PitchClass::c, ChordQuality::major}, 1, voicing}}};

    const auto text = serialize(original);
    REQUIRE(text.find("event=C:1:60,64,67\n") != std::string::npos);

    const auto parsed = deserialize(text);
    REQUIRE(parsed.has_value());
    REQUIRE(*parsed == original);
}

TEST_CASE("Deserializer rejects malformed input", "[music][progression]") {
    REQUIRE(deserialize("") == std::nullopt);
    REQUIRE(deserialize("wrong.header\nkey=C:major\nevent=C:1\n") == std::nullopt);
    REQUIRE(deserialize("selfsynth.progression.v1\nkey=C:major\n") == std::nullopt);
    REQUIRE(deserialize("selfsynth.progression.v1\nkey=C:major\nevent=C:0\n") == std::nullopt);
    REQUIRE(deserialize("selfsynth.progression.v1\nkey=C:major\nevent=H:1\n") == std::nullopt);
}

TEST_CASE("Chord-to-notes builds an ascending close voicing", "[music][theory]") {
    const auto voicing = chord_to_notes(Chord{PitchClass::c, ChordQuality::major7}, 60);
    REQUIRE(voicing.has_value());
    REQUIRE(voicing->size() == 4);
    REQUIRE(voicing->notes()[0].midi() == 60);
    REQUIRE(voicing->notes()[1].midi() == 64);
    REQUIRE(voicing->notes()[2].midi() == 67);
    REQUIRE(voicing->notes()[3].midi() == 71);
}

TEST_CASE("Roman numerals reflect degree and quality", "[music][theory]") {
    const Key c_major{PitchClass::c, Mode::major};
    REQUIRE(roman_numeral(Chord{PitchClass::c, ChordQuality::major}, c_major) == "I");
    REQUIRE(roman_numeral(Chord{PitchClass::d, ChordQuality::minor7}, c_major) == "ii7");
    REQUIRE(roman_numeral(Chord{PitchClass::g, ChordQuality::dominant7}, c_major) == "V7");
    REQUIRE(roman_numeral(Chord{PitchClass::f, ChordQuality::major7}, c_major) == "IVmaj7");
    REQUIRE(roman_numeral(Chord{PitchClass::cSharp, ChordQuality::major}, c_major) == "?C#");
}

TEST_CASE("Transposition moves every root and the key", "[music][theory]") {
    const auto original = make_progression();
    const auto moved = transpose(original, Interval{2});
    REQUIRE(moved.has_value());
    REQUIRE(moved->key().tonic() == PitchClass::d);
    REQUIRE(moved->events()[0].chord.root() == PitchClass::d);
    REQUIRE(moved->events()[1].chord.root() == PitchClass::b);
    REQUIRE(moved->bars() == original.bars());
}

TEST_CASE("Root motion is measured upward modulo an octave", "[music][theory]") {
    REQUIRE(root_motion(Chord{PitchClass::c, ChordQuality::major},
                        Chord{PitchClass::g, ChordQuality::major}) == 7);
    REQUIRE(root_motion(Chord{PitchClass::g, ChordQuality::major},
                        Chord{PitchClass::c, ChordQuality::major}) == 5);
    REQUIRE(root_motion(Chord{PitchClass::c, ChordQuality::major},
                        Chord{PitchClass::c, ChordQuality::major}) == 0);
}
