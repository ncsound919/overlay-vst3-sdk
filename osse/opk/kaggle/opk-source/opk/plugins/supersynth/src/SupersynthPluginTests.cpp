// Host-free tests for the SuperSynth OPK port. Covers the original drum-kit
// wiring contract plus determinism, audibility, extreme values, engine sweep,
// keymap/JSON parsing and state round-trip.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "SupersynthPlugin.h"

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 256;
constexpr float kPi = 3.14159265358979323846f;

struct Render {
    std::uint64_t hash = 1469598103934665603ull;
    bool finite = true;
    float peak = 0.0f;
};

void hashFloat(std::uint64_t& hash, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; ++i) {
        hash ^= (bits >> (8 * i)) & 0xFFu;
        hash *= 1099511628211ull;
    }
}

// Renders `blocks` blocks of silence through the plugin, optionally firing a
// note-on in the first block and a note-off at the start of the second.
Render render(opk::plugins::SupersynthPlugin& plugin, int blocks = 3, int note = 60,
              bool sendNote = true) {
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    Render result;

    for (int block = 0; block < blocks; ++block) {
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        float* channels[2] = {left.data(), right.data()};

        opk::EventList events;
        if (sendNote && block == 0) {
            opk::Event event;
            event.type = opk::EventType::NoteOn;
            event.note = static_cast<std::int16_t>(note);
            event.value = 0.8f;
            events.add(event);
        } else if (sendNote && block == 1) {
            opk::Event event;
            event.type = opk::EventType::NoteOff;
            event.note = static_cast<std::int16_t>(note);
            events.add(event);
        }

        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = kBlockSize;
        plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, events.view());

        for (int i = 0; i < kBlockSize; ++i) {
            for (const float sample : {left[static_cast<std::size_t>(i)],
                                       right[static_cast<std::size_t>(i)]}) {
                result.finite = result.finite && std::isfinite(sample);
                result.peak = std::max(result.peak, std::fabs(sample));
                hashFloat(result.hash, sample);
            }
        }
    }
    return result;
}

void writeLittleEndian(std::vector<std::uint8_t>& bytes, std::uint32_t value, int count) {
    for (int i = 0; i < count; ++i) bytes.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xFFu));
}

std::filesystem::path writeTestWav(const std::string& name, int frames = 512) {
    std::vector<std::uint8_t> bytes;
    const char riff[] = "RIFF";
    bytes.insert(bytes.end(), riff, riff + 4);
    const std::uint32_t dataBytes = static_cast<std::uint32_t>(frames * 2);
    writeLittleEndian(bytes, 36u + dataBytes, 4);
    const char wave[] = "WAVE";
    bytes.insert(bytes.end(), wave, wave + 4);
    const char fmt[] = "fmt ";
    bytes.insert(bytes.end(), fmt, fmt + 4);
    writeLittleEndian(bytes, 16u, 4);       // fmt chunk size
    writeLittleEndian(bytes, 1u, 2);        // PCM
    writeLittleEndian(bytes, 1u, 2);        // mono
    writeLittleEndian(bytes, 44100u, 4);    // sample rate
    writeLittleEndian(bytes, 88200u, 4);    // byte rate
    writeLittleEndian(bytes, 2u, 2);        // block align
    writeLittleEndian(bytes, 16u, 2);       // bits
    const char data[] = "data";
    bytes.insert(bytes.end(), data, data + 4);
    writeLittleEndian(bytes, dataBytes, 4);
    for (int i = 0; i < frames; ++i) {
        const auto value = static_cast<std::int16_t>(
            12000.0 * std::sin(2.0 * 3.141592653589793 * 220.0 * i / 44100.0));
        writeLittleEndian(bytes, static_cast<std::uint16_t>(value), 2);    }
    const auto path = std::filesystem::temp_directory_path() / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return path;
}

const char* const kExpectedDrums[] = {
    "Roland TR-808", "LinnDrum LM-2", "E-mu Drumulator", "Boss DR-550", "Korg M1 Drums",
    "Korg Minipops", "Linn LM-1",    "Linn LM-2",       "Oberheim DMX WAV", "Simmons SDS-5",
    "Vermona DRM1",  "Vox DrumBox",
};

} // namespace

// ---------------------------------------------------------------- wiring ----
TEST_CASE("engine order contract contains every drum machine", "[supersynth][wiring]") {
    opk::plugins::SupersynthPlugin plugin;
    REQUIRE(plugin.engineCount() == 46);
    REQUIRE(plugin.params().info(opk::plugins::SupersynthPlugin::kEngine).max == 45.0f);
    // Native order: Combinator at 32, then the twelve drum machines.
    for (int i = 0; i < 12; ++i) {
        const auto* engine = plugin.engineAt(33 + i);
        REQUIRE(engine != nullptr);
        CHECK(std::string(engine->getName()) == kExpectedDrums[i]);
    }
    CHECK(std::string(plugin.engineAt(32)->getName()) == "Combinator 8-Layer");
    CHECK(std::string(plugin.engineAt(45)->getName()) == "WT+Granular Hybrid");
}

TEST_CASE("sample WAV drum engine loads and plays a slot", "[supersynth][drums]") {
    const auto path = writeTestWav("opk_supersynth_test_kick.wav");
    ss::SampleWavDrumEngine engine(ss::String("Test Kit"));
    engine.prepare(ss::EngineContext{kSampleRate, kBlockSize});
    REQUIRE(engine.loadWavSlot(ss::File(path.string()), 36, ss::String("Kick"), -1));
    CHECK(engine.getSlotCount() == 1);

    ss::MidiBuffer midi;
    midi.addEvent(ss::MidiMessage::noteOn(1, 36, 0.9f), 0);
    ss::AudioBuffer buffer(2, kBlockSize);
    buffer.clear();
    engine.process(buffer, midi);
    float peak = 0.0f;
    for (int i = 0; i < kBlockSize; ++i) peak = std::max(peak, std::fabs(buffer.getSample(0, i)));
    CHECK(peak > 1.0e-4f);

    std::filesystem::remove(path);
}

// ----------------------------------------------------------- determinism ----
TEST_CASE("supersynth render is deterministic", "[supersynth]") {
    opk::plugins::SupersynthPlugin a;
    opk::plugins::SupersynthPlugin b;
    a.paramChanged(opk::plugins::SupersynthPlugin::kEngine, 18);
    b.paramChanged(opk::plugins::SupersynthPlugin::kEngine, 18);
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("granular engine is deterministic across instances", "[supersynth]") {
    opk::plugins::SupersynthPlugin a;
    opk::plugins::SupersynthPlugin b;
    a.paramChanged(opk::plugins::SupersynthPlugin::kEngine, 45);
    b.paramChanged(opk::plugins::SupersynthPlugin::kEngine, 45);
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("modulation engine render is finite and audible", "[supersynth][mod]") {
    opk::plugins::SupersynthPlugin plugin;
    plugin.paramChanged(opk::plugins::SupersynthPlugin::kEngine, 18); // Jupiter-6
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 1.0e-5f);
    CHECK(result.peak < 10.0f);
}

TEST_CASE("mod matrix changes the render", "[supersynth][mod]") {
    using Plugin = opk::plugins::SupersynthPlugin;
    Plugin a;
    Plugin b;
    a.paramChanged(Plugin::kEngine, 18);
    b.paramChanged(Plugin::kEngine, 18);
    b.paramChanged(Plugin::modSlotParam(0, Plugin::kSlotSrc), 1.0f); // LFO1
    b.paramChanged(Plugin::modSlotParam(0, Plugin::kSlotDst), 15.0f); // Master Gain
    b.paramChanged(Plugin::modSlotParam(0, Plugin::kSlotAmt), 1.0f);
    b.paramChanged(Plugin::modLfoParam(0, Plugin::kLfoDepth), 1.0f);
    CHECK(render(a).hash != render(b).hash);
}

// -------------------------------------------------------------- extremes ----
TEST_CASE("extreme parameter values stay finite", "[supersynth][extremes]") {
    for (int p = 0; p < opk::plugins::SupersynthPlugin::kNumParams; ++p) {
        opk::plugins::SupersynthPlugin plugin;
        plugin.paramChanged(p, plugin.params().info(p).max);
        const Render result = render(plugin, 2);
        INFO("parameter " << p << " (" << plugin.params().info(p).id << ")");
        CHECK(result.finite);
        CHECK(result.peak < 100.0f);
    }
    for (int p = 0; p < opk::plugins::SupersynthPlugin::kNumParams; ++p) {
        opk::plugins::SupersynthPlugin plugin;
        plugin.paramChanged(p, plugin.params().info(p).min);
        const Render result = render(plugin, 2);
        INFO("parameter " << p << " min");
        CHECK(result.finite);
    }
}

TEST_CASE("every engine renders finite audio", "[supersynth][engines]") {
    for (int engine = 0; engine < 46; ++engine) {
        opk::plugins::SupersynthPlugin plugin;
        plugin.paramChanged(opk::plugins::SupersynthPlugin::kEngine, static_cast<float>(engine));
        const Render result = render(plugin, 3);
        INFO("engine " << engine << " " << plugin.engineAt(engine)->getName());
        CHECK(result.finite);
        CHECK(result.peak < 10.0f);
    }
}

// ----------------------------------------------------------------- state ----
TEST_CASE("plugin state round-trips parameters and engine state", "[supersynth][state]") {
    using Plugin = opk::plugins::SupersynthPlugin;
    Plugin source;
    source.paramChanged(Plugin::kEngine, 18.0f);
    source.paramChanged(Plugin::kSynthCutoff, 1234.0f);
    source.paramChanged(Plugin::kGain, 0.42f);
    source.setEngineStateNow(18, "{\"cutoff\": 5000, \"resonance\": 3, \"pulse\": true}");

    std::array<std::byte, 1 << 16> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    Plugin destination;
    REQUIRE(destination.loadState(reader));
    CHECK(destination.paramValue(Plugin::kEngine) == Catch::Approx(18.0f));
    CHECK(destination.paramValue(Plugin::kSynthCutoff) == Catch::Approx(1234.0f));
    CHECK(destination.paramValue(Plugin::kGain) == Catch::Approx(0.42f));

    auto* sourceModel = dynamic_cast<ss::ModelEngine*>(source.engineAt(18));
    auto* destinationModel = dynamic_cast<ss::ModelEngine*>(destination.engineAt(18));
    REQUIRE(sourceModel != nullptr);
    REQUIRE(destinationModel != nullptr);
    CHECK(sourceModel->getVoiceJson() == destinationModel->getVoiceJson());
}

TEST_CASE("engine state JSON action reaches the engine", "[supersynth][state][ui]") {
    using Plugin = opk::plugins::SupersynthPlugin;
    Plugin plugin;
    const std::string state = plugin.uiAction("setEngineState", "32|{\"channels\":[{\"enabled\":true,\"engineIndex\":2,\"gain\":0.5}]}");
    CHECK_FALSE(state.empty());
    auto* combinator = dynamic_cast<ss::CombinatorEngine*>(plugin.engineAt(32));
    REQUIRE(combinator != nullptr);
    CHECK(combinator->getStateAsJson().str().find("\"enabled\":true") != std::string::npos);
}

TEST_CASE("factory programs set parameters", "[supersynth][programs]") {
    using Plugin = opk::plugins::SupersynthPlugin;
    Plugin plugin;
    CHECK(plugin.numPrograms() == 5);
    plugin.setProgram(1);
    CHECK(plugin.currentProgram() == 1);
    CHECK(plugin.paramValue(Plugin::kEngine) == Catch::Approx(23.0f));
    CHECK(plugin.paramValue(Plugin::kGain) == Catch::Approx(0.78f));
    CHECK(std::string(plugin.programName(1)) == "Warm MemoryMoog Pad");
}

// --------------------------------------------------------- json/keymap ------
TEST_CASE("json parser round-trips nested values", "[supersynth][json]") {
    const std::string text = "{\"a\":[1,2.5,\"x\",true,null],\"b\":{\"c\":-3}}";
    const ss::JsonValue value = ss::JsonValue::parse(text);
    REQUIRE(value.isObject());
    REQUIRE(value.get("a").isArray());
    CHECK(value.get("a").size() == 5);
    CHECK(value.get("a")[1].toFloat() == Catch::Approx(2.5f));
    CHECK(value.get("a")[2].toString() == "x");
    CHECK(value.get("b").get("c").toInt() == -3);
    const ss::JsonValue reparsed = ss::JsonValue::parse(value.serialize());
    CHECK(reparsed.get("b").get("c").toInt() == -3);
}

TEST_CASE("keymap file parses regions", "[supersynth][keymap]") {
    const auto path = std::filesystem::temp_directory_path() / "opk_supersynth_keymap.json";
    {
        std::ofstream out(path);
        out << "{\"regions\":[{\"start\":0,\"length\":128,\"rootNote\":36},"
               "{\"start\":128,\"length\":64,\"rootNote\":48,\"rate\":2.0}]}";
    }
    std::vector<ss::KeymapRegion> regions;
    REQUIRE(ss::loadKeymapFile(ss::File(path.string()), regions));
    REQUIRE(regions.size() == 2);
    CHECK(regions[0].rootNote == 36);
    CHECK(regions[1].rate == Catch::Approx(2.0));
    CHECK(ss::findRegionIn(regions, 49) == 1);
    std::filesystem::remove(path);
}
