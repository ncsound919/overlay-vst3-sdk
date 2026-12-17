// DrumCore OPK port tests.
//
//  * the original plugin checks from
//    `DrumCore/source/plugin/PluginTests.cpp` (parameter count, preset list,
//    every voice producing audio, pad trigger, preset switching, state
//    round-trip, audio after state restore) re-expressed in Catch2;
//  * the original JUCE-free core suite for the vendored modules
//    (`tests/test_core.cpp`, `tests/test_drum.cpp`, `tests/test_samples.cpp`):
//    dmath against libm, RNG streams, JSON, WAV, factory presets, voice
//    rendering and sanitising;
//  * OPK contract and robustness cases: registry, meters/scope, preset bank
//    switching, choke, polyphony, determinism, extremes, mono hosts,
//    oversized blocks, sample rates, state validation and zero-allocation
//    processing.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "DrumcorePlugin.h"
#include "drumcore/DrumKitEngine.h"

#include "drum/dmath.h"
#include "drum/dsp.h"
#include "drum/json.h"
#include "drum/presets.h"
#include "drum/rng.h"
#include "drum/samples.h"
#include "drum/spec.h"
#include "drum/voices.h"
#include "drum/wav.h"

namespace {

using Plugin = opk::plugins::DrumcorePlugin;
using drumcore::DrumKit;

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;

// ------------------------------------------------------------ allocation probe
std::atomic<bool> gCountAllocs{false};
std::atomic<long long> gAllocCount{0};

} // namespace

void* operator new(std::size_t n) {
    if (gCountAllocs.load(std::memory_order_relaxed)) gAllocCount.fetch_add(1);
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {

// ------------------------------------------------------------------ events --

struct TimedEvent {
    int frame = 0;
    opk::Event event;
};

opk::Event noteOn(int offset, int note, float velocity = 0.8f) {
    opk::Event e;
    e.type = opk::EventType::NoteOn;
    e.sampleOffset = offset;
    e.note = static_cast<std::int16_t>(note);
    e.value = velocity;
    return e;
}

opk::Event noteOff(int offset, int note) {
    opk::Event e;
    e.type = opk::EventType::NoteOff;
    e.sampleOffset = offset;
    e.note = static_cast<std::int16_t>(note);
    return e;
}

opk::Event midiEvent(int offset, std::uint8_t a, std::uint8_t b, std::uint8_t c) {
    opk::Event e;
    e.type = opk::EventType::Midi;
    e.sampleOffset = offset;
    e.midi = {a, b, c};
    return e;
}

opk::Event paramEvent(int offset, int param, float normalised) {
    opk::Event e;
    e.type = opk::EventType::ParamValue;
    e.sampleOffset = offset;
    e.param = param;
    e.value = normalised;
    return e;
}

// ------------------------------------------------------------------ render --

struct Render {
    std::vector<float> l;
    std::vector<float> r;
};

void prepare(Plugin& plugin, double sampleRate = kSampleRate, int blockSize = kBlockSize) {
    plugin.prepare(opk::PrepareContext{sampleRate, blockSize});
}

Render render(Plugin& plugin, int frames, std::vector<TimedEvent> events = {},
              int channels = 2, int blockSize = kBlockSize) {
    Render out;
    out.l.assign(static_cast<std::size_t>(frames), 0.0f);
    out.r.assign(static_cast<std::size_t>(frames), 0.0f);

    std::stable_sort(events.begin(), events.end(),
                     [](const TimedEvent& a, const TimedEvent& b) { return a.frame < b.frame; });

    std::size_t next = 0;
    int done = 0;
    while (done < frames) {
        const int n = std::min(blockSize, frames - done);

        opk::EventList list;
        while (next < events.size() && events[next].frame < done + n) {
            opk::Event event = events[next].event;
            event.sampleOffset = events[next].frame - done;
            list.add(event);
            ++next;
        }
        list.sortBySampleOffset();

        float* channelData[2] = {out.l.data() + done, out.r.data() + done};

        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = blockSize;
        context.samplePosition = done;

        plugin.process(context, opk::AudioBlock{channelData, channels, n}, list.view());
        done += n;
    }
    return out;
}

// ------------------------------------------------------------------ probes --

float peakOf(const std::vector<float>& v) {
    float peak = 0.0f;
    for (float x : v) peak = std::max(peak, std::fabs(x));
    return peak;
}

float peakOf(const Render& r) { return std::max(peakOf(r.l), peakOf(r.r)); }

bool allFinite(const std::vector<float>& v) {
    for (float x : v)
        if (!std::isfinite(x)) return false;
    return true;
}

bool allFinite(const Render& r) { return allFinite(r.l) && allFinite(r.r); }

bool anyAudible(const Render& r, float threshold = 1.0e-4f) { return peakOf(r) > threshold; }

std::uint64_t hashRender(const Render& r) {
    std::uint64_t h = 1469598103934665603ull;
    auto mix = [&h](float value) {
        std::uint32_t bits = 0;
        static_assert(sizeof(bits) == sizeof(value));
        std::memcpy(&bits, &value, sizeof(bits));
        for (int byte = 0; byte < 4; ++byte) {
            h ^= static_cast<std::uint64_t>((bits >> (8 * byte)) & 0xFFu);
            h *= 1099511628211ull;
        }
    };
    for (float x : r.l) mix(x);
    for (float x : r.r) mix(x);
    return h;
}

std::uint64_t hashSamples(const std::vector<double>& samples) {
    std::uint64_t h = 1469598103934665603ull;
    for (double value : samples) {
        const float x = static_cast<float>(value);
        std::uint32_t bits = 0;
        std::memcpy(&bits, &x, sizeof(bits));
        for (int byte = 0; byte < 4; ++byte) {
            h ^= static_cast<std::uint64_t>((bits >> (8 * byte)) & 0xFFu);
            h *= 1099511628211ull;
        }
    }
    return h;
}

// ------------------------------------------------------------------- state --

std::vector<std::byte> saveState(Plugin& plugin) {
    std::array<std::byte, 16384> buffer{};
    opk::StateWriter writer(buffer);
    plugin.saveState(writer);
    REQUIRE(writer.finalize());
    return std::vector<std::byte>(buffer.begin(), buffer.begin() + writer.bytesWritten());
}

bool loadState(Plugin& plugin, const std::vector<std::byte>& bytes) {
    opk::StateReader reader{std::span<const std::byte>(bytes)};
    REQUIRE(reader.ok());
    return plugin.loadState(reader);
}

int presetIndex(const char* name) {
    const auto& presets = drum::factoryPresets();
    for (int i = 0; i < static_cast<int>(presets.size()); ++i) {
        if (presets[static_cast<std::size_t>(i)].name == name) return i;
    }
    return -1;
}

int voicePreset(const char* name) { return presetIndex(name); }

const char* kVoicePresets[DrumKit::kNumVoices] = {"edm_kick", "edm_snare", "edm_clap",
                                                 "hat_closed", "hat_open", "tom_floor"};

// Selects a preset through the host parameter path and runs one block so the
// audio thread swaps the bank.
void selectPreset(Plugin& plugin, int index) {
    plugin.paramChanged(Plugin::kPreset, static_cast<float>(index));
    render(plugin, 64);
}

} // namespace

// ------------------------------------------------------------- the contract --

TEST_CASE("parameter registry", "[contract]") {
    Plugin plugin;
    REQUIRE(plugin.params().size() == Plugin::kNumParams);

    static constexpr const char* kExpected[] = {"preset",  "master",        "level_kick",
                                               "level_snare", "level_clap", "level_hat",
                                               "level_hat_open", "level_tom"};
    REQUIRE(Plugin::kNumParams == static_cast<int>(std::size(kExpected)));
    for (int i = 0; i < Plugin::kNumParams; ++i) {
        INFO("param " << i);
        CHECK(plugin.params().info(i).id == kExpected[i]);
        CHECK(plugin.params().find(kExpected[i]) == i);
        CHECK(plugin.params().stableId(i) == opk::stableParamId(kExpected[i]));
        CHECK(plugin.paramValue(i) == Catch::Approx(plugin.params().info(i).defaultValue));
    }

    for (int i = 0; i < Plugin::kNumParams; ++i)
        for (int j = i + 1; j < Plugin::kNumParams; ++j)
            CHECK(plugin.params().stableId(i) != plugin.params().stableId(j));

    // Original APVTS ranges and defaults.
    CHECK(plugin.params().info(Plugin::kPreset).min == 0.0f);
    CHECK(plugin.params().info(Plugin::kPreset).max == 18.0f);
    CHECK(plugin.params().info(Plugin::kPreset).defaultValue == 16.0f);
    CHECK(plugin.params().info(Plugin::kMaster).min == -24.0f);
    CHECK(plugin.params().info(Plugin::kMaster).max == 12.0f);
    CHECK(plugin.params().info(Plugin::kMaster).defaultValue == 0.0f);
    for (int voice = 0; voice < Plugin::kNumVoices; ++voice) {
        const opk::ParamInfo& info = plugin.params().info(Plugin::kLevelKick + voice);
        CHECK(info.min == -24.0f);
        CHECK(info.max == 12.0f);
        CHECK(info.defaultValue == 0.0f);
        CHECK(info.unit == "dB");
    }

    // 3 meters: output pair and the active voice count.
    REQUIRE(plugin.meters().size() == 3);
    CHECK(plugin.meters().find("out.l") >= 0);
    CHECK(plugin.meters().find("out.r") >= 0);
    CHECK(plugin.meters().find("voices") >= 0);
}

TEST_CASE("preset list matches the factory presets", "[contract]") {
    Plugin plugin;
    REQUIRE(DrumKit::numPresets() == static_cast<int>(drum::factoryPresets().size()));
    CHECK(DrumKit::numPresets() == 19);
    CHECK(plugin.params().info(Plugin::kPreset).max ==
          static_cast<float>(DrumKit::numPresets() - 1));
    CHECK(presetIndex("edm_kit") ==
          static_cast<int>(plugin.params().info(Plugin::kPreset).defaultValue));
    CHECK(presetIndex("edm_kick") == 0);
    CHECK(presetIndex("trap_kit") == 18);

    // The original note map, exposed for the editor and tests.
    static constexpr int kNotes[] = {36, 38, 39, 42, 46, 45};
    for (int voice = 0; voice < Plugin::kNumVoices; ++voice) {
        CHECK(DrumKit::noteForVoice(voice) == kNotes[voice]);
        CHECK(DrumKit::voiceForNote(kNotes[voice]) == voice);
    }
    CHECK(DrumKit::voiceForNote(37) == -1);
}

// ------------------------------------------------------------------ engine --

TEST_CASE("every voice renders audible audio", "[engine]") {
    for (int voice = 0; voice < Plugin::kNumVoices; ++voice) {
        INFO("voice " << voice << " from " << kVoicePresets[voice]);
        Plugin plugin;
        prepare(plugin);
        selectPreset(plugin, voicePreset(kVoicePresets[voice]));

        const Render out = render(plugin, 4 * kBlockSize,
                                  {{0, noteOn(0, DrumKit::noteForVoice(voice), 0.9f)}});
        CHECK(allFinite(out));
        CHECK(anyAudible(out, 0.001f));
    }
}

TEST_CASE("pad triggers from the surface", "[engine]") {
    Plugin plugin;
    prepare(plugin);

    REQUIRE(plugin.uiAction("pad.01", "").empty());
    const Render out = render(plugin, kBlockSize);
    CHECK(allFinite(out));
    CHECK(anyAudible(out, 0.001f));

    // Malformed actions are ignored.
    CHECK(plugin.uiAction("pad.xx", "").empty());
    CHECK(plugin.uiAction("nope", "").empty());
    CHECK(plugin.uiAction("pad.99", "").empty());
}

TEST_CASE("preset switching swaps the bank", "[engine]") {
    Plugin plugin;
    prepare(plugin);

    const int trapKit = presetIndex("trap_kit");
    REQUIRE(trapKit >= 0);
    selectPreset(plugin, trapKit);
    CHECK(plugin.engine().playingPreset() == trapKit);
    CHECK(plugin.paramValue(Plugin::kPreset) == Catch::Approx(static_cast<float>(trapKit)));

    const Render out = render(plugin, 2 * kBlockSize,
                              {{0, noteOn(0, DrumKit::noteForVoice(0), 0.9f)}});
    CHECK(allFinite(out));
    CHECK(anyAudible(out, 0.001f));

    // A preset event from the host automation path is honoured too.
    const int edmKit = presetIndex("edm_kit");
    const float normalised = plugin.params().normalise(Plugin::kPreset,
                                                      static_cast<float>(edmKit));
    render(plugin, 64, {{0, paramEvent(0, Plugin::kPreset, normalised)}});
    render(plugin, 64); // the audio thread swaps the bank at the next block
    CHECK(plugin.engine().playingPreset() == edmKit);
}

TEST_CASE("velocity selects a layer and scales the level", "[engine]") {
    Plugin soft;
    prepare(soft);
    const Render low = render(soft, 2 * kBlockSize, {{0, noteOn(0, 36, 0.2f)}});

    Plugin loud;
    prepare(loud);
    const Render high = render(loud, 2 * kBlockSize, {{0, noteOn(0, 36, 1.0f)}});

    CHECK(allFinite(low));
    CHECK(allFinite(high));
    CHECK(anyAudible(low));
    CHECK(anyAudible(high));
    CHECK(peakOf(high) > peakOf(low));
    CHECK(low.l != high.l);

    // Velocity 0 is not a hit.
    Plugin zero;
    prepare(zero);
    render(zero, 64, {{0, noteOn(0, 36, 0.0f)}});
    CHECK(zero.engine().activeSlotCount() == 0);
}

TEST_CASE("hat choke cuts the open hat", "[engine]") {
    Plugin plugin;
    prepare(plugin);
    selectPreset(plugin, presetIndex("trap_kit"));

    render(plugin, 256, {{0, noteOn(0, DrumKit::noteForVoice(4), 0.9f)}}); // open hat
    CHECK(plugin.engine().activeSlotsForVoice(4) > 0);

    render(plugin, kBlockSize, {{0, noteOn(0, DrumKit::noteForVoice(3), 0.9f)}}); // closed hat
    render(plugin, kBlockSize);
    CHECK(plugin.engine().activeSlotsForVoice(4) == 0);
    CHECK(plugin.engine().activeSlotsForVoice(3) > 0);
}

TEST_CASE("all notes off clears the slots", "[engine]") {
    Plugin plugin;
    prepare(plugin);
    render(plugin, kBlockSize, {{0, noteOn(0, 36, 0.9f)}});
    CHECK(plugin.engine().activeSlotCount() > 0);

    render(plugin, 64, {{0, midiEvent(0, 0xB0, 123, 0)}});
    CHECK(plugin.engine().activeSlotCount() == 0);
}

TEST_CASE("note off leaves one-shots running", "[engine]") {
    Plugin plugin;
    prepare(plugin);
    render(plugin, 128, {{0, noteOn(0, 36, 0.9f)}});
    CHECK(plugin.engine().activeSlotsForVoice(0) > 0);
    render(plugin, 128, {{0, noteOff(0, 36)}});
    CHECK(plugin.engine().activeSlotsForVoice(0) > 0);
}

TEST_CASE("polyphony is bounded by the slot pool", "[engine]") {
    Plugin plugin;
    prepare(plugin);
    selectPreset(plugin, presetIndex("trap_kit"));

    for (int block = 0; block < 12; ++block) {
        std::vector<TimedEvent> events;
        for (int hit = 0; hit < 10; ++hit) {
            events.push_back({hit * 40, noteOn(0, DrumKit::noteForVoice(block % 5), 0.9f)});
        }
        render(plugin, kBlockSize, std::move(events));
    }
    CHECK(plugin.engine().activeSlotCount() > 0);
    CHECK(plugin.engine().activeSlotCount() <= DrumKit::kNumSlots);
}

TEST_CASE("master and voice levels change the output", "[engine]") {
    auto kickPeak = [](float masterDb, float levelDb) {
        Plugin plugin;
        prepare(plugin);
        plugin.paramChanged(Plugin::kMaster, masterDb);
        plugin.paramChanged(Plugin::kLevelKick, levelDb);
        return peakOf(render(plugin, 2 * kBlockSize, {{0, noteOn(0, 36, 0.6f)}}));
    };

    const float quietMaster = kickPeak(-24.0f, 0.0f);
    const float loudMaster = kickPeak(12.0f, 0.0f);
    CHECK(loudMaster > quietMaster);

    const float quietVoice = kickPeak(0.0f, -24.0f);
    const float loudVoice = kickPeak(0.0f, 12.0f);
    CHECK(loudVoice > quietVoice);
}

// -------------------------------------------------------------- robustness --

TEST_CASE("determinism", "[robustness]") {
    auto run = [] {
        Plugin plugin;
        prepare(plugin);
        selectPreset(plugin, presetIndex("boombap_kit"));
        Render out;
        for (int block = 0; block < 24; ++block) {
            std::vector<TimedEvent> events;
            if (block == 0) events.push_back({0, noteOn(0, 36, 0.9f)});
            if (block == 1) events.push_back({0, noteOn(0, 38, 0.7f)});
            if (block == 5) events.push_back({0, noteOn(0, 39, 0.5f)});
            if (block == 9) events.push_back({0, noteOn(0, 42, 0.8f)});
            if (block == 20) events.push_back({0, noteOff(0, 36)});
            const Render part = render(plugin, kBlockSize, std::move(events));
            out.l.insert(out.l.end(), part.l.begin(), part.l.end());
            out.r.insert(out.r.end(), part.r.begin(), part.r.end());
        }
        return out;
    };

    const Render a = run();
    const Render b = run();
    CHECK(a.l == b.l);
    CHECK(a.r == b.r);
    CHECK(hashRender(a) == hashRender(b));
}

TEST_CASE("extreme parameter values stay finite", "[robustness]") {
    Plugin plugin;
    prepare(plugin);

    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < Plugin::kNumParams; ++i) {
            const opk::ParamInfo& info = plugin.params().info(i);
            plugin.paramChanged(i, pass == 0 ? info.min : info.max);
        }
        std::vector<TimedEvent> events;
        for (int voice = 0; voice < Plugin::kNumVoices; ++voice) {
            events.push_back({0, noteOn(0, DrumKit::noteForVoice(voice), 1.0f)});
        }
        const Render out = render(plugin, 4 * kBlockSize, std::move(events));
        CHECK(allFinite(out));
        CHECK(peakOf(out) < 2.0f);
    }
}

TEST_CASE("mono host", "[robustness]") {
    Plugin plugin;
    prepare(plugin);
    const Render out = render(plugin, 4 * kBlockSize, {{0, noteOn(0, 36, 0.9f)}}, 1);
    CHECK(allFinite(out));
    CHECK(anyAudible(out));
}

TEST_CASE("oversized block is safe", "[robustness]") {
    Plugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, 64});
    const Render out = render(plugin, 512, {{0, noteOn(0, 36, 0.9f)}}, 2, 512);
    CHECK(allFinite(out));
    CHECK(anyAudible(out));
}

TEST_CASE("sample rates", "[robustness]") {
    for (double sampleRate : {44100.0, 96000.0}) {
        INFO("sample rate " << sampleRate);
        Plugin plugin;
        prepare(plugin, sampleRate);
        Render out;
        out.l.assign(kBlockSize, 0.0f);
        out.r.assign(kBlockSize, 0.0f);
        opk::EventList list;
        list.add(noteOn(0, 36, 0.9f));
        float* channelData[2] = {out.l.data(), out.r.data()};
        opk::ProcessContext context;
        context.sampleRate = sampleRate;
        context.maxBlockSize = kBlockSize;
        plugin.process(context, opk::AudioBlock{channelData, 2, kBlockSize}, list.view());
        CHECK(allFinite(out));
        CHECK(anyAudible(out));
    }
}

TEST_CASE("meters and scope", "[contract]") {
    Plugin plugin;
    prepare(plugin);
    render(plugin, 4 * kBlockSize, {{0, noteOn(0, 36, 0.9f)}});

    const opk::MeterIndex outL = plugin.meters().find("out.l");
    const opk::MeterIndex voices = plugin.meters().find("voices");
    CHECK(plugin.meters().value(outL) > -60.0f);
    CHECK(plugin.meters().value(voices) > 0.0f);

    std::array<float, 2048> interleaved{};
    const int frames = plugin.scope()->read(interleaved.data(), 1024);
    CHECK(frames > 0);
    bool nonzero = false;
    for (int i = 0; i < frames * 2; ++i) {
        nonzero = nonzero || interleaved[static_cast<std::size_t>(i)] != 0.0f;
    }
    CHECK(nonzero);
}

TEST_CASE("process performs no heap allocation", "[rt]") {
    Plugin plugin;
    prepare(plugin);
    for (int b = 0; b < 20; ++b) render(plugin, kBlockSize, {{0, noteOn(0, 36, 0.9f)}});

    std::vector<float> l(static_cast<std::size_t>(kBlockSize), 0.0f);
    std::vector<float> r(static_cast<std::size_t>(kBlockSize), 0.0f);
    float* channels[2] = {l.data(), r.data()};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlockSize;
    opk::EventList list;
    list.add(noteOn(0, 36, 0.9f));

    gAllocCount.store(0);
    gCountAllocs.store(true);
    for (int b = 0; b < 400; ++b) {
        plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, list.view());
    }
    gCountAllocs.store(false);
    const long long allocations = gAllocCount.load();
    INFO("allocations during 400 process calls: " << allocations);
    CHECK(allocations == 0);
}

// ------------------------------------------------------------------- state --

TEST_CASE("state round-trip", "[state]") {
    Plugin plugin;
    prepare(plugin);
    plugin.paramChanged(Plugin::kPreset, static_cast<float>(presetIndex("trap_kit")));
    plugin.paramChanged(Plugin::kMaster, -6.0f);
    plugin.paramChanged(Plugin::kLevelKick, 3.5f);
    plugin.paramChanged(Plugin::kLevelHatOpen, -12.0f);

    const std::vector<std::byte> state = saveState(plugin);
    CHECK(state.size() > opk::kStateHeaderSize);

    Plugin restored;
    prepare(restored);
    REQUIRE(loadState(restored, state));

    CHECK(restored.paramValue(Plugin::kPreset) == Catch::Approx(static_cast<float>(presetIndex("trap_kit"))));
    CHECK(restored.paramValue(Plugin::kMaster) == Catch::Approx(-6.0f));
    CHECK(restored.paramValue(Plugin::kLevelKick) == Catch::Approx(3.5f));
    CHECK(restored.paramValue(Plugin::kLevelHatOpen) == Catch::Approx(-12.0f));

    render(restored, 64);
    CHECK(restored.engine().playingPreset() == presetIndex("trap_kit"));

    // Saving the restored instance reproduces the same payload bytes.
    CHECK(saveState(restored) == state);
}

TEST_CASE("state validation", "[state]") {
    Plugin plugin;
    prepare(plugin);

    auto writePayload = [](auto&& fill) {
        std::array<std::byte, 512> buffer{};
        opk::StateWriter writer(buffer);
        fill(writer);
        REQUIRE(writer.finalize());
        return std::vector<std::byte>(buffer.begin(), buffer.begin() + writer.bytesWritten());
    };

    // Foreign magic.
    {
        const auto bytes = writePayload([](opk::StateWriter& w) {
            w.writeU32(0xDEADBEEFu);
            w.writeU32(1);
            w.writeU32(0);
        });
        CHECK_FALSE(loadState(plugin, bytes));
    }
    // Future version.
    {
        const auto bytes = writePayload([](opk::StateWriter& w) {
            w.writeU32(0x434D5244u);
            w.writeU32(2);
            w.writeU32(0);
        });
        CHECK_FALSE(loadState(plugin, bytes));
    }
    // Impossible parameter count.
    {
        const auto bytes = writePayload([](opk::StateWriter& w) {
            w.writeU32(0x434D5244u);
            w.writeU32(1);
            w.writeU32(1000);
        });
        CHECK_FALSE(loadState(plugin, bytes));
    }
    // Truncated entry list.
    {
        const auto bytes = writePayload([](opk::StateWriter& w) {
            w.writeU32(0x434D5244u);
            w.writeU32(1);
            w.writeU32(2);
            w.writeU64(1234);
            w.writeF32(0.5f);
        });
        CHECK_FALSE(loadState(plugin, bytes));
    }
    // Unknown parameter IDs are ignored; missing ones keep their value.
    {
        Plugin fresh;
        prepare(fresh);
        fresh.paramChanged(Plugin::kMaster, -3.0f);
        const auto bytes = writePayload([](opk::StateWriter& w) {
            w.writeU32(0x434D5244u);
            w.writeU32(1);
            w.writeU32(1);
            w.writeU64(opk::stableParamId("not.a.param"));
            w.writeF32(0.9f);
        });
        REQUIRE(loadState(fresh, bytes));
        CHECK(fresh.paramValue(Plugin::kMaster) == Catch::Approx(-3.0f));
    }
}

// ------------------------------------------------- the original core suite --

TEST_CASE("dmath matches libm", "[core]") {
    double expError = 0.0;
    for (int i = -100; i <= 100; ++i) {
        const double x = static_cast<double>(i) * 0.07;
        const double ref = std::exp(x);
        expError = std::max(expError,
                            std::fabs(drum::dmath::exp(x) - ref) / (std::fabs(ref) + 1e-300));
    }
    CHECK(expError < 5e-15);
    CHECK(drum::dmath::exp(0.0) == 1.0);
    CHECK(drum::dmath::exp(-800.0) == 0.0);

    double logError = 0.0;
    for (int i = -60; i <= 60; ++i) {
        const double x = std::exp(static_cast<double>(i) * 0.23);
        logError = std::max(logError, std::fabs(drum::dmath::log(x) - std::log(x)));
    }
    CHECK(logError < 1e-14);

    double sinError = 0.0;
    double cosError = 0.0;
    for (int i = -400; i <= 400; ++i) {
        const double x = static_cast<double>(i) * 0.013;
        sinError = std::max(sinError, std::fabs(drum::dmath::sin(x) - std::sin(x)));
        cosError = std::max(cosError, std::fabs(drum::dmath::cos(x) - std::cos(x)));
    }
    CHECK(sinError < 2e-15);
    CHECK(cosError < 2e-15);

    double tanhError = 0.0;
    for (int i = -50; i <= 50; ++i) {
        const double x = static_cast<double>(i) * 0.31;
        tanhError = std::max(tanhError, std::fabs(drum::dmath::tanh(x) - std::tanh(x)));
    }
    CHECK(tanhError < 2e-15);

    CHECK(drum::dmath::sin_turn(0.0) == Catch::Approx(0.0).margin(1e-17));
    CHECK(drum::dmath::cos_turn(0.0) == Catch::Approx(1.0).margin(1e-17));
    CHECK(drum::dmath::sin_turn(0.25) == Catch::Approx(1.0).margin(1e-16));
    CHECK(drum::dmath::cos_turn(0.5) == Catch::Approx(-1.0).margin(1e-16));
    CHECK(drum::dmath::sin_turn(1.125) == Catch::Approx(drum::dmath::sin_turn(0.125)).margin(1e-16));

    CHECK(drum::dmath::pow(2.5, 0.37) == Catch::Approx(std::pow(2.5, 0.37)).margin(1e-14));
    CHECK(drum::dmath::pow(0.1, -2.0) == Catch::Approx(100.0).margin(1e-9));
}

TEST_CASE("rng streams are reproducible", "[core]") {
    drum::Rng a(12345, 7);
    drum::Rng b(12345, 7);
    for (int i = 0; i < 100; ++i) CHECK(a.u32() == b.u32());

    drum::Rng c(12345, 8);
    int differences = 0;
    drum::Rng d(12345, 7);
    for (int i = 0; i < 32; ++i) {
        if (c.u32() != d.u32()) ++differences;
    }
    CHECK(differences > 25);

    drum::Rng derived(42, 3);
    drum::Rng s1 = derived.derive(11);
    drum::Rng s2 = derived.derive(11);
    drum::Rng s3 = derived.derive(12);
    bool differs = false;
    for (int i = 0; i < 16; ++i) {
        const std::uint32_t v1 = s1.u32();
        CHECK(v1 == s2.u32());
        if (v1 != s3.u32()) differs = true;
    }
    CHECK(differs);

    drum::Rng uniform(999);
    bool inRange = true;
    for (int i = 0; i < 1000; ++i) {
        const double v = uniform.u01();
        inRange = inRange && v >= 0.0 && v < 1.0;
    }
    CHECK(inRange);
}

TEST_CASE("json round-trip", "[core]") {
    const std::string text = R"({
      "name": "kick",
      "tune": 50.5,
      "on": true,
      "off": false,
      "list": [1, 2, 3],
      "nested": {"a": null, "b": "x\ny"}
    })";
    const drum::Json parsed = drum::Json::parse(text);
    CHECK(parsed.isObject());
    CHECK(parsed.find("name") != nullptr);
    CHECK(parsed.at("name").asStr() == "kick");
    CHECK(parsed.at("tune").asNum() == 50.5);
    CHECK(parsed.at("on").asBool());
    CHECK(!parsed.at("off").asBool());
    CHECK(parsed.at("list").size() == 3);
    CHECK(parsed.at("nested").at("b").asStr() == "x\ny");
    CHECK(parsed.find("missing") == nullptr);

    const drum::Json again = drum::Json::parse(parsed.dump(2));
    CHECK(again.dump(0) == parsed.dump(0));

    drum::Json built;
    built["a"] = 1.0;
    built["b"] = "two";
    built["c"].push(3);
    CHECK(drum::Json::parse(built.dump(2)).dump(0) == built.dump(0));

    bool threw = false;
    try {
        drum::Json::parse("{\"a\": 1,}");
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw);

    drum::Json nonfinite;
    nonfinite["nan"] = std::numeric_limits<double>::quiet_NaN();
    nonfinite["inf"] = std::numeric_limits<double>::infinity();
    nonfinite["number"] = 1.0;
    const std::string dumped = nonfinite.dump(0);
    CHECK(dumped.find("\"nan\":null") != std::string::npos);
    CHECK(dumped.find("\"inf\":null") != std::string::npos);
    CHECK(dumped.find("\"number\":1") != std::string::npos);
}

TEST_CASE("wav round-trip", "[core]") {
    const auto path = std::filesystem::temp_directory_path() / "drumcore_opk_wav_test.wav";
    std::string error;

    // 24-bit mono.
    {
        const std::size_t frames = 1000;
        std::vector<float> samples(frames);
        for (std::size_t i = 0; i < frames; ++i) {
            samples[i] = static_cast<float>(
                0.8 * std::sin(drum::dmath::kTwoPi * 220.0 * static_cast<double>(i) / kSampleRate));
        }
        REQUIRE(drum::write_wav(path.string(), samples.data(), frames, 1, kSampleRate, 24,
                                &error));
        std::vector<double> mono;
        drum::WavInfo info;
        REQUIRE(drum::read_wav_mono(path.string(), mono, &info, &error));
        CHECK(info.channels == 1);
        CHECK(info.bits == 24);
        CHECK(info.frames == frames);
        CHECK(info.sample_rate == kSampleRate);
        REQUIRE(mono.size() == frames);
        double maxDiff = 0.0;
        for (std::size_t i = 0; i < frames; ++i) {
            maxDiff = std::max(maxDiff, std::fabs(mono[i] - static_cast<double>(samples[i])));
        }
        CHECK(maxDiff < 2e-7);
    }

    // 16-bit stereo is averaged to mono on read.
    {
        const std::size_t frames = 64;
        std::vector<float> interleaved(frames * 2);
        for (std::size_t i = 0; i < frames; ++i) {
            interleaved[i * 2] = 0.5f;
            interleaved[i * 2 + 1] = -0.25f;
        }
        REQUIRE(drum::write_wav(path.string(), interleaved.data(), frames, 2, 44100.0, 16,
                                &error));
        std::vector<double> mono;
        drum::WavInfo info;
        REQUIRE(drum::read_wav_mono(path.string(), mono, &info, &error));
        CHECK(info.channels == 2);
        CHECK(info.frames == frames);
        bool mixed = true;
        for (const double v : mono) mixed = mixed && std::fabs(v - 0.125) < 2e-4;
        CHECK(mixed);
    }

    std::filesystem::remove(path);

    std::vector<double> mono;
    CHECK_FALSE(drum::read_wav_mono("does-not-exist.wav", mono, nullptr, &error));
    CHECK_FALSE(error.empty());

    // Non-finite samples are rejected before the output file is opened.
    const auto badPath = std::filesystem::temp_directory_path() / "drumcore_opk_bad_wav.wav";
    std::filesystem::remove(badPath);
    std::vector<float> samples(32, 0.0f);
    samples[16] = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(drum::write_wav(badPath.string(), samples.data(), samples.size(), 1, 48000.0,
                               24, &error));
    CHECK_FALSE(error.empty());
    CHECK_FALSE(std::filesystem::exists(badPath));
}

TEST_CASE("factory presets are well formed", "[core]") {
    const auto& presets = drum::factoryPresets();
    CHECK(presets.size() >= 15);
    CHECK(drum::findPreset("edm_kick") != nullptr);
    CHECK(drum::findPreset("trap_sub") != nullptr);
    for (const drum::Patch& p : presets) {
        CHECK(!p.name.empty());
        CHECK(!p.label.empty());
        CHECK((p.genre == "edm" || p.genre == "trap" || p.genre == "boombap"));
        CHECK((p.role == "oneshot" || p.role == "kit"));
        CHECK(p.anyEnabled());
        CHECK(p.bpm >= 40.0);
        CHECK(p.bpm <= 260.0);
        CHECK(drum::findPreset(p.name) == &p);
    }
}

TEST_CASE("presets json round-trip", "[core]") {
    for (const drum::Patch& p : drum::factoryPresets()) {
        const drum::Json json = p.to_json();
        const drum::Patch reloaded = drum::Patch::from_json(drum::Json::parse(json.dump(2)));
        CHECK(reloaded.to_json().dump(0) == json.dump(0));
    }
}

TEST_CASE("voices render clean", "[core]") {
    for (const drum::Patch& p : drum::factoryPresets()) {
        INFO("preset " << p.name);
        for (int i = 0; i < drum::kNumVoices; ++i) {
            const auto voice = static_cast<drum::VoiceId>(i);
            if (!p.has_voice(voice)) continue;
            const std::vector<double> mono = drum::renderVoice(voice, p, kSampleRate, 1.0, 0);
            CHECK(!mono.empty());
            double peak = 0.0;
            bool finite = true;
            for (const double x : mono) {
                finite = finite && std::isfinite(x);
                peak = std::max(peak, std::fabs(x));
            }
            CHECK(finite);
            CHECK(peak > 0.01);
            CHECK(peak <= 1.001);
        }
    }
}

TEST_CASE("voice render is deterministic and seeded", "[core]") {
    const drum::Patch* kick = drum::findPreset("edm_kick");
    REQUIRE(kick != nullptr);
    const std::vector<double> a = drum::renderVoice(drum::VoiceId::Kick, *kick, kSampleRate, 0.9, 0);
    const std::vector<double> b = drum::renderVoice(drum::VoiceId::Kick, *kick, kSampleRate, 0.9, 0);
    CHECK(a == b);

    drum::Patch reseeded = *kick;
    reseeded.seed += 1;
    const std::vector<double> c =
        drum::renderVoice(drum::VoiceId::Kick, reseeded, kSampleRate, 0.9, 0);
    CHECK(c != a);

    const std::vector<double> hit0 =
        drum::renderVoice(drum::VoiceId::Kick, *kick, kSampleRate, 1.0, 0);
    const std::vector<double> hit1 =
        drum::renderVoice(drum::VoiceId::Kick, *kick, kSampleRate, 1.0, 1);
    CHECK(hit0 != hit1);

    // Regression pin for the ported renderer (FNV-1a over the float samples).
    CHECK(hashSamples(a) == 0x991b92d94609c419ULL);
}

TEST_CASE("patch sanitising rejects nan and unsafe integers", "[core]") {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK(drum::clampd(nan, 0.25, 1.0) == 0.25);
    CHECK(drum::clampd(std::numeric_limits<double>::infinity(), 0.25, 1.0) == 1.0);
    CHECK(drum::clampd(-std::numeric_limits<double>::infinity(), 0.25, 1.0) == 0.25);

    drum::Patch patch = *drum::findPreset("edm_kick");
    patch.bpm = nan;
    patch.kick.tune = nan;
    patch.kick.pitch_time = nan;
    patch.pattern.swing = nan;
    patch.pattern.humanize = nan;
    patch.sanitize();
    CHECK(std::isfinite(patch.bpm));
    CHECK(std::isfinite(patch.kick.tune));
    CHECK(std::isfinite(patch.kick.pitch_time));
    CHECK(std::isfinite(patch.pattern.swing));
    CHECK(std::isfinite(patch.pattern.humanize));

    drum::Json root = drum::Patch{}.to_json();
    root["seed"] = -1.0;
    root["clap"]["bursts"] = 1.0e300;
    root["pattern"]["bars"] = -1.0e300;
    root["kick"]["tune"] = nan;
    const drum::Patch parsed = drum::Patch::from_json(root);
    CHECK(parsed.clap.bursts >= 1);
    CHECK(parsed.clap.bursts <= 6);
    CHECK(parsed.pattern.bars >= 1);
    CHECK(parsed.pattern.bars <= 8);
    CHECK(std::isfinite(parsed.kick.tune));
    CHECK(parsed.seed <= 0x7fffffffULL);

    drum::Json hugeSeed = drum::Patch{}.to_json();
    hugeSeed["seed"] = 1.0e300;
    CHECK(drum::Patch::from_json(hugeSeed).seed == 0);
}

TEST_CASE("renderVoice rejects bad input and sanitises non-finite parameters", "[core]") {
    const drum::Patch* preset = drum::findPreset("edm_kick");
    REQUIRE(preset != nullptr);

    bool threw = false;
    try {
        (void)drum::renderVoice(static_cast<drum::VoiceId>(-1), *preset, kSampleRate);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        (void)drum::renderVoice(drum::VoiceId::Kick, *preset, 0.0);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    const double nan = std::numeric_limits<double>::quiet_NaN();
    drum::Patch patch = *preset;
    patch.kick.tune = nan;
    patch.kick.pitch_amount = nan;
    patch.kick.pitch_time = nan;
    patch.kick.decay = nan;
    patch.kick.knock = nan;
    patch.kick.click = nan;
    patch.kick.click_tone = nan;
    patch.kick.sub = nan;
    patch.kick.drive = nan;
    patch.kick.punch = nan;
    patch.bus.drive = nan;

    const std::vector<double> mono =
        drum::renderVoice(drum::VoiceId::Kick, patch, kSampleRate, nan, 0, nullptr);
    CHECK(!mono.empty());
    bool finite = true;
    for (const double sample : mono) finite = finite && std::isfinite(sample);
    CHECK(finite);
}

TEST_CASE("sample cache loads and shapes a wav layer", "[core]") {
    // Round-trip a short sine through the cache and the layer renderer.
    const auto dir = std::filesystem::temp_directory_path() / "drumcore_opk_samples";
    std::filesystem::create_directories(dir);
    const std::string path = (dir / "one.wav").string();
    std::vector<float> samples(2048);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<float>(0.6 * std::sin(drum::dmath::kTwoPi * 110.0 *
                                                      static_cast<double>(i) / kSampleRate));
    }
    std::string error;
    REQUIRE(drum::write_wav(path, samples.data(), samples.size(), 1, kSampleRate, 24, &error));

    drum::SampleCache cache(dir.string());
    const drum::SampleCache::Asset& asset = cache.load("one.wav");
    CHECK(asset.mono.size() == samples.size());

    drum::SampleLayer layer;
    layer.path = "one.wav";
    layer.gain_db = 0.0;
    const std::vector<double> rendered = drum::renderSampleLayer(asset, layer, kSampleRate);
    CHECK(!rendered.empty());
    double peak = 0.0;
    bool finite = true;
    for (const double x : rendered) {
        finite = finite && std::isfinite(x);
        peak = std::max(peak, std::fabs(x));
    }
    CHECK(finite);
    CHECK(peak == Catch::Approx(1.0).margin(1e-6));

    // A silent source is an error, never a silent layer.
    const std::string silentPath = (dir / "silent.wav").string();
    std::vector<float> silent(512, 0.0f);
    REQUIRE(drum::write_wav(silentPath, silent.data(), silent.size(), 1, kSampleRate, 24,
                            &error));
    const drum::SampleCache::Asset& silentAsset = cache.load("silent.wav");
    bool threw = false;
    try {
        (void)drum::renderSampleLayer(silentAsset, layer, kSampleRate);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
