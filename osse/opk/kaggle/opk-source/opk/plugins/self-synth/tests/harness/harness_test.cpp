#include "selfsynth/common/rng.hpp"
#include "selfsynth/harness/harness.hpp"
#include "selfsynth/music/theory.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <memory>
#include <vector>

using namespace selfsynth;
using namespace selfsynth::music;

namespace {

auto note(int midi) -> Note {
    return *Note::from_midi(midi);
}

auto voicing(std::initializer_list<int> midis) -> Voicing {
    std::vector<Note> notes;
    for (const auto midi : midis) {
        notes.push_back(note(midi));
    }
    return *Voicing::from_notes(std::move(notes));
}

auto valid_progression() -> Progression {
    return Progression{Key{PitchClass::c, Mode::major},
                       {ChordEvent{Chord{PitchClass::c, ChordQuality::major7}, 2, std::nullopt},
                        ChordEvent{Chord{PitchClass::a, ChordQuality::minor7}, 2, std::nullopt}}};
}

class AlwaysViolatedRule final : public harness::IRule {
  public:
    [[nodiscard]] auto id() const noexcept -> std::string_view override { return "always"; }

    void validate(const Progression & /*progression*/, const harness::Context & /*context*/,
                  std::vector<harness::Violation> &violations) const override {
        violations.push_back(
            harness::Violation{harness::ViolationCode::key_membership, 0, "always violated"});
    }

    auto repair(Key & /*key*/, std::vector<ChordEvent> & /*events*/,
                const harness::Context & /*context*/) const -> bool override {
        return false;
    }
};

} // namespace

TEST_CASE("Universal harness accepts a valid progression", "[harness]") {
    const auto harness = harness::Harness::universal();
    const auto result = harness.validate(valid_progression());
    REQUIRE(result.ok());
}

TEST_CASE("Key violations are detected and repaired", "[harness]") {
    const auto harness = harness::Harness::universal();
    const Progression invalid{
        Key{PitchClass::c, Mode::major},
        {ChordEvent{Chord{PitchClass::cSharp, ChordQuality::major}, 1, std::nullopt},
         ChordEvent{Chord{PitchClass::g, ChordQuality::major}, 1, std::nullopt}}};

    REQUIRE_FALSE(harness.validate(invalid).ok());

    const auto repaired = harness.repair(invalid);
    REQUIRE(repaired.has_value());
    REQUIRE(repaired->events()[0].chord.root() == PitchClass::c);
    REQUIRE(harness.validate(*repaired).ok());
}

TEST_CASE("Disallowed chord qualities are repaired deterministically", "[harness]") {
    constexpr std::array<ChordQuality, 1> allowed{ChordQuality::major};
    harness::Context context;
    context.allowed_qualities = allowed;
    const auto harness = harness::Harness::universal(context);

    const Progression invalid{
        Key{PitchClass::c, Mode::major},
        {ChordEvent{Chord{PitchClass::c, ChordQuality::minor7}, 1, std::nullopt}}};

    REQUIRE_FALSE(harness.validate(invalid).ok());

    const auto repaired = harness.repair(invalid);
    REQUIRE(repaired.has_value());
    REQUIRE(repaired->events()[0].chord.quality() == ChordQuality::major);
    REQUIRE(harness.validate(*repaired).ok());
}

TEST_CASE("Out-of-register voicings are shifted by octaves", "[harness]") {
    const auto harness = harness::Harness::universal();
    const Progression invalid{
        Key{PitchClass::c, Mode::major},
        {ChordEvent{Chord{PitchClass::c, ChordQuality::major}, 1, voicing({24, 28, 31})}}};

    REQUIRE_FALSE(harness.validate(invalid).ok());

    const auto repaired = harness.repair(invalid);
    REQUIRE(repaired.has_value());
    REQUIRE(repaired->events()[0].voicing.has_value());
    REQUIRE(repaired->events()[0].voicing->lowest().midi() >= 48);
    REQUIRE(repaired->events()[0].voicing->highest().midi() <= 84);
    REQUIRE(harness.validate(*repaired).ok());
}

TEST_CASE("Repairable voice-leading leaps are reduced", "[harness]") {
    const auto harness = harness::Harness::universal();
    const Progression invalid{
        Key{PitchClass::c, Mode::major},
        {ChordEvent{Chord{PitchClass::c, ChordQuality::major}, 1, voicing({48, 52, 55})},
         ChordEvent{Chord{PitchClass::c, ChordQuality::major}, 1, voicing({60, 64, 67})}}};

    REQUIRE_FALSE(harness.validate(invalid).ok());

    const auto repaired = harness.repair(invalid);
    REQUIRE(repaired.has_value());
    REQUIRE(harness.validate(*repaired).ok());
}

TEST_CASE("Unrepairable voice-leading is rejected, not looped", "[harness]") {
    const auto harness = harness::Harness::universal();
    const Progression invalid{
        Key{PitchClass::c, Mode::major},
        {ChordEvent{Chord{PitchClass::c, ChordQuality::major}, 1, voicing({48, 52, 55})},
         ChordEvent{Chord{PitchClass::fSharp, ChordQuality::major}, 1, voicing({78, 82, 85})}}};

    const auto repaired = harness.repair(invalid);
    if (repaired.has_value()) {
        REQUIRE(harness.validate(*repaired).ok());
    }
}

TEST_CASE("Length violations truncate at bar boundaries", "[harness]") {
    harness::Context context;
    context.max_bars = 4;
    const auto harness = harness::Harness::universal(context);
    const Progression invalid{
        Key{PitchClass::c, Mode::major},
        {ChordEvent{Chord{PitchClass::c, ChordQuality::major}, 2, std::nullopt},
         ChordEvent{Chord{PitchClass::a, ChordQuality::minor}, 4, std::nullopt}}};

    REQUIRE_FALSE(harness.validate(invalid).ok());

    const auto repaired = harness.repair(invalid);
    REQUIRE(repaired.has_value());
    REQUIRE(repaired->bars() <= 4);
    REQUIRE(harness.validate(*repaired).ok());
}

TEST_CASE("A rule that never changes stops the repair loop", "[harness]") {
    std::vector<std::unique_ptr<harness::IRule>> rules;
    rules.push_back(std::make_unique<AlwaysViolatedRule>());
    const harness::Harness harness{harness::Context{}, std::move(rules)};

    REQUIRE(harness.repair(valid_progression()) == std::nullopt);
}

TEST_CASE("Repair is deterministic", "[harness]") {
    const auto harness = harness::Harness::universal();
    const Progression invalid{
        Key{PitchClass::c, Mode::major},
        {ChordEvent{Chord{PitchClass::cSharp, ChordQuality::minor7}, 2, std::nullopt},
         ChordEvent{Chord{PitchClass::fSharp, ChordQuality::dominant7}, 2, std::nullopt}}};

    const auto first = harness.repair(invalid);
    const auto second = harness.repair(invalid);
    REQUIRE(first.has_value());
    REQUIRE(second.has_value());
    REQUIRE(*first == *second);
}

TEST_CASE("Property: repaired output always passes validation", "[harness][property]") {
    const auto harness = harness::Harness::universal();
    common::Rng rng{0xC0FFEE};

    for (int iteration = 0; iteration < 500; ++iteration) {
        const auto root = static_cast<PitchClass>(rng.uniform(12));
        const auto quality = static_cast<ChordQuality>(rng.uniform(music::chord_quality_count));
        const auto bars = static_cast<int>(rng.uniform(4)) + 1;

        const Progression candidate{
            Key{PitchClass::c, Mode::major},
            {ChordEvent{Chord{root, quality}, bars, std::nullopt},
             ChordEvent{Chord{static_cast<PitchClass>(rng.uniform(12)), quality}, 1,
                        std::nullopt}}};

        if (harness.validate(candidate).ok()) {
            REQUIRE(harness.repair(candidate).has_value());
            continue;
        }

        const auto repaired = harness.repair(candidate);
        if (repaired.has_value()) {
            REQUIRE(harness.validate(*repaired).ok());
        }
    }
}

TEST_CASE("Allowed chromatic roots survive validation and repair", "[harness][jazz]") {
    constexpr std::array<PitchClass, 1> allowed{PitchClass::aSharp};
    harness::Context context;
    context.allowed_chromatic_roots = allowed;
    const auto harness = harness::Harness::universal(context);

    const Progression progression{
        Key{PitchClass::c, Mode::major},
        {ChordEvent{Chord{PitchClass::aSharp, ChordQuality::dominant7}, 1, std::nullopt},
         ChordEvent{Chord{PitchClass::c, ChordQuality::major7}, 1, std::nullopt}}};

    REQUIRE(harness.validate(progression).ok());

    const auto repaired = harness.repair(progression);
    REQUIRE(repaired.has_value());
    REQUIRE(repaired->events()[0].chord.root() == PitchClass::aSharp);
    REQUIRE(harness.validate(*repaired).ok());
}

TEST_CASE("A strict harness still repairs chromatic roots", "[harness][jazz]") {
    const auto harness = harness::Harness::universal();
    const Progression progression{
        Key{PitchClass::c, Mode::major},
        {ChordEvent{Chord{PitchClass::aSharp, ChordQuality::dominant7}, 1, std::nullopt},
         ChordEvent{Chord{PitchClass::c, ChordQuality::major7}, 1, std::nullopt}}};

    REQUIRE_FALSE(harness.validate(progression).ok());

    const auto repaired = harness.repair(progression);
    REQUIRE(repaired.has_value());
    REQUIRE(repaired->events()[0].chord.root() != PitchClass::aSharp);
    REQUIRE(harness.validate(*repaired).ok());
}
