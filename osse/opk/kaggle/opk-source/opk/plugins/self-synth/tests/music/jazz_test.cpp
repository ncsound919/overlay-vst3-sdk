#include "selfsynth/music/jazz.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

using namespace selfsynth::music;

namespace {

auto key(PitchClass tonic, Mode mode) -> Key {
    return Key{tonic, mode};
}

auto roots(const Progression &progression) -> std::vector<PitchClass> {
    std::vector<PitchClass> result;
    result.reserve(progression.events().size());
    for (const auto &event : progression.events()) {
        result.push_back(event.chord.root());
    }
    return result;
}

auto qualities(const Progression &progression) -> std::vector<ChordQuality> {
    std::vector<ChordQuality> result;
    result.reserve(progression.events().size());
    for (const auto &event : progression.events()) {
        result.push_back(event.chord.quality());
    }
    return result;
}

} // namespace

TEST_CASE("Tritone substitution moves a dominant by six semitones", "[music][jazz]") {
    const auto substituted =
        jazz::tritone_substitute(Chord{PitchClass::g, ChordQuality::dominant7});
    REQUIRE(substituted.has_value());
    REQUIRE(substituted->root() == PitchClass::cSharp);
    REQUIRE(substituted->quality() == ChordQuality::dominant7);

    REQUIRE(jazz::tritone_substitute(Chord{PitchClass::c, ChordQuality::major7}) == std::nullopt);
    REQUIRE(jazz::tritone_substitute(Chord{PitchClass::c, ChordQuality::minor7}) == std::nullopt);
}

TEST_CASE("Tritone substitution preserves guide tones", "[music][jazz]") {
    const auto original = jazz::guide_tones(Chord{PitchClass::g, ChordQuality::dominant7});
    const auto substitute = jazz::tritone_substitute(Chord{PitchClass::g, ChordQuality::dominant7});
    REQUIRE(original.has_value());
    REQUIRE(substitute.has_value());

    const auto substituted = jazz::guide_tones(*substitute);
    REQUIRE(substituted.has_value());
    REQUIRE(original->size() == 2);
    REQUIRE(substituted->size() == 2);

    std::array<int, 2> original_classes{};
    std::array<int, 2> substituted_classes{};
    for (std::size_t index = 0; index < 2; ++index) {
        original_classes[index] = original->notes()[index].midi() % 12;
        substituted_classes[index] = substituted->notes()[index].midi() % 12;
    }
    std::sort(original_classes.begin(), original_classes.end());
    std::sort(substituted_classes.begin(), substituted_classes.end());
    REQUIRE(original_classes == substituted_classes);
}

TEST_CASE("Progression tritone substitution only rewrites dominants", "[music][jazz]") {
    const Progression progression{
        key(PitchClass::c, Mode::major),
        {ChordEvent{Chord{PitchClass::c, ChordQuality::major7}, 2, std::nullopt},
         ChordEvent{Chord{PitchClass::g, ChordQuality::dominant7}, 2, std::nullopt}}};

    const auto substituted = jazz::tritone_substitute(progression);
    REQUIRE(substituted.events().size() == 2);
    REQUIRE(substituted.events()[0].chord.root() == PitchClass::c);
    REQUIRE(substituted.events()[0].chord.quality() == ChordQuality::major7);
    REQUIRE(substituted.events()[0].bars == 2);
    REQUIRE(substituted.events()[1].chord.root() == PitchClass::cSharp);
    REQUIRE(substituted.events()[1].bars == 2);
}

TEST_CASE("Secondary dominants resolve to their target degree", "[music][jazz]") {
    const auto c_major = key(PitchClass::c, Mode::major);

    const auto of_two = jazz::secondary_dominant(c_major, 2);
    REQUIRE(of_two.has_value());
    REQUIRE(of_two->root() == PitchClass::a);
    REQUIRE(of_two->quality() == ChordQuality::dominant7);

    const auto of_one = jazz::secondary_dominant(c_major, 1);
    REQUIRE(of_one.has_value());
    REQUIRE(of_one->root() == PitchClass::g);

    REQUIRE(jazz::secondary_dominant(c_major, 0) == std::nullopt);
    REQUIRE(jazz::secondary_dominant(c_major, 8) == std::nullopt);
}

TEST_CASE("Guide tones pick the third and seventh", "[music][jazz]") {
    const auto dominant = jazz::guide_tones(Chord{PitchClass::g, ChordQuality::dominant7}, 60);
    REQUIRE(dominant.has_value());
    REQUIRE(dominant->size() == 2);
    REQUIRE(dominant->notes()[0].pitch_class() == PitchClass::b);
    REQUIRE(dominant->notes()[1].pitch_class() == PitchClass::f);

    const auto major = jazz::guide_tones(Chord{PitchClass::c, ChordQuality::major7}, 60);
    REQUIRE(major.has_value());
    REQUIRE(major->notes()[0].pitch_class() == PitchClass::e);
    REQUIRE(major->notes()[1].pitch_class() == PitchClass::b);

    REQUIRE(jazz::guide_tones(Chord{PitchClass::c, ChordQuality::major}, 60) == std::nullopt);
}

TEST_CASE("ii-V-I uses major-key qualities", "[music][jazz]") {
    const auto progression = jazz::two_five_one(key(PitchClass::c, Mode::major));

    REQUIRE(progression.bars() == 4);
    REQUIRE(roots(progression) ==
            std::vector<PitchClass>{PitchClass::d, PitchClass::g, PitchClass::c});
    REQUIRE(qualities(progression) == std::vector<ChordQuality>{ChordQuality::minor7,
                                                                ChordQuality::dominant7,
                                                                ChordQuality::major7});
    REQUIRE(progression.events()[2].bars == 2);
}

TEST_CASE("ii-V-I uses minor-key qualities", "[music][jazz]") {
    jazz::TwoFiveOneOptions options;
    options.minor = true;
    const auto progression = jazz::two_five_one(key(PitchClass::a, Mode::naturalMinor), options);

    REQUIRE(roots(progression) ==
            std::vector<PitchClass>{PitchClass::b, PitchClass::e, PitchClass::a});
    REQUIRE(qualities(progression) == std::vector<ChordQuality>{ChordQuality::halfDiminished7,
                                                                ChordQuality::dominant7,
                                                                ChordQuality::minorMajor7});
}

TEST_CASE("Backdoor ii-V targets the tonic from bVII", "[music][jazz]") {
    const auto progression = jazz::backdoor_two_five(key(PitchClass::c, Mode::major));

    REQUIRE(progression.bars() == 4);
    REQUIRE(roots(progression) ==
            std::vector<PitchClass>{PitchClass::f, PitchClass::aSharp, PitchClass::c});
    REQUIRE(qualities(progression) == std::vector<ChordQuality>{ChordQuality::minor7,
                                                                ChordQuality::dominant7,
                                                                ChordQuality::major7});
}

TEST_CASE("Twelve-bar blues follows the quick-change form", "[music][jazz]") {
    const auto progression = jazz::twelve_bar_blues(key(PitchClass::c, Mode::major));

    REQUIRE(progression.bars() == 12);
    REQUIRE(progression.events().size() == 12);
    REQUIRE(progression.events()[0].chord.root() == PitchClass::c);
    REQUIRE(progression.events()[0].chord.quality() == ChordQuality::dominant7);
    REQUIRE(progression.events()[1].chord.root() == PitchClass::f);
    REQUIRE(progression.events()[8].chord.quality() == ChordQuality::minor7);
    REQUIRE(progression.events()[8].chord.root() == PitchClass::d);
    REQUIRE(progression.events()[9].chord.root() == PitchClass::g);
    REQUIRE(progression.events()[11].chord.root() == PitchClass::a);
}

TEST_CASE("Rhythm changes A and B sections match the standard", "[music][jazz]") {
    const auto c_major = key(PitchClass::c, Mode::major);

    const auto a = jazz::rhythm_changes_a(c_major);
    REQUIRE(a.bars() == 8);
    REQUIRE(roots(a) == std::vector<PitchClass>{PitchClass::c, PitchClass::a, PitchClass::d,
                                                PitchClass::g, PitchClass::c, PitchClass::a,
                                                PitchClass::d, PitchClass::g});

    const auto b = jazz::rhythm_changes_b(c_major);
    REQUIRE(b.bars() == 8);
    REQUIRE(roots(b) == std::vector<PitchClass>{PitchClass::e, PitchClass::a, PitchClass::d,
                                                PitchClass::g, PitchClass::e, PitchClass::a,
                                                PitchClass::d, PitchClass::g});
    for (const auto quality : qualities(b)) {
        REQUIRE(quality == ChordQuality::dominant7);
    }
}

TEST_CASE("Full rhythm changes are AABA", "[music][jazz]") {
    const auto progression = jazz::rhythm_changes(key(PitchClass::c, Mode::major));

    REQUIRE(progression.bars() == 32);
    REQUIRE(progression.events().size() == 32);

    const auto &events = progression.events();
    REQUIRE(events[0].chord.root() == events[8].chord.root());
    REQUIRE(events[0].chord.quality() == events[8].chord.quality());
    REQUIRE(events[16].chord.root() == PitchClass::e);
    REQUIRE(events[24].chord.root() == events[0].chord.root());
}

TEST_CASE("Guide tones handle diminished7 and minor blues uses half-diminished ii",
          "[music][jazz]") {
    const auto dim7 = jazz::guide_tones(Chord{PitchClass::b, ChordQuality::diminished7}, 60);
    REQUIRE(dim7.has_value());
    REQUIRE(dim7->size() == 2);
    REQUIRE(dim7->notes()[0].pitch_class() == PitchClass::d);
    REQUIRE(dim7->notes()[1].pitch_class() == PitchClass::gSharp);
    REQUIRE(jazz::guide_tones(Chord{PitchClass::c, ChordQuality::major6}, 60) == std::nullopt);

    const auto minor_blues = jazz::twelve_bar_blues(key(PitchClass::a, Mode::naturalMinor));
    REQUIRE(minor_blues.events()[0].chord.quality() == ChordQuality::minor7);
    REQUIRE(minor_blues.events()[8].chord.quality() == ChordQuality::halfDiminished7);

    const auto minor_rhythm = jazz::rhythm_changes_a(key(PitchClass::a, Mode::naturalMinor));
    REQUIRE(minor_rhythm.events()[0].chord.quality() == ChordQuality::minor7);
    REQUIRE(minor_rhythm.events()[2].chord.quality() == ChordQuality::halfDiminished7);
}
