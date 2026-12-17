#include "selfsynth/engine/drum_manifest.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

using namespace selfsynth::engine;

namespace {

auto sample_manifest() -> DrumManifest {
    return DrumManifest{
        "E:/Soundbanks/drums/retro drums",
        {
            {"Acetone Rhythm-Ace", "Acetone Rhythm-Ace/Kick1.wav", DrumRole::kick, 1200},
            {"Boss DR-660", "Boss DR-660/Snare 1.wav", DrumRole::snare, 2400},
            {"MSXII", "MSXII/(WAVs)/Hi-Hats/CHATTY PATTY TR505 HH.wav", DrumRole::hat, 3600},
            {"The Crate vol.5 ONLY DRUMS",
             "The Crate vol.5 ONLY DRUMS/Claps/Clap 01 (Second Image).wav", DrumRole::clap, 4800},
        }};
}

} // namespace

TEST_CASE("Drum roles round-trip through their names", "[engine][drums][manifest]") {
    REQUIRE(drum_role_count == 9);
    for (std::uint8_t raw = 0; raw < drum_role_count; ++raw) {
        const auto role = static_cast<DrumRole>(raw);
        const auto name = drum_role_name(role);
        REQUIRE_FALSE(name.empty());
        REQUIRE(parse_drum_role(name) == role);
    }
    REQUIRE(parse_drum_role("cymbal") == std::nullopt);
}

TEST_CASE("Drum manifests round-trip through TSV", "[engine][drums][manifest]") {
    const auto original = sample_manifest();
    const auto text = serialise_drum_manifest(original);

    REQUIRE(text.starts_with("# selfsynth drum manifest v1\n"));
    REQUIRE(text.find("root\tE:/Soundbanks/drums/retro drums\n") != std::string::npos);

    const auto parsed = parse_drum_manifest(text);
    REQUIRE(parsed.has_value());
    REQUIRE(*parsed == original);
}

TEST_CASE("Drum manifest parser accepts CRLF input", "[engine][drums][manifest]") {
    auto text = serialise_drum_manifest(sample_manifest());
    std::string crlf;
    crlf.reserve(text.size() + 16);
    for (const auto character : text) {
        if (character == '\n') {
            crlf.push_back('\r');
        }
        crlf.push_back(character);
    }

    const auto parsed = parse_drum_manifest(crlf);
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->entries.size() == 4);
    REQUIRE(parsed->entries[2].role == DrumRole::hat);
}

TEST_CASE("Drum manifest parser rejects malformed input", "[engine][drums][manifest]") {
    REQUIRE(parse_drum_manifest("") == std::nullopt);
    REQUIRE(parse_drum_manifest(
                "root\tE:/samples\nlibrary\tpath\trole\tbytes\nlibrary\tone.wav\tkick\n") ==
            std::nullopt);
    REQUIRE(parse_drum_manifest(
                "root\tE:/samples\nlibrary\tpath\trole\tbytes\nlibrary\tone.wav\tcymbal\t10\n") ==
            std::nullopt);
    REQUIRE(parse_drum_manifest(
                "root\tE:/samples\nlibrary\tpath\trole\tbytes\nlibrary\tone.wav\tkick\tnope\n") ==
            std::nullopt);
    REQUIRE(parse_drum_manifest("library\tpath\trole\tbytes\nlibrary\tone.wav\tkick\t10\n") ==
            std::nullopt);
}

TEST_CASE("Drum manifest lookup is deterministic", "[engine][drums][manifest]") {
    const auto manifest = sample_manifest();

    REQUIRE(drum_sample_count(manifest, DrumRole::kick) == 1);
    REQUIRE(drum_sample_count(manifest, DrumRole::tom) == 0);

    const auto *kick = find_drum_sample(manifest, DrumRole::kick);
    REQUIRE(kick != nullptr);
    REQUIRE(kick->relative_path == "Acetone Rhythm-Ace/Kick1.wav");
    REQUIRE(kick->bytes == 1200);

    REQUIRE(find_drum_sample(manifest, DrumRole::tom) == nullptr);
}
