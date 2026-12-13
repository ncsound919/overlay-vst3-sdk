#include "selfsynth/generator/functional_model.hpp"
#include "selfsynth/generator/generator.hpp"
#include "selfsynth/harness/harness.hpp"
#include "selfsynth/music/serialization.hpp"
#include "selfsynth/session/editing.hpp"
#include "selfsynth/session/port.hpp"
#include "selfsynth/session/runner.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

using namespace selfsynth;

namespace {

auto make_preset(int bars) -> generator::Preset {
    generator::Preset preset;
    preset.bars = bars;
    preset.phrase_bars = bars;
    return preset;
}

struct Fixture {
    generator::FunctionalHarmonyModel model;
    generator::Generator generator;

    explicit Fixture(int bars = 4)
        : generator{model, harness::Harness::universal(), make_preset(bars)} {}
};

auto make_config(std::uint64_t seed) -> session::SessionConfig {
    session::SessionConfig config;
    config.id = "test-session";
    config.seed = seed;
    config.key = music::Key{music::PitchClass::c, music::Mode::major};
    config.tempo_bpm = 120.0;
    config.beats_per_bar = 4;
    config.lookahead = 2;
    return config;
}

auto count_kind(const std::vector<session::SessionEvent> &events,
                session::SessionEventKind kind) -> std::size_t {
    std::size_t count = 0;
    for (const auto &event : events) {
        if (event.kind == kind) {
            ++count;
        }
    }
    return count;
}

} // namespace

TEST_CASE("Feedback button names round-trip", "[session][feedback]") {
    for (std::uint8_t index = 0; index < taste::button_count; ++index) {
        const auto button = static_cast<taste::Button>(index);
        const auto parsed = taste::parse_button(taste::button_name(button));
        REQUIRE(parsed.has_value());
        REQUIRE(*parsed == button);
    }
    REQUIRE_FALSE(taste::parse_button("unknown").has_value());
}

TEST_CASE("Port-in blending interpolates every taste dimension", "[session][port]") {
    const taste::TasteBias imported{0.9, 0.1, 0.8, 0.4, 0.6, 0.2, 0.7, 0.5};
    const taste::TasteBias fresh{0.2, 0.8, 0.3, 0.0, 0.1, 0.9, 0.2, 0.7};

    const auto none = session::blend_taste(imported, fresh, 0.0);
    REQUIRE(none == fresh);

    const auto all = session::blend_taste(imported, fresh, 1.0);
    REQUIRE(all.harmonic_colour == Catch::Approx(imported.harmonic_colour));
    REQUIRE(all.root_motion == Catch::Approx(imported.root_motion));
    REQUIRE(all.chord_density == Catch::Approx(imported.chord_density));
    REQUIRE(all.key_lift == Catch::Approx(imported.key_lift));
    REQUIRE(all.swing == Catch::Approx(imported.swing));
    REQUIRE(all.brightness == Catch::Approx(imported.brightness));
    REQUIRE(all.width == Catch::Approx(imported.width));
    REQUIRE(all.temperature == Catch::Approx(imported.temperature));

    const auto half = session::blend_taste(imported, fresh, 0.7);
    REQUIRE(half.harmonic_colour == Catch::Approx(0.2 + (0.9 - 0.2) * 0.7));
    REQUIRE(half.chord_density == Catch::Approx(0.3 + (0.8 - 0.3) * 0.7));

    REQUIRE(session::blend_taste(imported, fresh, -2.0) == fresh);
    const auto clamped = session::blend_taste(imported, fresh, 3.0);
    REQUIRE(clamped.harmonic_colour == Catch::Approx(imported.harmonic_colour));
}

TEST_CASE("A ported profile changes generated output at the same seed",
          "[session][port][behavior]") {
    Fixture fixture;
    const taste::TasteBias fresh{};
    const taste::TasteBias imported{0.95, 0.1, 0.9, 0.4, 0.8, 0.2, 0.9, 0.9};

    int differences = 0;
    for (std::uint64_t seed = 0; seed < 8; ++seed) {
        generator::GenerateRequest request;
        request.seed = seed;
        request.key = music::Key{music::PitchClass::c, music::Mode::major};

        request.taste = session::blend_taste(imported, fresh, 0.0);
        const auto stock = fixture.generator.generate(request);
        request.taste = session::blend_taste(imported, fresh, 1.0);
        const auto ported = fixture.generator.generate(request);

        REQUIRE(stock.stats.harness_validated);
        REQUIRE(ported.stats.harness_validated);
        if (music::serialize(stock.progression) != music::serialize(ported.progression)) {
            ++differences;
        }
    }
    REQUIRE(differences > 0);
}

TEST_CASE("The runner advances on bar boundaries and hands off cleanly", "[session][runner]") {
    Fixture fixture{2};
    std::vector<session::SessionEvent> events;
    session::SessionRunner runner{
        make_config(7), fixture.generator,
        [&events](const session::SessionEvent &event) { events.push_back(event); }};

    runner.start();
    REQUIRE(runner.state() == session::RunnerState::running);
    REQUIRE(runner.current() != nullptr);
    REQUIRE(runner.current()->ordinal == 0);
    REQUIRE(runner.prepared_count() == 2);
    REQUIRE(runner.bar() == 0);
    REQUIRE(runner.bar_seconds() == Catch::Approx(2.0));

    REQUIRE(runner.advance(2.0) == 1);
    REQUIRE(runner.bar() == 1);
    REQUIRE(runner.current()->ordinal == 0);

    REQUIRE(runner.advance(2.0) == 1);
    REQUIRE(runner.bar() == 2);
    REQUIRE(runner.current()->ordinal == 1);
    REQUIRE(runner.prepared_count() == 2);

    REQUIRE(count_kind(events, session::SessionEventKind::handoff) == 2);
    REQUIRE(count_kind(events, session::SessionEventKind::prepared) == 4);
}

TEST_CASE("Next waits for the bar boundary, it never cuts mid-bar", "[session][runner]") {
    Fixture fixture{4};
    session::SessionRunner runner{make_config(3), fixture.generator};
    runner.start();
    REQUIRE(runner.current() != nullptr);
    REQUIRE(runner.current()->ordinal == 0);

    REQUIRE(runner.advance(2.0) == 1);
    REQUIRE(runner.request_next());
    REQUIRE(runner.current()->ordinal == 0);

    REQUIRE(runner.advance(2.0) == 1);
    REQUIRE(runner.current()->ordinal == 1);
    REQUIRE(runner.bar() == 2);
}

TEST_CASE("Keep and feedback are recorded in the session log", "[session][runner][keep]") {
    Fixture fixture{2};
    session::SessionRunner runner{make_config(11), fixture.generator};
    runner.start();

    REQUIRE(runner.feedback(taste::Button::chords));
    REQUIRE(runner.feedback(taste::Button::bop));
    REQUIRE(runner.keep());
    REQUIRE_FALSE(runner.keep());

    const auto record = runner.to_record();
    REQUIRE(record.id == "test-session");
    REQUIRE(record.seed == 11);
    REQUIRE(record.progressions.size() >= 2);
    REQUIRE(record.progressions.front().kept);
    REQUIRE(record.feedback.size() == 3);
    REQUIRE(record.feedback[0].button == taste::Button::chords);
    REQUIRE(record.feedback[1].button == taste::Button::bop);
    REQUIRE(record.feedback[2].button == taste::Button::keep);
}

TEST_CASE("Restoring a saved session continues after its history", "[session][runner][restore]") {
    Fixture fixture{2};
    session::SessionRunner original{make_config(21), fixture.generator};
    original.start();
    REQUIRE(original.advance(4.0) == 2);
    REQUIRE(original.current() != nullptr);
    const auto played_ordinal = original.current()->ordinal;
    REQUIRE(played_ordinal == 1);
    REQUIRE(original.keep());
    const auto saved = original.to_record();

    int highest = -1;
    for (const auto &stored : saved.progressions) {
        highest = std::max(highest, stored.ordinal);
    }
    REQUIRE(highest >= played_ordinal);

    // A fresh runner, as after a DAW reload, adopts the saved history.
    session::SessionRunner restored{make_config(999), fixture.generator};
    REQUIRE(restored.restore(saved, played_ordinal));
    REQUIRE(restored.state() == session::RunnerState::running);
    REQUIRE(restored.config().seed == saved.seed);
    REQUIRE(restored.config().id == saved.id);
    REQUIRE(restored.current() != nullptr);
    REQUIRE(restored.current()->ordinal == played_ordinal);
    REQUIRE(restored.current()->kept);

    // Saved progressions and feedback survive verbatim.
    const auto restored_record = restored.to_record();
    REQUIRE(restored_record.progressions.size() >= saved.progressions.size());
    for (std::size_t index = 0; index < saved.progressions.size(); ++index) {
        REQUIRE(restored_record.progressions[index] == saved.progressions[index]);
    }
    REQUIRE(restored_record.feedback == saved.feedback);

    // Playback continues at the saved slot and hands off to a new ordinal,
    // never restarting the session at zero.
    REQUIRE(restored.advance(4.0) == 2);
    REQUIRE(restored.current() != nullptr);
    REQUIRE(restored.current()->ordinal == highest + 1);

    // With no explicit ordinal the highest saved progression is chosen.
    session::SessionRunner defaulted{make_config(1), fixture.generator};
    REQUIRE(defaulted.restore(saved));
    REQUIRE(defaulted.current() != nullptr);
    REQUIRE(defaulted.current()->ordinal == highest);

    // An unknown ordinal is rejected without disturbing the live runner.
    const auto before = restored.current()->ordinal;
    REQUIRE_FALSE(restored.restore(saved, 9999));
    REQUIRE(restored.current()->ordinal == before);
}

TEST_CASE("Pausing stops the clock without losing the session", "[session][runner]") {
    Fixture fixture{2};
    session::SessionRunner runner{make_config(5), fixture.generator};
    runner.start();
    runner.pause();
    REQUIRE(runner.state() == session::RunnerState::paused);
    REQUIRE(runner.advance(30.0) == 0);
    REQUIRE(runner.bar() == 0);

    runner.resume();
    REQUIRE(runner.state() == session::RunnerState::running);
    REQUIRE(runner.advance(2.0) == 1);
    REQUIRE(runner.bar() == 1);
}

TEST_CASE("Session runs are deterministic from the seed", "[session][determinism]") {
    Fixture fixture{2};

    const auto run = [&fixture]() {
        session::SessionRunner runner{make_config(99), fixture.generator};
        runner.start();
        (void)runner.advance(8.0);
        (void)runner.feedback(taste::Button::feel);
        (void)runner.keep();
        return runner.to_record();
    };

    const auto first = run();
    const auto second = run();
    REQUIRE(first == second);

    std::vector<std::string> first_serial;
    for (const auto &stored : first.progressions) {
        first_serial.push_back(music::serialize(stored.progression));
    }
    std::vector<std::string> second_serial;
    for (const auto &stored : second.progressions) {
        second_serial.push_back(music::serialize(stored.progression));
    }
    REQUIRE(first_serial == second_serial);
}

TEST_CASE("Chord edits are repaired through the harness", "[session][editing]") {
    Fixture fixture{8};
    const auto universal = harness::Harness::universal();
    generator::GenerateRequest request;
    request.seed = 2025;
    request.key = music::Key{music::PitchClass::c, music::Mode::major};
    const auto generated = fixture.generator.generate(request);
    REQUIRE(generated.progression.events().size() >= 3);

    const auto replacement = music::Chord{music::PitchClass::f, music::ChordQuality::dominant7};
    const auto edited = session::set_chord(generated.progression, 1, replacement, universal);
    REQUIRE(edited.has_value());
    REQUIRE(universal.validate(*edited).ok());
    REQUIRE(edited->events()[1].chord == replacement);
    REQUIRE(edited->events()[0].chord == generated.progression.events()[0].chord);
    REQUIRE(edited->events()[2].chord == generated.progression.events()[2].chord);

    REQUIRE_FALSE(
        session::set_chord(generated.progression, 99, replacement, universal).has_value());
}

TEST_CASE("Regenerating a bar keeps its neighbours and is seed-deterministic",
          "[session][editing]") {
    Fixture fixture{8};
    const auto universal = harness::Harness::universal();
    generator::GenerateRequest request;
    request.seed = 2026;
    request.key = music::Key{music::PitchClass::c, music::Mode::major};
    const auto generated = fixture.generator.generate(request);
    const auto &progression = generated.progression;
    REQUIRE(progression.events().size() >= 4);

    const auto index = progression.events().size() / 2;
    session::RegenerateOptions options;
    options.seed = 31;
    options.taste.harmonic_colour = 0.9;

    const std::vector<std::size_t> no_pins;
    const auto first =
        session::regenerate_bar(progression, index, fixture.generator, universal, options, no_pins);
    const auto second =
        session::regenerate_bar(progression, index, fixture.generator, universal, options, no_pins);
    REQUIRE(first.has_value());
    REQUIRE(second.has_value());
    REQUIRE(*first == *second);
    REQUIRE(universal.validate(*first).ok());

    for (std::size_t event = 0; event < progression.events().size(); ++event) {
        if (event != index) {
            REQUIRE(first->events()[event].chord == progression.events()[event].chord);
        }
    }

    const std::vector<std::size_t> pinned{index};
    REQUIRE_FALSE(
        session::regenerate_bar(progression, index, fixture.generator, universal, options, pinned)
            .has_value());
}

TEST_CASE("More-like-this regenerates from the current vocabulary", "[session][editing]") {
    Fixture fixture{4};
    generator::GenerateRequest request;
    request.seed = 5;
    request.key = music::Key{music::PitchClass::a, music::Mode::naturalMinor};
    const auto generated = fixture.generator.generate(request);

    taste::TasteBias taste;
    taste.harmonic_colour = 0.8;
    const auto similar =
        session::more_like_this(generated.progression, fixture.generator, 77, taste);
    REQUIRE(similar.stats.harness_validated);
    REQUIRE_FALSE(similar.progression.events().empty());
    REQUIRE(similar.progression.key() == generated.progression.key());
    REQUIRE(similar.progression.bars() == generated.progression.bars());
}

TEST_CASE("Replacing the current progression republishes and logs the edit",
          "[session][runner][editing]") {
    Fixture fixture{4};
    std::vector<session::SessionEvent> events;
    session::SessionRunner runner{
        make_config(4242), fixture.generator,
        [&events](const session::SessionEvent &event) { events.push_back(event); }};

    runner.start();
    const auto *before = runner.current();
    REQUIRE(before != nullptr);
    const auto ordinal = before->ordinal;
    const auto seed = before->seed;
    const auto handoffs = count_kind(events, session::SessionEventKind::handoff);

    const auto universal = harness::Harness::universal();
    const auto replacement = music::Chord{music::PitchClass::f, music::ChordQuality::major7};
    const auto edited = session::set_chord(before->progression, 0, replacement, universal);
    REQUIRE(edited.has_value());

    REQUIRE(runner.replace_current(*edited));

    const auto *after = runner.current();
    REQUIRE(after != nullptr);
    REQUIRE(after->ordinal == ordinal);
    REQUIRE(after->seed == seed);
    REQUIRE(after->progression.events()[0].chord == replacement);
    REQUIRE(count_kind(events, session::SessionEventKind::handoff) == handoffs + 1);

    // The persisted record carries the edit, so the log still reproduces it.
    bool found = false;
    for (const auto &stored : runner.to_record().progressions) {
        if (stored.ordinal == ordinal) {
            REQUIRE(stored.progression.events()[0].chord == replacement);
            found = true;
        }
    }
    REQUIRE(found);

    runner.stop();
    REQUIRE_FALSE(runner.replace_current(*edited));
}

TEST_CASE("Neutral taste never lifts the session key", "[session][key-lift]") {
    Fixture fixture{4};
    session::SessionRunner runner{make_config(31), fixture.generator};
    runner.start();

    REQUIRE(runner.prepared_count() == 2);
    for (const auto &stored : runner.progressions()) {
        REQUIRE(stored.progression.key() == runner.config().key);
    }
}

TEST_CASE("Learned key lift moves phrase keys deterministically", "[session][key-lift][behavior]") {
    Fixture fixture{4};
    auto config = make_config(777);
    config.taste.key_lift = 1.0;
    config.progressions_per_phrase = 2;
    config.lookahead = 4;

    const auto run = [&config, &fixture]() {
        session::SessionRunner runner{config, fixture.generator};
        runner.start();
        return runner;
    };
    const auto first = run();
    const auto second = run();

    const auto &prepared = first.progressions();
    REQUIRE(prepared.size() >= 5);
    // The first phrase sits in the session key.
    REQUIRE(prepared[0].progression.key() == config.key);
    REQUIRE(prepared[1].progression.key() == config.key);

    const auto universal = harness::Harness::universal();
    for (std::size_t index = 2; index < prepared.size(); ++index) {
        const auto &progression = prepared[index].progression;
        REQUIRE(progression.key() != config.key);
        REQUIRE(progression.key().mode() == config.key.mode());
        const auto up = (static_cast<int>(progression.key().tonic()) -
                         static_cast<int>(config.key.tonic()) + 12) %
                        12;
        REQUIRE((up == 2 || up == 4));
        // A lift transposes the whole progression, so the harness still passes.
        REQUIRE(universal.validate(progression).ok());
    }

    // Same seed, same taste, same keys: no hidden clock, no accumulated state.
    REQUIRE(first.progressions().size() == second.progressions().size());
    for (std::size_t index = 0; index < first.progressions().size(); ++index) {
        REQUIRE(first.progressions()[index] == second.progressions()[index]);
    }
}

TEST_CASE("Partial key lift reaches both whole-tone and major-third transpositions",
          "[session][key-lift]") {
    Fixture fixture{4};
    auto config = make_config(9001);
    config.taste.key_lift = 0.8;
    config.progressions_per_phrase = 1;
    config.lookahead = 2;

    session::SessionRunner runner{config, fixture.generator};
    runner.start();
    for (int step = 0; step < 24; ++step) {
        runner.advance(runner.bar_seconds() * 4.0);
    }

    bool saw_whole_tone = false;
    bool saw_major_third = false;
    for (const auto &stored : runner.progressions()) {
        const auto up = (static_cast<int>(stored.progression.key().tonic()) -
                         static_cast<int>(config.key.tonic()) + 12) %
                        12;
        if (up == 2) {
            saw_whole_tone = true;
        } else if (up == 4) {
            saw_major_third = true;
        }
    }
    REQUIRE(saw_whole_tone);
    REQUIRE(saw_major_third);
}
