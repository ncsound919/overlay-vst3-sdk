#include "selfsynth/generator/functional_model.hpp"
#include "selfsynth/generator/generator.hpp"
#include "selfsynth/harness/harness.hpp"
#include "selfsynth/log/records.hpp"
#include "selfsynth/log/session_log.hpp"
#include "selfsynth/music/serialization.hpp"

#include "support/render.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace selfsynth;

namespace {

auto make_preset() -> generator::Preset {
    generator::Preset preset;
    preset.bars = 4;
    preset.phrase_bars = 2;
    preset.qualities = {music::ChordQuality::major, music::ChordQuality::minor7,
                        music::ChordQuality::major7, music::ChordQuality::dominant7,
                        music::ChordQuality::major9};
    return preset;
}

struct Fixture {
    generator::FunctionalHarmonyModel model;
    generator::Generator generator;

    Fixture() : generator{model, harness::Harness::universal(), make_preset()} {}
};

auto temp_path(const char *tag) -> std::filesystem::path {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() /
           ("selfsynth_" + std::string{tag} + "_" + std::to_string(stamp) + ".sqlite");
}

void clean(const std::filesystem::path &path) {
    std::error_code code;
    std::filesystem::remove(path, code);
    std::filesystem::remove(path.string() + "-wal", code);
    std::filesystem::remove(path.string() + "-shm", code);
}

auto make_record(Fixture &fixture) -> log::SessionRecord {
    log::SessionRecord record;
    record.id = "session-a";
    record.seed = 4242;
    record.key = music::Key{music::PitchClass::d, music::Mode::dorian};
    record.preset = fixture.generator.preset();
    record.taste.harmonic_colour = 0.73;
    record.taste.root_motion = 0.21;
    record.taste.chord_density = 0.62;
    record.taste.key_lift = 0.15;
    record.taste.swing = 0.4;
    record.taste.brightness = 0.35;
    record.taste.width = 0.8;
    record.taste.temperature = 0.55;

    for (int ordinal = 0; ordinal < 2; ++ordinal) {
        generator::GenerateRequest request;
        request.seed = 900 + static_cast<std::uint64_t>(ordinal);
        request.key = record.key;
        request.taste = record.taste;

        const auto generated = fixture.generator.generate(request);
        if (!generated.stats.harness_validated) {
            throw std::runtime_error{"fixture generation failed"};
        }
        record.progressions.push_back(log::StoredProgression{
            ordinal, generated.progression, request.seed, ordinal == 0, ordinal == 1});
    }

    record.feedback = {taste::FeedbackEvent{0, taste::Button::chords},
                       taste::FeedbackEvent{4, taste::Button::keep}};
    return record;
}

} // namespace

TEST_CASE("Session records round-trip through SQLite losslessly", "[log][roundtrip]") {
    Fixture fixture;
    const auto record = make_record(fixture);
    const auto path = temp_path("roundtrip");

    {
        auto log = log::SessionLog::open(path.string());
        REQUIRE(log.has_value());
        REQUIRE(log->save(record));
        REQUIRE(log->last_error().empty());

        const auto loaded = log->load(record.id);
        REQUIRE(loaded.has_value());
        REQUIRE(*loaded == record);

        const auto ids = log->list_ids();
        REQUIRE(ids.size() == 1);
        REQUIRE(ids.front() == record.id);
    }
    clean(path);
}

TEST_CASE("Reloaded progressions regenerate bit-identical audio", "[log][roundtrip][audio]") {
    Fixture fixture;
    const auto record = make_record(fixture);
    const auto path = temp_path("audio");

    std::vector<test_support::StereoClip> before;
    for (const auto &stored : record.progressions) {
        before.push_back(test_support::render_progression(stored.progression));
    }

    std::optional<log::SessionRecord> loaded;
    {
        auto log = log::SessionLog::open(path.string());
        REQUIRE(log.has_value());
        REQUIRE(log->save(record));
        loaded = log->load(record.id);
    }
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->progressions.size() == record.progressions.size());

    for (std::size_t index = 0; index < before.size(); ++index) {
        const auto after =
            test_support::render_progression(loaded->progressions[index].progression);
        REQUIRE(after.left == before[index].left);
        REQUIRE(after.right == before[index].right);
    }

    double energy = 0.0;
    for (const auto sample : before.front().left) {
        energy += static_cast<double>(sample) * sample;
    }
    REQUIRE(energy > 0.0);
    clean(path);
}

TEST_CASE("JSON export and import round-trip between databases", "[log][json]") {
    Fixture fixture;
    const auto record = make_record(fixture);
    const auto source_path = temp_path("export");
    const auto target_path = temp_path("import");

    std::string exported;
    {
        auto source = log::SessionLog::open(source_path.string());
        REQUIRE(source.has_value());
        REQUIRE(source->save(record));
        const auto json = source->export_json(record.id);
        REQUIRE(json.has_value());
        exported = *json;
        REQUIRE(exported == log::to_json(record));
    }

    {
        auto target = log::SessionLog::open(target_path.string());
        REQUIRE(target.has_value());
        const auto id = target->import_json(exported);
        REQUIRE(id.has_value());
        REQUIRE(*id == record.id);
        const auto imported = target->load(record.id);
        REQUIRE(imported.has_value());
        REQUIRE(*imported == record);
    }

    REQUIRE_FALSE(log::from_json("{}").has_value());
    REQUIRE_FALSE(log::from_json("not json").has_value());
    REQUIRE_FALSE(log::decode_preset("[]").has_value());
    REQUIRE_FALSE(log::decode_taste("{\"swing\": 1}").has_value());

    clean(source_path);
    clean(target_path);
}

TEST_CASE("Saving a session twice replaces rather than duplicates", "[log][storage]") {
    Fixture fixture;
    const auto record = make_record(fixture);
    const auto path = temp_path("replace");
    auto log = log::SessionLog::open(path.string());
    REQUIRE(log.has_value());
    REQUIRE(log->save(record));

    auto shortened = record;
    REQUIRE(shortened.progressions.size() == 2);
    shortened.progressions.pop_back();
    shortened.feedback.clear();
    REQUIRE(log->save(shortened));
    const auto after_short = log->load(record.id);
    REQUIRE(after_short.has_value());
    REQUIRE(after_short->progressions.size() == 1);
    REQUIRE(after_short->feedback.empty());

    REQUIRE(log->save(record));
    const auto after_full = log->load(record.id);
    REQUIRE(after_full.has_value());
    REQUIRE(*after_full == record);
    REQUIRE(log->list_ids().size() == 1);

    clean(path);
}

TEST_CASE("Removing a session deletes its rows", "[log][storage]") {
    Fixture fixture;
    const auto record = make_record(fixture);
    const auto path = temp_path("remove");
    auto log = log::SessionLog::open(path.string());
    REQUIRE(log.has_value());
    REQUIRE(log->save(record));
    REQUIRE(log->remove(record.id));
    REQUIRE_FALSE(log->load(record.id).has_value());
    REQUIRE_FALSE(log->export_json(record.id).has_value());
    REQUIRE_FALSE(log->remove(record.id));
    REQUIRE(log->list_ids().empty());

    clean(path);
}

TEST_CASE("Opening a database in a missing directory fails cleanly", "[log][storage]") {
    const auto path = temp_path("missing-dir") / "nested" / "session.sqlite";
    const auto log = log::SessionLog::open(path.string());
    REQUIRE_FALSE(log.has_value());
}
