#include "selfsynth/music/arrangement.hpp"
#include "selfsynth/music/syncopation.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

using namespace selfsynth;
using namespace selfsynth::music;

namespace {

auto make_progression() -> Progression {
    std::vector<ChordEvent> events;
    events.push_back(ChordEvent{Chord{PitchClass::c, ChordQuality::major7}, 1, std::nullopt});
    events.push_back(ChordEvent{Chord{PitchClass::f, ChordQuality::major7}, 1, std::nullopt});
    events.push_back(ChordEvent{Chord{PitchClass::g, ChordQuality::dominant7}, 1, std::nullopt});
    return Progression{Key{PitchClass::c, Mode::major}, std::move(events)};
}

auto count_part(const BarArrangement &bar, ArrangementPart part) -> int {
    int count = 0;
    for (const auto &hit : bar.notes()) {
        if (hit.part == part) {
            ++count;
        }
    }
    return count;
}

auto count_drum(const BarArrangement &bar, DrumVoice voice) -> int {
    int count = 0;
    for (const auto &hit : bar.drums()) {
        if (hit.voice == voice) {
            ++count;
        }
    }
    return count;
}

auto has_note(const BarArrangement &bar, ArrangementPart part, int step, int midi) -> bool {
    for (const auto &hit : bar.notes()) {
        if (hit.part == part && hit.step == step && hit.midi == midi) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("Every part plays in every bar", "[music][arrangement]") {
    const auto progression = make_progression();
    const auto &events = progression.events();

    const auto bar = arrange_bar(events[0], &events[1], 0, Groove{});

    REQUIRE_FALSE(bar.empty());
    REQUIRE(count_part(bar, ArrangementPart::pad) >= 3);
    REQUIRE(count_part(bar, ArrangementPart::keys) >= 3);
    REQUIRE(count_part(bar, ArrangementPart::bass) >= 3);
    REQUIRE(count_part(bar, ArrangementPart::lead) >= 5);
    REQUIRE(count_part(bar, ArrangementPart::guitar) >= 4);
    REQUIRE(count_part(bar, ArrangementPart::strings) >= 3);

    REQUIRE(count_drum(bar, DrumVoice::kick) >= 3);
    REQUIRE(count_drum(bar, DrumVoice::snare) >= 2);
    REQUIRE(count_drum(bar, DrumVoice::hat) >= 6);

    // Steps must stay on the bar grid, and velocities must be usable.
    for (const auto &hit : bar.notes()) {
        REQUIRE(hit.step >= 0);
        REQUIRE(hit.step < 16);
        REQUIRE(hit.velocity > 0.0F);
        REQUIRE(hit.velocity <= 1.0F);
        REQUIRE(hit.midi >= 0);
        REQUIRE(hit.midi <= 127);
    }
    for (const auto &hit : bar.drums()) {
        REQUIRE(hit.step >= 0);
        REQUIRE(hit.step < 16);
    }
}

TEST_CASE("The bass approaches the next chord by a semitone", "[music][arrangement]") {
    const auto progression = make_progression();
    const auto &events = progression.events();

    // Cmaj7 -> Fmaj7: the approach into F is E.
    const auto bar = arrange_bar(events[0], &events[1], 0, Groove{});
    const auto target = 36 + static_cast<int>(events[1].chord.root());
    REQUIRE(has_note(bar, ArrangementPart::bass, 14, target - 1));

    // The pad and strings are voiced from the *current* chord.
    REQUIRE(has_note(bar, ArrangementPart::pad, 0, 60 + static_cast<int>(events[0].chord.root())));
}

TEST_CASE("A known key keeps the bass approach inside the scale", "[music][arrangement]") {
    const auto key = Key{PitchClass::c, Mode::major};

    // Cmaj7 -> Gmaj7: E is in C major, but F# is not; the arranger must pick F.
    std::vector<ChordEvent> target_events;
    target_events.push_back(
        ChordEvent{Chord{PitchClass::c, ChordQuality::major7}, 1, std::nullopt});
    target_events.push_back(
        ChordEvent{Chord{PitchClass::g, ChordQuality::major7}, 1, std::nullopt});
    const auto bar = arrange_bar(target_events[0], &target_events[1], 0, Groove{}, &key);
    REQUIRE(has_note(bar, ArrangementPart::bass, 14, 43 - 2));
}

TEST_CASE("The motif changes bar to bar and repeats after three", "[music][arrangement]") {
    const auto progression = make_progression();
    const auto &events = progression.events();

    const auto first = arrange_bar(events[0], &events[1], 0, Groove{});
    const auto second = arrange_bar(events[0], &events[1], 1, Groove{});
    const auto fourth = arrange_bar(events[0], &events[1], 3, Groove{});

    const auto lead_steps = [](const BarArrangement &bar) {
        std::vector<int> steps;
        for (const auto &hit : bar.notes()) {
            if (hit.part == ArrangementPart::lead) {
                steps.push_back(hit.step);
            }
        }
        return steps;
    };

    REQUIRE(lead_steps(first) != lead_steps(second));
    // Bar 3 uses the first rhythmic cell again (the 3-bar motif repeats).
    REQUIRE(lead_steps(first).front() == lead_steps(fourth).front());
}

TEST_CASE("Swing, push and laid-back move the grid", "[music][arrangement]") {
    const auto progression = make_progression();
    const auto &events = progression.events();

    const auto straight = arrange_bar(events[0], &events[1], 0, Groove{});
    Groove shuffled;
    shuffled.swing = 1;
    const auto swung = arrange_bar(events[0], &events[1], 0, shuffled);

    const auto hat_steps = [](const BarArrangement &bar) {
        std::vector<int> steps;
        for (const auto &hit : bar.drums()) {
            if (hit.voice == DrumVoice::hat) {
                steps.push_back(hit.step);
            }
        }
        return steps;
    };
    REQUIRE(hat_steps(straight) != hat_steps(swung));

    Groove pushed;
    pushed.push = 1;
    const auto pushed_bar = arrange_bar(events[0], &events[1], 0, pushed);
    bool anticipated = false;
    for (const auto &hit : pushed_bar.drums()) {
        if (hit.voice == DrumVoice::kick && hit.step == 15) {
            anticipated = true;
        }
    }
    REQUIRE(anticipated);

    Groove late;
    late.laid_back = 1;
    const auto late_bar = arrange_bar(events[0], &events[1], 0, late);
    bool backbeat_late = false;
    for (const auto &hit : late_bar.drums()) {
        if (hit.voice == DrumVoice::snare && hit.step == 13) {
            backbeat_late = true;
        }
    }
    REQUIRE(backbeat_late);
}

TEST_CASE("Styled arrangement gates layers by energy and stays bounded",
          "[music][arrangement][style]") {
    const auto progression = make_progression();
    const auto &events = progression.events();

    auto low = arrangement_options(PlayStyle::straight);
    low.energy = 10;
    low.density = 20;
    auto high = low;
    high.energy = 90;
    high.density = 100;

    const auto low_bar = arrange_bar_styled(events[0], &events[1], 0, low);
    const auto high_bar = arrange_bar_styled(events[0], &events[1], 0, high);
    REQUIRE_FALSE(low_bar.empty());
    REQUIRE(low_bar.drums().empty());
    REQUIRE_FALSE(high_bar.drums().empty());
    REQUIRE(high_bar.notes().size() > low_bar.notes().size());

    for (const auto &hit : high_bar.notes()) {
        REQUIRE(hit.step >= 0);
        REQUIRE(hit.step < 16);
        REQUIRE(hit.midi >= 0);
        REQUIRE(hit.midi <= 127);
        REQUIRE(hit.velocity > 0.0F);
        REQUIRE(hit.velocity <= 1.0F);
    }
    for (const auto &hit : high_bar.drums()) {
        REQUIRE(hit.step >= 0);
        REQUIRE(hit.step < 16);
    }
    REQUIRE(high_bar.notes().size() <= static_cast<std::size_t>(BarArrangement::max_notes));
    REQUIRE(high_bar.drums().size() <= static_cast<std::size_t>(BarArrangement::max_drums));
}

TEST_CASE("Dilla comping is more syncopated than a straight bar",
          "[music][arrangement][style][syncopation]") {
    const auto progression = make_progression();
    const auto &events = progression.events();

    auto straight = arrangement_options(PlayStyle::straight);
    straight.energy = 80;
    straight.density = 100;
    auto dilla = arrangement_options(PlayStyle::dilla);
    dilla.energy = 80;
    dilla.density = 100;

    const auto straight_bar = arrange_bar_styled(events[0], &events[1], 0, straight);
    const auto dilla_bar = arrange_bar_styled(events[0], &events[1], 0, dilla);
    const auto straight_score = bar_syncopation(straight_bar);
    const auto dilla_score = bar_syncopation(dilla_bar);

    REQUIRE(dilla.syncopation_target >= 70);
    REQUIRE(straight_score.index == 0);
    REQUIRE(dilla_score.index > straight_score.index);
}

TEST_CASE("Styled arrangement is deterministic", "[music][arrangement][style]") {
    const auto progression = make_progression();
    const auto &events = progression.events();
    const auto options = arrangement_options(PlayStyle::laid_back);

    const auto first = arrange_bar_styled(events[0], &events[1], 2, options);
    const auto again = arrange_bar_styled(events[0], &events[1], 2, options);
    REQUIRE(first.notes().size() == again.notes().size());
    REQUIRE(first.drums().size() == again.drums().size());
    for (std::size_t index = 0; index < first.notes().size(); ++index) {
        REQUIRE(first.notes()[index].midi == again.notes()[index].midi);
        REQUIRE(first.notes()[index].step == again.notes()[index].step);
        REQUIRE(first.notes()[index].part == again.notes()[index].part);
        REQUIRE(first.notes()[index].velocity == again.notes()[index].velocity);
    }
    for (std::size_t index = 0; index < first.drums().size(); ++index) {
        REQUIRE(first.drums()[index].voice == again.drums()[index].voice);
        REQUIRE(first.drums()[index].step == again.drums()[index].step);
    }
}

TEST_CASE("Arrangement is deterministic and bounded", "[music][arrangement]") {
    const auto progression = make_progression();
    const auto &events = progression.events();

    Groove groove;
    groove.swing = 1;
    groove.push = 1;
    groove.laid_back = 1;

    const auto first = arrange_bar(events[2], nullptr, 7, groove);
    const auto again = arrange_bar(events[2], nullptr, 7, groove);
    REQUIRE(first.notes().size() == again.notes().size());
    REQUIRE(first.drums().size() == again.drums().size());
    for (std::size_t index = 0; index < first.notes().size(); ++index) {
        REQUIRE(first.notes()[index].midi == again.notes()[index].midi);
        REQUIRE(first.notes()[index].step == again.notes()[index].step);
        REQUIRE(first.notes()[index].part == again.notes()[index].part);
    }

    REQUIRE(first.notes().size() <= static_cast<std::size_t>(BarArrangement::max_notes));
    REQUIRE(first.drums().size() <= static_cast<std::size_t>(BarArrangement::max_drums));
}

TEST_CASE("Arrangement bass honours slash bass and diminished fifths, and styled voicings apply",
          "[music][arrangement][style]") {
    const ChordEvent slash{Chord{PitchClass::f, ChordQuality::major, PitchClass::g}, 1,
                           std::nullopt};
    const auto slash_bar = arrange_bar(slash, nullptr, 0, Groove{});
    REQUIRE(has_note(slash_bar, ArrangementPart::bass, 0, 36 + static_cast<int>(PitchClass::g)));

    const ChordEvent dim{Chord{PitchClass::b, ChordQuality::halfDiminished7}, 1, std::nullopt};
    const auto dim_bar = arrange_bar(dim, nullptr, 0, Groove{});
    REQUIRE(has_note(dim_bar, ArrangementPart::bass, 8, 36 + static_cast<int>(PitchClass::b) + 6));

    // Even when event.voicing is populated, Dilla's rootless keys style must omit the root.
    const auto voiced = Voicing::from_notes({*Note::from_midi(60), *Note::from_midi(64),
                                             *Note::from_midi(67), *Note::from_midi(71)});
    REQUIRE(voiced.has_value());
    const ChordEvent populated{Chord{PitchClass::c, ChordQuality::major7}, 1, voiced};
    auto dilla = arrangement_options(PlayStyle::dilla);
    dilla.energy = 80;
    dilla.density = 100;
    const auto dilla_bar = arrange_bar_styled(populated, nullptr, 0, dilla);
    for (const auto &hit : dilla_bar.notes()) {
        if (hit.part == ArrangementPart::keys) {
            REQUIRE(hit.midi % 12 != static_cast<int>(PitchClass::c));
        }
    }
}
