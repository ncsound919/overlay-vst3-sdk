// Host-free tests for SmokinMelody on OPK.
//
// Ported from the original suites:
//   - E:\VST PLUGINS\SmokinMelody\source\tests\core\main.cpp (engine invariants,
//     harmony tricks, full strain matrix, SMF structure)
//   - E:\VST PLUGINS\SmokinMelody\source\plugin\tests\main.cpp (native bridge
//     contract: defaults, parameter edits, puff/dice, settings, weights, track
//     mute, MIDI export, player ledger)
// re-expressed in Catch2 against opk::Plugin, plus OPK determinism, extremes,
// state round-trip, block-size and mono cases.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "SmokinmelodyPlugin.h"
#include "smokin/common/rng.hpp"
#include "smokin/harmony/coherence.hpp"

namespace {

using opk::plugins::SmokinmelodyPlugin;

void setParam(SmokinmelodyPlugin& plugin, SmokinmelodyPlugin::Param param, float value) {
    plugin.paramChanged(static_cast<opk::ParamIndex>(param), value);
}

bool contains(const std::string& text, std::string_view needle) {
    return text.find(needle) != std::string::npos;
}

int countOf(const std::string& text, std::string_view needle) {
    int count = 0;
    std::size_t at = 0;
    while ((at = text.find(needle, at)) != std::string::npos) {
        ++count;
        at += needle.size();
    }
    return count;
}

struct RenderResult {
    std::vector<float> left;
    std::vector<float> right;
    std::string snapshot;
};

RenderResult render(SmokinmelodyPlugin& plugin, int frames = 512, int blocks = 4,
                    bool playing = true, double ppq = 0.0) {
    RenderResult result;
    result.left.assign(static_cast<std::size_t>(frames * blocks), 0.0f);
    result.right.assign(static_cast<std::size_t>(frames * blocks), 0.0f);
    for (int block = 0; block < blocks; ++block) {
        float* channels[2] = {result.left.data() + static_cast<std::size_t>(block) * frames,
                              result.right.data() + static_cast<std::size_t>(block) * frames};
        opk::ProcessContext context;
        context.sampleRate = 48000.0;
        context.maxBlockSize = frames;
        context.transport.playing = playing;
        context.transport.bpm = 120.0;
        context.transport.ppqPosition = ppq + static_cast<double>(block * frames) * 120.0 /
                                                    (60.0 * 48000.0);
        plugin.process(context, opk::AudioBlock{channels, 2, frames}, {});
    }
    result.snapshot = plugin.uiStateJson();
    return result;
}

float peakOf(const std::vector<float>& samples) {
    float peak = 0.0f;
    for (const float value : samples) peak = std::max(peak, std::fabs(value));
    return peak;
}

bool allFinite(const std::vector<float>& samples) {
    for (const float value : samples) {
        if (!std::isfinite(value)) return false;
    }
    return true;
}

std::vector<std::byte> savePluginState(const SmokinmelodyPlugin& plugin) {
    std::vector<std::byte> buffer(1u << 16);
    opk::StateWriter writer(buffer);
    plugin.saveState(writer);
    writer.finalize();
    buffer.resize(writer.bytesWritten());
    return buffer;
}

bool loadPluginState(SmokinmelodyPlugin& plugin, const std::vector<std::byte>& buffer) {
    opk::StateReader reader(buffer);
    return reader.ok() && plugin.loadState(reader);
}

auto readU16(const std::vector<std::uint8_t>& bytes, std::size_t offset) -> std::uint32_t {
    return (static_cast<std::uint32_t>(bytes[offset]) << 8U) |
           static_cast<std::uint32_t>(bytes[offset + 1]);
}

auto readU32(const std::vector<std::uint8_t>& bytes, std::size_t offset) -> std::uint32_t {
    return (static_cast<std::uint32_t>(bytes[offset]) << 24U) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 16U) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 8U) |
           static_cast<std::uint32_t>(bytes[offset + 3]);
}

/// Structural SMF check: header, chunk lengths, end-of-track markers.
bool validSmf(const std::vector<std::uint8_t>& bytes, int expectedTracks) {
    if (bytes.size() < 14 || std::memcmp(bytes.data(), "MThd", 4) != 0) return false;
    if (readU32(bytes, 4) != 6 || readU16(bytes, 8) != 1 || readU16(bytes, 12) != 480) return false;
    if (static_cast<int>(readU16(bytes, 10)) != expectedTracks) return false;
    std::size_t offset = 14;
    int tracks = 0;
    while (offset + 8 <= bytes.size()) {
        if (std::memcmp(bytes.data() + offset, "MTrk", 4) != 0) return false;
        const auto length = readU32(bytes, offset + 4);
        offset += 8;
        if (offset + length > bytes.size() || length < 4) return false;
        if (bytes[offset + length - 3] != 0xFF || bytes[offset + length - 2] != 0x2F ||
            bytes[offset + length - 1] != 0x00) {
            return false;
        }
        offset += length;
        ++tracks;
    }
    return tracks == expectedTracks && offset == bytes.size();
}

} // namespace

// ===========================================================================
// Original core suite (source/tests/core/main.cpp)
// ===========================================================================

TEST_CASE("smokin core: seeded rng is deterministic", "[smokinmelody][core]") {
    smokin::common::Rng a(42);
    smokin::common::Rng b(42);
    for (int i = 0; i < 16; ++i) CHECK(a.next() == b.next());
}

TEST_CASE("smokin core: chord parsing round-trips through symbols", "[smokinmelody][core]") {
    const auto chord = smokin::music::parse_chord("F#m9");
    REQUIRE(chord.has_value());
    CHECK(chord->symbol() == "F#m9");
}

TEST_CASE("smokin core: key membership", "[smokinmelody][core]") {
    const smokin::music::Key cMajor{smokin::music::PitchClass::c, smokin::music::Mode::major};
    CHECK(cMajor.contains(smokin::music::PitchClass::e));
    CHECK(!cMajor.contains(smokin::music::PitchClass::cSharp));
}

TEST_CASE("smokin core: generator is deterministic, honours bars and seeds", "[smokinmelody][core]") {
    using namespace smokin;
    harmony::GenerateOptions options;
    options.key = music::Key{music::PitchClass::c, music::Mode::major};
    options.bars = 8;
    options.seed = 7;
    options.blend = harmony::mix(harmony::Strain::trap, harmony::Strain::neoSoul, 0.7);

    const auto first = harmony::generateProgression(options);
    const auto second = harmony::generateProgression(options);
    CHECK(first.progression == second.progression);
    CHECK(first.progression.bars() == 8);

    // Harmonic techniques may add chromatic functions, but a progression is
    // still anchored in its key.
    int diatonicRoots = 0;
    for (const auto& event : first.progression.events()) {
        if (options.key.contains(event.chord.root())) ++diatonicRoots;
    }
    CHECK(diatonicRoots >= 1);

    options.seed = 8;
    const auto third = harmony::generateProgression(options);
    CHECK(!(first.progression == third.progression));
}

TEST_CASE("smokin core: blend weights normalize and extremes collapse", "[smokinmelody][core]") {
    using namespace smokin;
    const auto norm = harmony::mix(harmony::Strain::jazz, harmony::Strain::gospel, 0.25).normalized();
    double total = 0.0;
    for (const double weight : norm) total += weight;
    CHECK(std::abs(total - 1.0) < 1e-9);
    CHECK(harmony::mix(harmony::Strain::jazz, harmony::Strain::gospel, 1.0).normalized() ==
          harmony::single(harmony::Strain::jazz).normalized());
}

TEST_CASE("smokin core: coherence is bounded, stable and prefers variety", "[smokinmelody][core]") {
    using namespace smokin;
    const music::Key cMajor{music::PitchClass::c, music::Mode::major};
    harmony::GenerateOptions options;
    options.key = cMajor;
    options.bars = 8;
    options.seed = 7;
    options.blend = harmony::mix(harmony::Strain::trap, harmony::Strain::neoSoul, 0.7);
    const auto generated = harmony::generateProgression(options);

    const auto report = harmony::analyseCoherence(generated.progression);
    CHECK(report.score >= 0.0);
    CHECK(report.score <= 1.0);
    CHECK(report.diversity >= 0.0);
    CHECK(report.diversity <= 1.0);
    CHECK(std::abs(harmony::coherenceScore(generated.progression) - report.score) < 1e-12);

    const music::Chord staticChord{music::PitchClass::c, music::ChordQuality::major};
    const music::Progression staticVamp{
        cMajor,
        {music::ChordEvent{staticChord, 1, std::nullopt},
         music::ChordEvent{staticChord, 1, std::nullopt},
         music::ChordEvent{staticChord, 1, std::nullopt},
         music::ChordEvent{staticChord, 1, std::nullopt}}};
    const music::Progression varied{
        cMajor,
        {music::ChordEvent{{music::PitchClass::c, music::ChordQuality::major}, 1, std::nullopt},
         music::ChordEvent{{music::PitchClass::a, music::ChordQuality::minor7}, 1, std::nullopt},
         music::ChordEvent{{music::PitchClass::d, music::ChordQuality::minor7}, 1, std::nullopt},
         music::ChordEvent{{music::PitchClass::g, music::ChordQuality::dominant7}, 1,
                           std::nullopt}}};
    CHECK(harmony::coherenceScore(varied) > harmony::coherenceScore(staticVamp));
}

TEST_CASE("smokin core: blend labels describe the dominant strains", "[smokinmelody][core]") {
    using namespace smokin;
    CHECK(harmony::single(harmony::Strain::trap).label() == "Trap");
    CHECK(harmony::mix(harmony::Strain::trap, harmony::Strain::neoSoul, 0.8).label() ==
          "Trap x Neo Soul");
}

TEST_CASE("smokin core: harmonic techniques transform a diatonic run", "[smokinmelody][core]") {
    using namespace smokin;
    harmony::GenerateOptions trickOptions;
    trickOptions.key = music::Key{music::PitchClass::c, music::Mode::major};
    trickOptions.bars = 5;

    const std::vector<music::Chord> cadence = {
        {music::PitchClass::c, music::ChordQuality::major},
        {music::PitchClass::a, music::ChordQuality::minor7},
        {music::PitchClass::d, music::ChordQuality::minor7},
        {music::PitchClass::g, music::ChordQuality::dominant7},
        {music::PitchClass::c, music::ChordQuality::major}};

    const harmony::BlendedProfile plain; // all trick probabilities 0
    CHECK(harmony::applyHarmonyTricks(trickOptions, plain, cadence, 1) == cadence);

    auto backdoor = plain;
    backdoor.tricks.backdoor = 1.0;
    const auto backdoored = harmony::applyHarmonyTricks(trickOptions, backdoor, cadence, 99);
    CHECK(backdoored.back().root() == music::PitchClass::c);
    CHECK(backdoored[backdoored.size() - 2].root() == music::PitchClass::aSharp);
    CHECK(backdoored[backdoored.size() - 3].root() == music::PitchClass::f);

    auto tritone = plain;
    tritone.tricks.tritoneSub = 1.0;
    const auto substituted = harmony::applyHarmonyTricks(trickOptions, tritone, cadence, 7);
    CHECK(substituted[substituted.size() - 2].root() == music::PitchClass::cSharp);

    auto secondary = plain;
    secondary.tricks.secondaryDominant = 1.0;
    const auto retonicised = harmony::applyHarmonyTricks(trickOptions, secondary, cadence, 3);
    CHECK(retonicised[1].quality() == music::ChordQuality::dominant7);
    CHECK(retonicised[1].root() == music::PitchClass::a);

    auto mu = plain;
    mu.tricks.muMajor = 1.0;
    const auto brightened = harmony::applyHarmonyTricks(trickOptions, mu, cadence, 5);
    CHECK(brightened.front().quality() == music::ChordQuality::add9);

    auto passing = plain;
    passing.tricks.passingDiminished = 1.0;
    const auto withPassing = harmony::applyHarmonyTricks(trickOptions, passing, cadence, 11);
    bool hasDiminished = false;
    for (const auto& chord : withPassing) {
        hasDiminished = hasDiminished || chord.quality() == music::ChordQuality::diminished7;
    }
    CHECK(hasDiminished);

    auto slash = plain;
    slash.tricks.slashBass = 1.0;
    const std::vector<music::Chord> repeated = {
        {music::PitchClass::c, music::ChordQuality::major7},
        {music::PitchClass::c, music::ChordQuality::major7}};
    const auto slashed = harmony::applyHarmonyTricks(trickOptions, slash, repeated, 13);
    CHECK(slashed[1].has_slash_bass());
}

TEST_CASE("smokin core: full strain matrix keeps generation and arrangement invariants",
          "[smokinmelody][core]") {
    using namespace smokin;
    const std::set<int> drumNotes{36, 38, 39, 42, 46, 51};
    const music::Key key{music::PitchClass::a, music::Mode::naturalMinor};

    for (int strainIndex = 0; strainIndex < harmony::strainCount; ++strainIndex) {
        const auto strain = static_cast<harmony::Strain>(strainIndex);
        for (const int bars : {2, 4, 8}) {
            for (std::uint64_t seed = 1; seed <= 4; ++seed) {
                harmony::GenerateOptions matrix;
                matrix.key = key;
                matrix.bars = bars;
                matrix.seed = seed * 977 + static_cast<std::uint64_t>(strainIndex);
                matrix.blend = harmony::single(strain);

                const auto generated = harmony::generateProgression(matrix);
                CHECK(generated.progression.bars() == bars);
                CHECK(!generated.progression.events().empty());

                int diatonic = 0;
                for (const auto& event : generated.progression.events()) {
                    if (matrix.key.contains(event.chord.root())) ++diatonic;
                }
                CHECK(diatonic >= 1);
                CHECK(generated.progression == harmony::generateProgression(matrix).progression);

                arrange::ArrangeOptions arrangeOptions;
                arrangeOptions.seed = matrix.seed;
                const auto song = arrange::arrangeSection(
                    generated.progression, generated.profile.groove, generated.profile.bass,
                    generated.profile.accent, generated.profile.dominant, arrangeOptions);

                REQUIRE(song.tracks.size() == 4);
                const std::array<int, 4> expectedChannels{1, 2, 3, 4};
                for (std::size_t t = 0; t < song.tracks.size(); ++t) {
                    CHECK(!song.tracks[t].notes.empty());
                    for (const auto& note : song.tracks[t].notes) {
                        CHECK(note.channel == expectedChannels[t]);
                        CHECK(note.lengthBeats > 0.0);
                        CHECK(note.velocity >= 1);
                        CHECK(note.velocity <= 127);
                        if (t == 1) {
                            CHECK(note.pitch >= 28);
                            CHECK(note.pitch <= 47);
                        } else {
                            CHECK(note.pitch >= 48);
                            CHECK(note.pitch <= 84);
                        }
                    }
                }

                const auto bytes = song.toSmf();
                CHECK(validSmf(bytes, 5));
                const auto again = arrange::arrangeSection(
                    generated.progression, generated.profile.groove, generated.profile.bass,
                    generated.profile.accent, generated.profile.dominant, arrangeOptions);
                CHECK(again.toSmf() == bytes);
            }
        }
    }

    // The drum track is opt-in; when requested it appears on channel 10.
    harmony::GenerateOptions options;
    options.key = key;
    options.bars = 4;
    options.seed = 3;
    const auto generated = harmony::generateProgression(options);
    arrange::ArrangeOptions withDrums;
    withDrums.drums = true;
    const auto song = arrange::arrangeSection(generated.progression, generated.profile.groove,
                                              generated.profile.bass, generated.profile.accent,
                                              generated.profile.dominant, withDrums);
    CHECK(song.tracks.size() == 5);
    CHECK(validSmf(song.toSmf(), 6));
    for (const auto& note : song.tracks[4].notes) {
        CHECK(drumNotes.count(note.pitch) == 1);
    }
}

// ===========================================================================
// Plugin surface: parameters, bridge protocol, state
// ===========================================================================

TEST_CASE("smokinmelody registers every parameter and meter", "[smokinmelody][plugin]") {
    SmokinmelodyPlugin plugin;
    CHECK(plugin.params().size() == SmokinmelodyPlugin::kNumParams);
    CHECK(plugin.params().size() == static_cast<int>(opk::generated::kSmokinmelodyParams.size()));
    CHECK(plugin.meters().size() == 2);
    CHECK(plugin.info().name == "SmokinMelody");
    CHECK(plugin.info().isInstrument);
    CHECK(plugin.params().find("seed") == SmokinmelodyPlugin::kSeed);
    CHECK(plugin.params().find("strain_a") == SmokinmelodyPlugin::kStrainA);
    CHECK(plugin.params().find("weight_neo_soul") == SmokinmelodyPlugin::kWeightNeoSoul);

    // Ids are lowercase and unique.
    std::set<std::string_view> ids;
    for (int i = 0; i < plugin.params().size(); ++i) {
        const auto id = plugin.params().info(i).id;
        CHECK(ids.insert(id).second);
        for (const char c : id) {
            CHECK(!(c >= 'A' && c <= 'Z'));
        }
    }
}

TEST_CASE("smokinmelody defaults match the original APVTS", "[smokinmelody][plugin]") {
    SmokinmelodyPlugin plugin;
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kSeed) == 1.0f);
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kBars) == 1.0f);
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kRoot) == 6.0f);
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kMode) == 1.0f);
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kStrainA) == 0.0f);
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kStrainB) == 8.0f);
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kBlend) == 0.3f);
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kAudition) == 1.0f);
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kSwing) == 0.18f);
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kComplexity) == 0.55f);

    const std::string json = plugin.uiStateJson();
    CHECK(contains(json, "\"bars\":4"));
    CHECK(contains(json, "\"seed\":1"));
    CHECK(contains(json, "\"key\":\"F#\""));
    CHECK(contains(json, "\"mode\":\"naturalMinor\""));
    CHECK(contains(json, "\"strainA\":0"));
    CHECK(contains(json, "\"strainB\":8"));
    CHECK(contains(json, "\"blendMode\":\"pair\""));
    CHECK(contains(json, "\"audition\":true"));

    // Four chord events, each with a symbol, a roman numeral and a voicing.
    CHECK(countOf(json, "\"symbol\":") == 4);
    CHECK(countOf(json, "\"roman\":") == 4);
    CHECK(countOf(json, "\"voicing\":") == 4);
    CHECK(contains(json, "\"voicing\":["));
    CHECK(!contains(json, "\"voicing\":[]"));

    // Four tracks in the original order, each with notes.
    const std::array<std::string_view, 4> ids{"progression", "bass", "accents", "rhythm"};
    for (const auto id : ids) {
        CHECK(contains(json, std::string("\"id\":\"") + std::string(id) + "\""));
    }
    CHECK(contains(json, "\"name\":\"Progression\""));
    CHECK(contains(json, "\"name\":\"Bass\""));
    CHECK(contains(json, "\"name\":\"Accents\""));
    CHECK(contains(json, "\"name\":\"Rhythm\""));

    // The nine-way weights sum to one (default pair: 30% trap, 70% neo-soul).
    CHECK(contains(json, "\"weights\":{\"trap\":0.3,\"drill\":0,\"house\":0,\"pop\":0,"
                         "\"jazz\":0,\"gospel\":0,\"hip-hop\":0,\"rnb\":0,\"neo-soul\":0.7}"));
    CHECK(contains(json, "\"label\":\"Neo Soul x Trap\""));
}

TEST_CASE("smokinmelody parameter edits regenerate the loop", "[smokinmelody][plugin]") {
    SmokinmelodyPlugin plugin;

    setParam(plugin, SmokinmelodyPlugin::kBars, 2.0f); // 8 bars
    CHECK(contains(plugin.uiStateJson(), "\"bars\":8"));

    setParam(plugin, SmokinmelodyPlugin::kRoot, 9.0f);
    CHECK(contains(plugin.uiStateJson(), "\"key\":\"A\""));

    setParam(plugin, SmokinmelodyPlugin::kMode, 2.0f);
    CHECK(contains(plugin.uiStateJson(), "\"mode\":\"dorian\""));

    setParam(plugin, SmokinmelodyPlugin::kStrainA, 4.0f);
    CHECK(contains(plugin.uiStateJson(), "\"strainA\":4"));

    // 2-bar section: two chord events.
    setParam(plugin, SmokinmelodyPlugin::kBars, 0.0f);
    CHECK(countOf(plugin.uiStateJson(), "\"symbol\":") == 2);
}

TEST_CASE("smokinmelody puff and dice answer with a fresh take", "[smokinmelody][plugin]") {
    SmokinmelodyPlugin plugin;
    plugin.uiAction("generate.puff", {});
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kSeed) == 2.0f);
    CHECK(contains(plugin.uiStateJson(), "\"seed\":2"));

    // The dice is deterministic from the current seed (seeded RNG, no clock).
    const float before = plugin.paramValue(SmokinmelodyPlugin::kSeed);
    plugin.uiAction("generate.random", {});
    const float after = plugin.paramValue(SmokinmelodyPlugin::kSeed);
    CHECK(after >= 1.0f);
    CHECK(after <= 999999.0f);
    CHECK(after != before);
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kBlendMode) == 0.0f);

    // Same seed, same dice.
    SmokinmelodyPlugin other;
    other.uiAction("generate.puff", {});
    other.uiAction("generate.random", {});
    CHECK(other.paramValue(SmokinmelodyPlugin::kSeed) == after);
}

TEST_CASE("smokinmelody audition switch is a parameter", "[smokinmelody][plugin]") {
    SmokinmelodyPlugin plugin;
    setParam(plugin, SmokinmelodyPlugin::kAudition, 0.0f);
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kAudition) == 0.0f);
    CHECK(contains(plugin.uiStateJson(), "\"audition\":false"));
}

TEST_CASE("smokinmelody under-the-hood settings reach the engine", "[smokinmelody][plugin]") {
    SmokinmelodyPlugin plugin;
    setParam(plugin, SmokinmelodyPlugin::kRegisterLow, 55.0f);
    setParam(plugin, SmokinmelodyPlugin::kRegisterHigh, 79.0f);
    setParam(plugin, SmokinmelodyPlugin::kRegisterSpan, 16.0f);
    setParam(plugin, SmokinmelodyPlugin::kBassBehavior, 2.0f);   // walk
    setParam(plugin, SmokinmelodyPlugin::kAccentBehavior, 2.0f); // plucks
    setParam(plugin, SmokinmelodyPlugin::kDrumBank, 3.0f);       // house
    setParam(plugin, SmokinmelodyPlugin::kTempo, 96.0f);

    const std::string json = plugin.uiStateJson();
    CHECK(contains(json, "\"register\":{\"low\":55,\"high\":79,\"maxSpan\":16}"));
    CHECK(contains(json, "\"bassBehavior\":\"walk\""));
    CHECK(contains(json, "\"accentBehavior\":\"plucks\""));
    CHECK(contains(json, "\"drumBank\":\"house\""));
    CHECK(contains(json, "\"tempo\":96"));

    // A register inverted by the user is repaired like the original.
    setParam(plugin, SmokinmelodyPlugin::kRegisterLow, 80.0f);
    setParam(plugin, SmokinmelodyPlugin::kRegisterHigh, 70.0f);
    CHECK(contains(plugin.uiStateJson(), "\"register\":{\"low\":80,\"high\":92,\"maxSpan\":16}"));
}

TEST_CASE("smokinmelody custom weights take over and pair edits release them",
          "[smokinmelody][plugin]") {
    SmokinmelodyPlugin plugin;
    for (int i = 0; i < SmokinmelodyPlugin::kStrainCount; ++i) {
        setParam(plugin, static_cast<SmokinmelodyPlugin::Param>(
                              SmokinmelodyPlugin::kWeightTrap + i), 0.0f);
    }
    setParam(plugin, SmokinmelodyPlugin::kWeightJazz, 0.2f);
    setParam(plugin, SmokinmelodyPlugin::kWeightNeoSoul, 0.8f);
    setParam(plugin, SmokinmelodyPlugin::kBlendMode, 1.0f);

    std::string json = plugin.uiStateJson();
    CHECK(contains(json, "\"blendMode\":\"custom\""));
    CHECK(contains(json, "\"jazz\":0.2"));
    CHECK(contains(json, "\"neo-soul\":0.8"));

    // A pair edit takes the engine back to the A x B blend.
    setParam(plugin, SmokinmelodyPlugin::kStrainA, 2.0f);
    json = plugin.uiStateJson();
    CHECK(contains(json, "\"blendMode\":\"pair\""));
    CHECK(contains(json, "\"house\":"));

    // The Blend Lab shortcuts write parameters and switch to custom mode.
    plugin.uiAction("blend.solo.gospel", {});
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kBlendMode) == 1.0f);
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kWeightGospel) == 1.0f);
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kWeightTrap) == 0.0f);

    plugin.uiAction("blend.sync", {});
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kBlendMode) == 1.0f);
    CHECK(plugin.paramValue(SmokinmelodyPlugin::kWeightHouse) > 0.0f);
}

TEST_CASE("smokinmelody track mute and solo filter the output", "[smokinmelody][plugin]") {
    SmokinmelodyPlugin plugin;

    setParam(plugin, SmokinmelodyPlugin::kTrackBassMute, 1.0f);
    std::string json = plugin.uiStateJson();
    CHECK(contains(json, "\"id\":\"bass\""));
    CHECK(contains(json, "\"id\":\"bass\",\"name\":\"Bass\",\"channel\":2,\"muted\":true"));
    CHECK(contains(json, "\"muted\":true,\"soloed\":false,\"notes\":0"));
    // The other tracks keep their notes.
    CHECK(!contains(json, "\"id\":\"progression\",\"name\":\"Progression\",\"channel\":1,"
                          "\"muted\":true"));

    setParam(plugin, SmokinmelodyPlugin::kTrackBassMute, 0.0f);
    setParam(plugin, SmokinmelodyPlugin::kTrackBassSolo, 1.0f);
    json = plugin.uiStateJson();
    CHECK(contains(json, "\"muted\":false,\"soloed\":true"));
    // Only the bass survives solo.
    CHECK(countOf(json, "\"notes\":0") >= 3);
}

TEST_CASE("smokinmelody player ledger keeps takes and survives state", "[smokinmelody][plugin]") {
    SmokinmelodyPlugin plugin;
    setParam(plugin, SmokinmelodyPlugin::kPlayerEnabled, 1.0f);

    plugin.uiAction("player.next", {});
    std::string json = plugin.uiStateJson();
    CHECK(contains(json, "\"ledgerSize\":1"));
    CHECK(contains(json, "\"seed\":2"));
    CHECK(contains(json, "\"ledger\":[{\"id\":\"take-"));

    plugin.uiAction("player.like", {});
    json = plugin.uiStateJson();
    CHECK(contains(json, "\"favorite\":true"));

    const auto state = savePluginState(plugin);

    SmokinmelodyPlugin reloaded;
    REQUIRE(loadPluginState(reloaded, state));
    const std::string reloadedJson = reloaded.uiStateJson();
    CHECK(contains(reloadedJson, "\"ledgerSize\":1"));
    CHECK(contains(reloadedJson, "\"favorite\":true"));
    CHECK(contains(reloadedJson, "\"seed\":2"));

    // Clear drops unkept takes only.
    plugin.uiAction("player.next", {});
    plugin.uiAction("player.clear", {});
    json = plugin.uiStateJson();
    CHECK(contains(json, "\"ledgerSize\":1"));

    plugin.uiAction("player.reset", {});
    CHECK(contains(plugin.uiStateJson(), "\"ledgerSize\":0"));
}

TEST_CASE("smokinmelody midi export writes a type-1 SMF", "[smokinmelody][plugin]") {
    SmokinmelodyPlugin plugin;
    const auto path = std::filesystem::temp_directory_path() /
                      "opk-smokinmelody-export-test.mid";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);

    plugin.uiAction("midi.export", path.string());
    REQUIRE(std::filesystem::exists(path));

    std::ifstream stream(path, std::ios::binary);
    std::vector<std::uint8_t> bytes;
    bytes.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    CHECK(validSmf(bytes, 5)); // tempo track + four MIDI tracks
    CHECK(contains(plugin.uiStateJson(), "\"export\":{\"ok\":true"));

    std::filesystem::remove(path, ignored);
}

// ===========================================================================
// OPK contract: determinism, extremes, state round-trip, block sizes
// ===========================================================================

TEST_CASE("smokinmelody processing is deterministic", "[smokinmelody][opk]") {
    SmokinmelodyPlugin first;
    SmokinmelodyPlugin second;
    first.prepare(opk::PrepareContext{48000.0, 512});
    second.prepare(opk::PrepareContext{48000.0, 512});

    const auto a = render(first);
    const auto b = render(second);
    CHECK(a.left == b.left);
    CHECK(a.right == b.right);
    CHECK(a.snapshot == b.snapshot);

    // Audible output, finite and bounded.
    CHECK(peakOf(a.left) > 0.0f);
    CHECK(allFinite(a.left));
    CHECK(allFinite(a.right));
    CHECK(peakOf(a.left) < 8.0f);
}

TEST_CASE("smokinmelody survives parameter extremes", "[smokinmelody][opk]") {
    SmokinmelodyPlugin low;
    SmokinmelodyPlugin high;
    for (int i = 0; i < SmokinmelodyPlugin::kNumParams; ++i) {
        low.paramChanged(i, low.params().info(i).min);
        high.paramChanged(i, high.params().info(i).max);
    }
    low.prepare(opk::PrepareContext{44100.0, 256});
    high.prepare(opk::PrepareContext{96000.0, 256});

    for (auto* plugin : {&low, &high}) {
        const auto result = render(*plugin, 256, 8);
        CHECK(allFinite(result.left));
        CHECK(allFinite(result.right));
        CHECK(peakOf(result.left) < 8.0f);
        CHECK(!result.snapshot.empty());
    }
}

TEST_CASE("smokinmelody state round-trips every parameter", "[smokinmelody][opk]") {
    SmokinmelodyPlugin plugin;
    for (int i = 0; i < SmokinmelodyPlugin::kNumParams; ++i) {
        const auto& info = plugin.params().info(i);
        // A value inside the range, offset from the default.
        const float value = info.min + (info.max - info.min) * ((i % 7) + 1) / 8.0f;
        plugin.paramChanged(i, value);
    }
    const auto state = savePluginState(plugin);

    SmokinmelodyPlugin reloaded;
    REQUIRE(loadPluginState(reloaded, state));
    for (int i = 0; i < SmokinmelodyPlugin::kNumParams; ++i) {
        CHECK(reloaded.paramValue(i) == plugin.paramValue(i));
    }
    // The reloaded instance regenerated once from the loaded parameters.
    const int barIndex = std::clamp(
        static_cast<int>(std::lround(plugin.paramValue(SmokinmelodyPlugin::kBars))), 0, 2);
    CHECK(contains(reloaded.uiStateJson(), "\"bars\":" + std::to_string(
                                                             SmokinmelodyPlugin::kBarChoices[
                                                                 static_cast<std::size_t>(barIndex)])));
}

TEST_CASE("smokinmelody state rejects a corrupt chunk", "[smokinmelody][opk]") {
    SmokinmelodyPlugin plugin;
    auto state = savePluginState(plugin);
    state[state.size() - 1] = static_cast<std::byte>(0x7F);
    CHECK_FALSE(loadPluginState(plugin, state));
}

TEST_CASE("smokinmelody processes odd block sizes and mono", "[smokinmelody][opk]") {
    SmokinmelodyPlugin plugin;
    plugin.prepare(opk::PrepareContext{48000.0, 64});

    for (const int frames : {1, 3, 16, 64, 63, 512}) {
        std::vector<float> mono(static_cast<std::size_t>(frames), 0.0f);
        float* channels[1] = {mono.data()};
        opk::ProcessContext context;
        context.sampleRate = 48000.0;
        context.maxBlockSize = frames;
        context.transport.playing = true;
        context.transport.bpm = 120.0;
        plugin.process(context, opk::AudioBlock{channels, 1, frames}, {});
        CHECK(allFinite(mono));
        CHECK(peakOf(mono) < 8.0f);
    }
}

TEST_CASE("smokinmelody follows the host transport", "[smokinmelody][opk]") {
    SmokinmelodyPlugin plugin;
    plugin.prepare(opk::PrepareContext{48000.0, 512});

    const auto stopped = render(plugin, 512, 2, /*playing=*/false, 32.0);
    CHECK(peakOf(stopped.left) == 0.0f);

    const auto playing = render(plugin, 512, 8, /*playing=*/true, 32.0);
    CHECK(peakOf(playing.left) > 0.0f);
    CHECK(allFinite(playing.left));
}

TEST_CASE("smokinmelody notes from the host audition the synth", "[smokinmelody][opk]") {
    SmokinmelodyPlugin plugin;
    plugin.prepare(opk::PrepareContext{48000.0, 512});
    setParam(plugin, SmokinmelodyPlugin::kAudition, 0.0f); // silence the generated loop

    std::vector<float> left(512, 0.0f);
    std::vector<float> right(512, 0.0f);
    float* channels[2] = {left.data(), right.data()};
    opk::EventList events;
    opk::Event noteOn;
    noteOn.type = opk::EventType::NoteOn;
    noteOn.note = 60;
    noteOn.value = 0.8f;
    events.add(noteOn);
    opk::ProcessContext context;
    context.sampleRate = 48000.0;
    context.maxBlockSize = 512;
    context.transport.playing = true;
    plugin.process(context, opk::AudioBlock{channels, 2, 512}, events.view());

    CHECK(peakOf(left) > 0.0f);
    CHECK(allFinite(left));
}
