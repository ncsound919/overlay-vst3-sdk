// Host-free tests for the Chop Station OPK port.
//
// The original JUCE test suite (ChopTests.cpp) is re-expressed here against
// opk::Plugin: silence without a sample, load + trigger, chop modes, zones,
// swing/warp/scale math, note repeat, arp, resampling capture and the console
// marker/zone/send round-trip. Added for OPK: parameter-surface checks,
// determinism, extreme values, state round-trip and block-size handling.

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <new>
#include <span>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "ChopStationPlugin.h"

using opk::plugins::ChopStationPlugin;

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;

std::filesystem::path writeTestWav(const std::string& name = "opk_chop_station_test.wav") {
    const std::filesystem::path path = std::filesystem::temp_directory_path() / name;
    constexpr int frames = 48000;
    std::vector<std::int16_t> samples(static_cast<std::size_t>(frames) * 2);

    for (int i = 0; i < frames; ++i) {
        // 4 distinct bursts so slicing finds boundaries.
        float v = 0.0f;
        const int seg = i / 12000;
        if ((i % 12000) < 6000) {
            v = 0.5f * std::sin(0.05f * static_cast<float>(i % 12000) * static_cast<float>(seg + 1));
        }
        const auto value = static_cast<std::int16_t>(v * 32767.0f);
        samples[static_cast<std::size_t>(i) * 2] = value;
        samples[static_cast<std::size_t>(i) * 2 + 1] = value;
    }

    const std::uint32_t dataBytes = static_cast<std::uint32_t>(samples.size() * 2);
    std::ofstream out(path, std::ios::binary);
    auto u32 = [&out](std::uint32_t value) {
        const char bytes[4] = {static_cast<char>(value & 0xFF), static_cast<char>((value >> 8) & 0xFF),
                               static_cast<char>((value >> 16) & 0xFF),
                               static_cast<char>((value >> 24) & 0xFF)};
        out.write(bytes, 4);
    };
    auto u16 = [&out](std::uint16_t value) {
        const char bytes[2] = {static_cast<char>(value & 0xFF), static_cast<char>((value >> 8) & 0xFF)};
        out.write(bytes, 2);
    };
    out.write("RIFF", 4);
    u32(36 + dataBytes);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    u32(16);
    u16(1);          // PCM
    u16(2);          // stereo
    u32(48000);      // sample rate
    u32(48000 * 4);  // byte rate
    u16(4);          // block align
    u16(16);         // bits
    out.write("data", 4);
    u32(dataBytes);
    out.write(reinterpret_cast<const char*>(samples.data()), dataBytes);
    return path;
}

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

opk::Event noteOn(int note, float velocity) {
    opk::Event event;
    event.type = opk::EventType::NoteOn;
    event.note = static_cast<std::int16_t>(note);
    event.value = velocity;
    return event;
}

opk::Event noteOff(int note) {
    opk::Event event;
    event.type = opk::EventType::NoteOff;
    event.note = static_cast<std::int16_t>(note);
    return event;
}

void processBlock(ChopStationPlugin& plugin, std::vector<float>& left, std::vector<float>& right,
                  const std::vector<opk::Event>& events = {}) {
    float* channels[2] = {left.data(), right.data()};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlockSize;
    plugin.process(context, opk::AudioBlock{channels, 2, static_cast<int>(left.size())},
                   std::span<const opk::Event>(events.data(), events.size()));
}

Render render(ChopStationPlugin& plugin, int blocks, int note = 36, bool trigger = true,
              float velocity = 0.9f) {
    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    Render result;

    for (int block = 0; block < blocks; ++block) {
        std::vector<opk::Event> events;
        if (trigger && block == 0) events.push_back(noteOn(note, velocity));
        processBlock(plugin, left, right, events);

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

void prepare(ChopStationPlugin& plugin) {
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
}

std::filesystem::path loadTestSample(ChopStationPlugin& plugin,
                                     const std::string& name = "opk_chop_station_primary.wav") {
    const auto wav = writeTestWav(name);
    std::string error;
    REQUIRE(plugin.loadSample(wav.string(), error));
    return wav;
}

} // namespace

// ---------------------------------------------------------------------------
// Original suite: silence / load / trigger
// ---------------------------------------------------------------------------

TEST_CASE("no sample means silence", "[plugin][original]") {
    ChopStationPlugin plugin;
    prepare(plugin);

    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    processBlock(plugin, left, right, {noteOn(36, 0.9f)});

    for (int i = 0; i < kBlockSize; ++i) {
        CHECK(std::isfinite(left[static_cast<std::size_t>(i)]));
        CHECK(std::fabs(left[static_cast<std::size_t>(i)]) < 1.0e-6f);
    }
}

TEST_CASE("loaded sample triggers audible, finite audio", "[plugin][original]") {
    ChopStationPlugin plugin;
    prepare(plugin);
    loadTestSample(plugin);

    CHECK(plugin.engine().getSliceCount() >= 1);
    const Render result = render(plugin, 8);
    CHECK(result.finite);
    CHECK(result.peak > 0.001f);
}

// ---------------------------------------------------------------------------
// Original suite: chop modes
// ---------------------------------------------------------------------------

TEST_CASE("chop modes: grid, manual and threshold", "[plugin][original]") {
    ChopStationPlugin plugin;
    prepare(plugin);
    loadTestSample(plugin);

    plugin.resliceNow(0.45f, 16, 1, 8); // grid, 8 equal slices
    CHECK(plugin.engine().getSliceCount() == 8);

    std::vector<int> starts;
    plugin.engine().getSliceStarts(starts);
    const auto sample = plugin.engine().getSample();
    const int total = sample != nullptr ? sample->getNumSamples() : 0;
    REQUIRE(starts.size() >= 3);
    if (total > 0) {
        CHECK(starts[2] == Catch::Approx(total / 4).margin(total / 100));
    }

    plugin.engine().setManualMarker(0, 0.2f);
    plugin.engine().setManualMarker(1, 0.55f);
    plugin.engine().setManualMarker(2, 0.8f);
    CHECK(plugin.engine().getManualMarkerCount() == 3);

    plugin.resliceNow(0.45f, 16, 2, 8); // manual
    CHECK(plugin.engine().getSliceCount() == 4); // sample start + each marker

    plugin.resliceNow(0.45f, 16, 0, 8); // back to threshold
    CHECK(plugin.engine().getSliceCount() >= 1);
}

// ---------------------------------------------------------------------------
// Original suite: zones (keygroups, velocity layers, round robin)
// ---------------------------------------------------------------------------

TEST_CASE("zones: key ranges, round robin and keygroups", "[plugin][original]") {
    ChopStationPlugin plugin;
    prepare(plugin);
    const auto wav = loadTestSample(plugin);
    auto& engine = plugin.engine();

    std::string error;
    CHECK(plugin.loadLayerSample(1, wav.string(), error));
    CHECK(plugin.loadLayerSample(2, wav.string(), error));
    CHECK(engine.isZoneLoaded(1));
    CHECK(engine.isZoneLoaded(2));

    // Zone 0 keeps the low keys; zones 1 and 2 round robin the high keys.
    engine.setZoneMapping(0, 0, 59, 1, 127, 0, -1, 1.0f);
    engine.setZoneMapping(1, 60, 71, 1, 127, 1, -1, 1.0f);
    engine.setZoneMapping(2, 60, 71, 1, 127, 1, -1, 1.0f);

    const int zone0Before = engine.getZoneHits(0);
    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);

    processBlock(plugin, left, right, {noteOn(60, 0.9f)});
    const int hits1 = engine.getZoneHits(1) + engine.getZoneHits(2);
    CHECK(hits1 >= 1);
    CHECK(engine.getZoneHits(0) == zone0Before);

    processBlock(plugin, left, right, {noteOn(60, 0.9f)});
    const int hits2 = engine.getZoneHits(1) + engine.getZoneHits(2);
    CHECK(hits2 == hits1 + 1); // exactly one zone per round-robin hit

    // Keygroup: zone 1 plays its first slice transposed by note-root.
    engine.setZoneMapping(1, 60, 72, 1, 127, 0, 60, 1.0f);
    processBlock(plugin, left, right, {noteOn(72, 0.9f)});
    CHECK(engine.getZoneHits(1) >= 1);
    for (int i = 0; i < kBlockSize; ++i) CHECK(std::isfinite(left[static_cast<std::size_t>(i)]));

    // Restore full-range zones and release the held notes.
    engine.setZoneMapping(0, 0, 127, 1, 127, 0, -1, 1.0f);
    engine.setZoneMapping(1, 0, 127, 1, 127, 0, -1, 1.0f);
    engine.setZoneMapping(2, 0, 127, 1, 127, 0, -1, 1.0f);
    engine.allNotesOff();
}

// ---------------------------------------------------------------------------
// Original suite: sequencer math
// ---------------------------------------------------------------------------

TEST_CASE("swing, warp, clock and scale math", "[plugin][original]") {
    using chopstation::Engine;
    using chopstation::Settings;

    CHECK(Engine::stepDuration(1000.0, 0, 75.0f) == Catch::Approx(500.0));
    CHECK(Engine::stepDuration(1000.0, 1, 75.0f) == Catch::Approx(1500.0));
    CHECK(Engine::stepDuration(1000.0, 0, 50.0f) == Catch::Approx(1000.0));

    CHECK(Engine::warpRatio(90.0, 120.0) == Catch::Approx(4.0 / 3.0));
    CHECK(Engine::warpRatio(120.0, 120.0) == Catch::Approx(1.0));

    Settings settings;
    settings.hostBpm = 143.0f;
    settings.syncToHost = true;
    CHECK(Engine::effectiveBpm(settings) == Catch::Approx(143.0));
    settings.syncToHost = false;
    CHECK(Engine::effectiveBpm(settings) == Catch::Approx(120.0));

    CHECK(Engine::quantizeNote(61, 1) == 62);
    CHECK(Engine::quantizeNote(59, 2) == 60);
    CHECK(Engine::quantizeNote(61, 0) == 61);
}

// ---------------------------------------------------------------------------
// Original suite: note repeat and arpeggiator
// ---------------------------------------------------------------------------

TEST_CASE("note repeat fires from the internal clock", "[plugin][original]") {
    ChopStationPlugin plugin;
    prepare(plugin);
    loadTestSample(plugin);

    plugin.paramChanged(ChopStationPlugin::kBpm, 120.0f);
    plugin.paramChanged(ChopStationPlugin::kRepeatRate, 2.0f); // 1/16
    plugin.paramChanged(ChopStationPlugin::kNoteRepeat, 1.0f);

    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    processBlock(plugin, left, right, {noteOn(36, 0.9f)});

    const int before = plugin.engine().getRepeatCount();
    for (int block = 0; block < 94; ++block) processBlock(plugin, left, right);
    const int repeats = plugin.engine().getRepeatCount() - before;
    CHECK(repeats >= 6);
    CHECK(repeats <= 10);

    processBlock(plugin, left, right, {noteOff(36)});
    const int afterRelease = plugin.engine().getRepeatCount();
    for (int block = 0; block < 40; ++block) processBlock(plugin, left, right);
    CHECK(plugin.engine().getRepeatCount() == afterRelease);

    plugin.paramChanged(ChopStationPlugin::kNoteRepeat, 0.0f);
}

TEST_CASE("arpeggiator runs over held notes and stops on release", "[plugin][original]") {
    ChopStationPlugin plugin;
    prepare(plugin);
    loadTestSample(plugin);

    plugin.paramChanged(ChopStationPlugin::kBpm, 120.0f);
    plugin.paramChanged(ChopStationPlugin::kArpRate, 2.0f); // 1/16
    plugin.paramChanged(ChopStationPlugin::kArpOn, 1.0f);

    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    processBlock(plugin, left, right, {noteOn(36, 0.9f), noteOn(43, 0.9f)});

    const int before = plugin.engine().getArpCount();
    for (int block = 0; block < 94; ++block) processBlock(plugin, left, right);
    const int steps = plugin.engine().getArpCount() - before;
    CHECK(steps >= 6);
    CHECK(steps <= 10);

    processBlock(plugin, left, right, {noteOff(36), noteOff(43)});
    const int afterRelease = plugin.engine().getArpCount();
    for (int block = 0; block < 40; ++block) processBlock(plugin, left, right);
    CHECK(plugin.engine().getArpCount() == afterRelease);

    plugin.paramChanged(ChopStationPlugin::kArpOn, 0.0f);
}

// ---------------------------------------------------------------------------
// Original suite: resampling capture
// ---------------------------------------------------------------------------

TEST_CASE("resampling capture publishes the output as the primary sample", "[plugin][original]") {
    ChopStationPlugin plugin;
    prepare(plugin);
    loadTestSample(plugin);

    plugin.startResample();
    CHECK(plugin.isResampling());

    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    for (int block = 0; block < 6; ++block) {
        std::vector<opk::Event> events;
        if (block == 0) events.push_back(noteOn(36, 0.9f));
        processBlock(plugin, left, right, events);
    }

    CHECK(plugin.finishResample());
    CHECK_FALSE(plugin.isResampling());
    const auto sample = plugin.engine().getSample();
    REQUIRE(sample != nullptr);
    CHECK(sample->getNumSamples() > 0);
    CHECK(plugin.engine().getSliceCount() >= 1);
}

// ---------------------------------------------------------------------------
// Original suite: console edits and state
// ---------------------------------------------------------------------------

TEST_CASE("console edits survive a state round-trip", "[plugin][original][state]") {
    ChopStationPlugin plugin;
    prepare(plugin);
    const auto wav = loadTestSample(plugin);

    // Arm zone 2 exactly the way the console does, then load through the
    // same file action the bridge's chooser uses.
    plugin.uiAction("zoneTarget.2", "");
    plugin.uiAction("loadSample", wav.string());
    CHECK(plugin.engine().isZoneLoaded(2));
    CHECK(plugin.engine().getZoneFile(2) == wav.string());

    plugin.uiAction("zoneMapping", "2,48,72,20,110,2,60,0.75");
    CHECK(plugin.engine().getZoneKeyLo(2) == 48);
    CHECK(plugin.engine().getZoneKeyHi(2) == 72);
    CHECK(plugin.engine().getZoneVelLo(2) == 20);
    CHECK(plugin.engine().getZoneVelHi(2) == 110);
    CHECK(plugin.engine().getZoneRrGroup(2) == 2);
    CHECK(plugin.engine().getZoneRootNote(2) == 60);
    CHECK(plugin.engine().getZoneGain(2) == Catch::Approx(0.75f));

    // Markers added, moved and removed, with chop mode on Manual so each
    // edit re-slices the sample the way the console expects.
    plugin.paramChanged(ChopStationPlugin::kChopMode, 2.0f);
    plugin.uiAction("marker.clear", "");
    plugin.uiAction("marker.add", "0.25");
    plugin.uiAction("marker.add", "0.5");
    plugin.uiAction("marker.add", "0.75");
    CHECK(plugin.engine().getManualMarkerCount() == 3);

    plugin.uiAction("marker.move", "1,0.6");
    CHECK(plugin.engine().getManualMarker(1) == Catch::Approx(0.6f));

    plugin.uiAction("marker.remove", "0");
    CHECK(plugin.engine().getManualMarkerCount() == 2);
    CHECK(plugin.engine().getManualMarker(0) == Catch::Approx(0.6f));
    CHECK(plugin.engine().getSliceCount() == 3); // start + two markers

    plugin.engine().setSliceDelaySend(2, 0.55f);
    plugin.engine().setSliceReverbSend(2, 0.35f);

    // Save, load into a fresh instance, compare every console field.
    std::vector<std::byte> bytes(1 << 16);
    opk::StateWriter writer(bytes);
    plugin.saveState(writer);
    REQUIRE(writer.finalize());

    ChopStationPlugin restored;
    prepare(restored);
    opk::StateReader reader(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(restored.loadState(reader));

    CHECK(restored.engine().getManualMarkerCount() == 2);
    CHECK(restored.engine().getManualMarker(0) == Catch::Approx(0.6f).margin(1.0e-4f));
    CHECK(restored.engine().getManualMarker(1) == Catch::Approx(0.75f).margin(1.0e-4f));
    CHECK(restored.engine().isZoneLoaded(2));
    CHECK(restored.engine().getZoneKeyLo(2) == 48);
    CHECK(restored.engine().getZoneKeyHi(2) == 72);
    CHECK(restored.engine().getZoneVelLo(2) == 20);
    CHECK(restored.engine().getZoneVelHi(2) == 110);
    CHECK(restored.engine().getZoneRrGroup(2) == 2);
    CHECK(restored.engine().getZoneRootNote(2) == 60);
    CHECK(restored.engine().getZoneGain(2) == Catch::Approx(0.75f).margin(1.0e-4f));
    CHECK(restored.engine().getSliceDelaySend(2) == Catch::Approx(0.55f).margin(1.0e-4f));
    CHECK(restored.engine().getSliceReverbSend(2) == Catch::Approx(0.35f).margin(1.0e-4f));
}

// ---------------------------------------------------------------------------
// OPK additions: parameter surface, determinism, extremes, block sizes
// ---------------------------------------------------------------------------

TEST_CASE("parameter surface matches the generated schema", "[plugin][opk]") {
    ChopStationPlugin plugin;
    REQUIRE(plugin.params().size() == ChopStationPlugin::kNumParams);
    REQUIRE(opk::generated::kChopStationParams.size() ==
            static_cast<std::size_t>(ChopStationPlugin::kNumParams));

    std::vector<std::uint64_t> stableIds;
    for (int i = 0; i < plugin.params().size(); ++i) {
        const opk::ParamInfo& info = plugin.params().info(i);
        CHECK(info.id == opk::generated::kChopStationParams[static_cast<std::size_t>(i)].id);
        CHECK(info.defaultValue ==
              opk::generated::kChopStationParams[static_cast<std::size_t>(i)].defaultValue);
        CHECK_FALSE(info.id.empty());
        CHECK(std::string(info.id) == [&] {
            std::string lower(info.id);
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return lower;
        }());
        stableIds.push_back(plugin.params().stableId(i));
    }
    std::sort(stableIds.begin(), stableIds.end());
    CHECK(std::adjacent_find(stableIds.begin(), stableIds.end()) == stableIds.end());
}

TEST_CASE("paramChanged clamps, ignores NaN and paramValue reads back", "[plugin][opk]") {
    ChopStationPlugin plugin;

    plugin.paramChanged(ChopStationPlugin::kChoke, 99.0f);
    CHECK(plugin.paramValue(ChopStationPlugin::kChoke) == 4.0f);

    const float previous = plugin.paramValue(ChopStationPlugin::kCutoff);
    plugin.paramChanged(ChopStationPlugin::kCutoff, std::numeric_limits<float>::quiet_NaN());
    CHECK(plugin.paramValue(ChopStationPlugin::kCutoff) == previous);

    // A ParamValue event carries a normalised value and is denormalised.
    ChopStationPlugin automation;
    prepare(automation);
    opk::Event event;
    event.type = opk::EventType::ParamValue;
    event.param = ChopStationPlugin::kPitch;
    event.value = automation.params().normalise(ChopStationPlugin::kPitch, 12.0f);
    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    processBlock(automation, left, right, {event});
    CHECK(automation.paramValue(ChopStationPlugin::kPitch) == Catch::Approx(12.0f));
}

TEST_CASE("two instances render bit-identical output", "[plugin][opk][determinism]") {
    ChopStationPlugin a;
    ChopStationPlugin b;
    prepare(a);
    prepare(b);

    const auto wav = writeTestWav("opk_chop_station_determinism.wav");
    std::string error;
    REQUIRE(a.loadSample(wav.string(), error));
    REQUIRE(b.loadSample(wav.string(), error));

    const Render ra = render(a, 16, 36);
    const Render rb = render(b, 16, 36);
    CHECK(ra.finite);
    CHECK(ra.hash == rb.hash);
    CHECK(ra.peak == rb.peak);
}

TEST_CASE("extreme parameter values stay finite", "[plugin][opk][extremes]") {
    ChopStationPlugin plugin;
    prepare(plugin);
    loadTestSample(plugin);

    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < ChopStationPlugin::kNumParams; ++i) {
            const opk::ParamInfo& info = plugin.params().info(i);
            plugin.paramChanged(i, pass == 0 ? info.min : info.max);
        }
        const Render result = render(plugin, 8, 36);
        CHECK(result.finite);
    }
}

TEST_CASE("large and zero-size blocks are handled", "[plugin][opk]") {
    ChopStationPlugin plugin;
    prepare(plugin);
    loadTestSample(plugin);

    std::vector<float> left(4096, 0.0f);
    std::vector<float> right(4096, 0.0f);
    processBlock(plugin, left, right, {noteOn(36, 0.9f)}); // larger than the prepare hint
    bool finite = true;
    for (int i = 0; i < 4096; ++i) {
        finite = finite && std::isfinite(left[static_cast<std::size_t>(i)]);
    }
    CHECK(finite);

    std::vector<float> empty;
    float* channels[2] = {empty.data(), empty.data()};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    plugin.process(context, opk::AudioBlock{channels, 2, 0}, {});
    SUCCEED("zero-size block does not crash");
}

TEST_CASE("mono host output is rendered", "[plugin][opk]") {
    ChopStationPlugin plugin;
    prepare(plugin);
    loadTestSample(plugin);

    std::vector<float> mono(kBlockSize, 0.0f);
    float* channels[1] = {mono.data()};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    const opk::Event event = noteOn(36, 0.9f);
    plugin.process(context, opk::AudioBlock{channels, 1, kBlockSize},
                   std::span<const opk::Event>(&event, 1));

    float peak = 0.0f;
    for (const float value : mono) peak = std::max(peak, std::fabs(value));
    CHECK(peak > 0.0001f);
}

TEST_CASE("meters publish the output peak", "[plugin][opk]") {
    ChopStationPlugin plugin;
    prepare(plugin);
    loadTestSample(plugin);
    render(plugin, 4);

    bool any = false;
    for (int i = 0; i < plugin.meters().size(); ++i) {
        any = any || plugin.meters().value(i) > plugin.meters().info(i).min;
    }
    CHECK(any);
}

TEST_CASE("ui state reports the sampler contents", "[plugin][opk]") {
    ChopStationPlugin plugin;
    prepare(plugin);
    loadTestSample(plugin, "opk_chop_station_ui.wav");
    const std::string json = plugin.uiStateJson();
    CHECK(json.find("\"sample\":\"opk_chop_station_ui.wav\"") != std::string::npos);
    CHECK(json.find("\"slices\":[") != std::string::npos);
    CHECK(json.find("\"zones\":[") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Allocation probe (release only, like the original suite)
// ---------------------------------------------------------------------------

#if defined(NDEBUG)
namespace {
std::atomic<bool> gCountAllocs{false};
std::atomic<long long> gAllocCount{0};
} // namespace
void* operator new(std::size_t size) {
    if (gCountAllocs.load()) ++gAllocCount;
    void* pointer = std::malloc(size != 0 ? size : 1);
    if (pointer == nullptr) throw std::bad_alloc();
    return pointer;
}
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
void* operator new[](std::size_t size) { return operator new(size); }
void operator delete[](void* pointer) noexcept { operator delete(pointer); }

TEST_CASE("process does not allocate in steady state", "[plugin][opk][rt]") {
    ChopStationPlugin plugin;
    prepare(plugin);
    loadTestSample(plugin);

    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    for (int warmup = 0; warmup < 20; ++warmup) processBlock(plugin, left, right);

    gAllocCount.store(0);
    gCountAllocs.store(true);
    for (int block = 0; block < 400; ++block) processBlock(plugin, left, right);
    gCountAllocs.store(false);

    const long long allocations = gAllocCount.load();
    CHECK(allocations <= 5);
}
#endif
