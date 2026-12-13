#include "selfsynth/music/theory.hpp"
#include "selfsynth/music/voicing.hpp"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using namespace selfsynth::music;

namespace {

auto note(int midi) -> Note {
    return *Note::from_midi(midi);
}

} // namespace

TEST_CASE("Voicing rejects empty and non-ascending note lists", "[music][voicing]") {
    REQUIRE(Voicing::from_notes({}) == std::nullopt);
    REQUIRE(Voicing::from_notes({note(64), note(60)}) == std::nullopt);
    REQUIRE(Voicing::from_notes({note(60), note(60)}) == std::nullopt);
}

TEST_CASE("Voicing exposes its span and extremes", "[music][voicing]") {
    const auto voicing = Voicing::from_notes({note(60), note(64), note(67)});
    REQUIRE(voicing.has_value());
    REQUIRE(voicing->size() == 3);
    REQUIRE(voicing->lowest().midi() == 60);
    REQUIRE(voicing->highest().midi() == 67);
    REQUIRE(voicing->span() == 7);
}

TEST_CASE("Voicing transposition preserves shape", "[music][voicing]") {
    const auto voicing = Voicing::from_notes({note(60), note(64), note(67)});
    REQUIRE(voicing.has_value());

    const auto moved = voicing->transposed(Interval{2});
    REQUIRE(moved.has_value());
    REQUIRE(moved->notes()[0].midi() == 62);
    REQUIRE(moved->notes()[1].midi() == 66);
    REQUIRE(moved->notes()[2].midi() == 69);

    const auto top = Voicing::from_notes({note(126), note(127)});
    REQUIRE(top.has_value());
    REQUIRE(top->transposed(Interval{2}) == std::nullopt);
}

TEST_CASE("Voice-leading distance sums nearest-note motion", "[music][voicing]") {
    const auto from = Voicing::from_notes({note(60), note(64), note(67)});
    const auto to = Voicing::from_notes({note(62), note(65), note(69)});
    REQUIRE(from.has_value());
    REQUIRE(to.has_value());

    REQUIRE(voice_leading_distance(*from, *to) == 5);
    REQUIRE(voice_leading_distance(*from, *from) == 0);
}

TEST_CASE("Voice_chord chooses an inversion close to the previous chord", "[music][voicing]") {
    const auto previous = chord_to_notes(Chord{PitchClass::c, ChordQuality::major}, 60);
    REQUIRE(previous.has_value());

    const auto next = voice_chord(Chord{PitchClass::g, ChordQuality::major}, 48, 84, &*previous);
    REQUIRE(next.has_value());
    REQUIRE(next->lowest().midi() >= 48);
    REQUIRE(next->highest().midi() <= 84);
    REQUIRE(voice_leading_distance(*previous, *next) <= 3);

    const auto naive = chord_to_notes(Chord{PitchClass::g, ChordQuality::major}, 48);
    REQUIRE(naive.has_value());
    REQUIRE(voice_leading_distance(*previous, *next) <= voice_leading_distance(*previous, *naive));
}

TEST_CASE("Voice_chord keeps a slash bass in the bass", "[music][voicing]") {
    const auto voiced =
        voice_chord(Chord{PitchClass::c, ChordQuality::major, PitchClass::e}, 48, 84);
    REQUIRE(voiced.has_value());
    REQUIRE(static_cast<int>(voiced->notes().front().midi()) % 12 ==
            static_cast<int>(PitchClass::e));
}

TEST_CASE("Styled voicings stay bounded and preserve the chord", "[music][voicing]") {
    const auto chord = Chord{PitchClass::c, ChordQuality::major7};
    const auto base = voice_chord(chord, 48, 84);
    REQUIRE(base.has_value());

    const auto close = voice_chord_styled(chord, 48, 84, VoicingStyle::close);
    REQUIRE(close == base);
    REQUIRE(voicing_style_count == 5);

    for (const auto style : {VoicingStyle::close, VoicingStyle::open, VoicingStyle::drop2,
                             VoicingStyle::drop3, VoicingStyle::rootless}) {
        const auto styled = voice_chord_styled(chord, 48, 84, style);
        REQUIRE(styled.has_value());
        REQUIRE(styled->lowest().midi() >= 48);
        REQUIRE(styled->highest().midi() <= 84);
        REQUIRE(styled->span() <= 24);
        REQUIRE_FALSE(voicing_style_name(style).empty());
        const auto again = voice_chord_styled(chord, 48, 84, style);
        REQUIRE(styled == again);
    }

    const auto open = voice_chord_styled(chord, 48, 84, VoicingStyle::open);
    REQUIRE(open.has_value());
    REQUIRE(open->span() >= base->span());

    const auto rootless = voice_chord_styled(chord, 48, 84, VoicingStyle::rootless);
    REQUIRE(rootless.has_value());
    REQUIRE(rootless->notes().size() + 1 == base->notes().size());
    for (const auto &note : rootless->notes()) {
        REQUIRE(note.pitch_class() != chord.root());
    }
}

TEST_CASE("Styled voicings reject an inverted register", "[music][voicing]") {
    const auto chord = Chord{PitchClass::c, ChordQuality::major};
    REQUIRE(voice_chord_styled(chord, 84, 48, VoicingStyle::open) == std::nullopt);
}

TEST_CASE("Voice_chord is deterministic and register-bounded", "[music][voicing]") {
    const auto previous = chord_to_notes(Chord{PitchClass::a, ChordQuality::minor7}, 55);
    REQUIRE(previous.has_value());

    const auto first = voice_chord(Chord{PitchClass::d, ChordQuality::minor7}, 48, 84, &*previous);
    const auto second = voice_chord(Chord{PitchClass::d, ChordQuality::minor7}, 48, 84, &*previous);
    REQUIRE(first.has_value());
    REQUIRE(first == second);
    REQUIRE(first->span() <= 24);
}

TEST_CASE("Voice_chord supports non-chord-tone slash basses such as F/G", "[music][voicing]") {
    const Chord fg{PitchClass::f, ChordQuality::major, PitchClass::g};
    const auto candidates = voicing_candidates(fg, 48, 84);
    REQUIRE_FALSE(candidates.empty());

    const auto voiced = voice_chord(fg, 48, 84);
    REQUIRE(voiced.has_value());
    REQUIRE(voiced->lowest().pitch_class() == PitchClass::g);
    REQUIRE(voiced->size() == 4);
    REQUIRE(voiced->span() <= 24);
}
