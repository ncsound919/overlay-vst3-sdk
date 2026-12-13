#include "selfsynth/music/key.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace selfsynth::music;

TEST_CASE("Major scale membership", "[music][key]") {
    const Key c_major{PitchClass::c, Mode::major};
    REQUIRE(c_major.contains(PitchClass::c));
    REQUIRE(c_major.contains(PitchClass::e));
    REQUIRE(c_major.contains(PitchClass::b));
    REQUIRE_FALSE(c_major.contains(PitchClass::cSharp));
    REQUIRE_FALSE(c_major.contains(PitchClass::fSharp));
}

TEST_CASE("Minor scale membership", "[music][key]") {
    const Key a_minor{PitchClass::a, Mode::naturalMinor};
    REQUIRE(a_minor.contains(PitchClass::a));
    REQUIRE(a_minor.contains(PitchClass::c));
    REQUIRE(a_minor.contains(PitchClass::g));
    REQUIRE_FALSE(a_minor.contains(PitchClass::gSharp));
}

TEST_CASE("Scale degrees are one-based and chromatic notes are zero", "[music][key]") {
    const Key c_major{PitchClass::c, Mode::major};
    REQUIRE(c_major.degree_of(PitchClass::c) == 1);
    REQUIRE(c_major.degree_of(PitchClass::d) == 2);
    REQUIRE(c_major.degree_of(PitchClass::b) == 7);
    REQUIRE(c_major.degree_of(PitchClass::cSharp) == 0);
}

TEST_CASE("Keys round-trip through their stable form", "[music][key]") {
    const Key key{PitchClass::fSharp, Mode::dorian};
    const auto text = key.to_string();
    REQUIRE(text == "F#:dorian");

    const auto parsed = parse_key(text);
    REQUIRE(parsed.has_value());
    REQUIRE(*parsed == key);
}

TEST_CASE("Invalid key text is rejected", "[music][key]") {
    REQUIRE(parse_key("C") == std::nullopt);
    REQUIRE(parse_key("H:major") == std::nullopt);
    REQUIRE(parse_key("C:unknown") == std::nullopt);
    REQUIRE(parse_key("") == std::nullopt);
}
