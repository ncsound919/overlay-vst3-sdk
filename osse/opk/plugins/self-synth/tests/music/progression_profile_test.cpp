#include "selfsynth/music/progression_profile.hpp"
#include "selfsynth/music/theory.hpp"

#include <catch2/catch_test_macros.hpp>

#include <initializer_list>
#include <vector>

using namespace selfsynth;

using namespace selfsynth::music;

namespace {

auto event(PitchClass root, ChordQuality quality) -> ChordEvent {
    return ChordEvent{Chord{root, quality}, 1, std::nullopt};
}

auto progression(Key key, std::initializer_list<ChordEvent> events) -> Progression {
    return Progression{key, std::vector<ChordEvent>{events}};
}

auto tonic_progression() -> Progression {
    return progression(Key{PitchClass::c, Mode::major},
                       {event(PitchClass::c, ChordQuality::major7),
                        event(PitchClass::a, ChordQuality::minor7),
                        event(PitchClass::f, ChordQuality::major7),
                        event(PitchClass::g, ChordQuality::dominant7)});
}

} // namespace

TEST_CASE("Progression profiles expose relative harmonic features",
          "[music][progression][profile]") {
    const auto p = tonic_progression();
    const auto profile = profile_progression(p);

    REQUIRE(profile.events == 4);
    REQUIRE(profile.bars == 4);
    REQUIRE(profile.distinct_roots == 4);
    REQUIRE(profile.chromatic_roots == 0);
    REQUIRE(profile.repeated_roots == 0);
    REQUIRE(profile.degree_histogram[1] == 1);      // C, tonic
    REQUIRE(profile.degree_histogram[6] == 1);      // A, submediant
    REQUIRE(profile.degree_histogram[4] == 1);      // F, subdominant
    REQUIRE(profile.degree_histogram[5] == 1);      // G, dominant
    REQUIRE(profile.root_motion_histogram[9] == 1); // C -> A
    REQUIRE(profile.root_motion_histogram[8] == 1); // A -> F
    REQUIRE(profile.root_motion_histogram[2] == 1); // F -> G
    REQUIRE_FALSE(profile.roman_fingerprint.empty());
}

TEST_CASE("Transposed progressions keep the same relative profile",
          "[music][progression][profile]") {
    const auto original = tonic_progression();
    const auto transposed = transpose(original, Interval{2});
    REQUIRE(transposed.has_value());
    REQUIRE(progression_distance(original, *transposed) == 0);
    REQUIRE(progression_distance(profile_progression(original), profile_progression(*transposed)) ==
            0);
}

TEST_CASE("Chromatic roots and cadence strength change the distance",
          "[music][progression][profile]") {
    const auto chromatic = progression(Key{PitchClass::c, Mode::major},
                                       {event(PitchClass::c, ChordQuality::major),
                                        event(PitchClass::gSharp, ChordQuality::major),
                                        event(PitchClass::c, ChordQuality::major)});
    const auto chromatic_profile = profile_progression(chromatic);
    REQUIRE(chromatic_profile.chromatic_roots == 1);
    REQUIRE(chromatic_profile.degree_histogram[0] == 1);

    const auto cadence =
        progression(Key{PitchClass::c, Mode::major}, {event(PitchClass::g, ChordQuality::dominant7),
                                                      event(PitchClass::c, ChordQuality::major7)});
    const auto plagal =
        progression(Key{PitchClass::c, Mode::major}, {event(PitchClass::f, ChordQuality::major7),
                                                      event(PitchClass::c, ChordQuality::major7)});
    REQUIRE(profile_progression(cadence).cadence_strength == 2);
    REQUIRE(profile_progression(plagal).cadence_strength == 1);
}

TEST_CASE("Repeated roots and chord quality contribute to distinctness",
          "[music][progression][profile]") {
    const auto repeated =
        progression(Key{PitchClass::c, Mode::major}, {event(PitchClass::c, ChordQuality::major),
                                                      event(PitchClass::c, ChordQuality::major),
                                                      event(PitchClass::c, ChordQuality::major)});
    const auto profile = profile_progression(repeated);
    REQUIRE(profile.distinct_roots == 1);
    REQUIRE(profile.repeated_roots == 2);

    const auto major =
        progression(Key{PitchClass::c, Mode::major}, {event(PitchClass::c, ChordQuality::major)});
    const auto dominant = progression(Key{PitchClass::c, Mode::major},
                                      {event(PitchClass::c, ChordQuality::dominant7)});
    REQUIRE(progression_distance(major, dominant) > 0);
    REQUIRE(is_distinct(major, dominant));
    REQUIRE_FALSE(is_distinct(major, major));
}

TEST_CASE("Profile distance is deterministic and non-negative", "[music][progression][profile]") {
    const auto first = profile_progression(tonic_progression());
    const auto second = profile_progression(progression(
        Key{PitchClass::c, Mode::major},
        {event(PitchClass::c, ChordQuality::major), event(PitchClass::e, ChordQuality::minor7),
         event(PitchClass::a, ChordQuality::minor7), event(PitchClass::f, ChordQuality::major7)}));
    REQUIRE(progression_distance(first, first) == 0);
    REQUIRE(progression_distance(first, second) > 0);
    REQUIRE(progression_distance(first, second) == progression_distance(second, first));
}

TEST_CASE("Modal interchange, suggestions, and extended cadences work deterministically",
          "[music][theory][suggestions]") {
    const auto c_major = Key{PitchClass::c, Mode::major};
    const auto borrowed = borrowed_chords(c_major);
    REQUIRE_FALSE(borrowed.empty());
    const auto roots = modal_interchange_roots(c_major);
    REQUIRE(std::find(roots.begin(), roots.end(), PitchClass::aSharp) != roots.end());

    const auto backdoor =
        progression(c_major, {event(PitchClass::aSharp, ChordQuality::dominant7),
                              event(PitchClass::c, ChordQuality::major7)});
    const auto tritone_cadence =
        progression(c_major, {event(PitchClass::cSharp, ChordQuality::dominant7),
                              event(PitchClass::c, ChordQuality::major7)});
    REQUIRE(profile_progression(backdoor).cadence_strength == 1);
    REQUIRE(profile_progression(tritone_cadence).cadence_strength == 2);

    const auto v_chord = diatonic_chord(c_major, 5, true);
    REQUIRE(v_chord.has_value());
    REQUIRE(*v_chord == Chord{PitchClass::g, ChordQuality::dominant7});
    REQUIRE(chord_is_diatonic(c_major, *v_chord));

    const auto so_far = progression(c_major, {event(PitchClass::d, ChordQuality::minor7),
                                              event(PitchClass::g, ChordQuality::dominant7)});
    const auto suggestions = suggest_next_chords(c_major, &so_far, nullptr, true, 6);
    REQUIRE_FALSE(suggestions.empty());
    REQUIRE(suggestions.front().chord.root() == PitchClass::c);
}
