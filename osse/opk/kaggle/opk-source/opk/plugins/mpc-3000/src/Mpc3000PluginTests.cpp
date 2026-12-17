// MPC 3000 OPK plugin tests.
//
// The original MPC3000 plugin test executables (Vst3HostSmoke, MidiLearnSmoke,
// PluginStateSmoke, MpcImporter/Exporter smokes, ...) are JUCE- and
// host-bound; OPK has no VST hosting and no JUCE. These cases cover the same
// contracts that survive the port: the host parameter surface against the
// engine catalogue, parameter application, state round-trip and rejection,
// determinism, extreme values, note routing, meters and mono output.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <opk/events.h>
#include <opk/process.h>
#include <opk/state.h>

#include "Mpc3000Plugin.h"

namespace {

using Catch::Approx;
using opk::plugins::Mpc3000Plugin;

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;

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

opk::Event midi(std::uint8_t status, std::uint8_t data1, std::uint8_t data2) {
    opk::Event event;
    event.type = opk::EventType::Midi;
    event.midi = {status, data1, data2};
    return event;
}

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

// One MPC3000 engine commits ~130-160 MB (the DSP wave RAM is a fixed 128 MB
// array in the engine). On a machine whose commit limit is momentarily
// exhausted by other processes, the engine allocation can throw bad_alloc even
// though nothing is wrong with the plugin. Retry for a bounded time so the
// suite tests the plugin, not the free memory of the machine at that instant;
// a persistent shortage still fails after the budget.
constexpr int kConstructAttempts = 480; // 480 x 250 ms = 120 s
std::unique_ptr<Mpc3000Plugin> makePluginRetrying() {
    for (int attempt = 1;; ++attempt) {
        try {
            return std::make_unique<Mpc3000Plugin>();
        } catch (const std::bad_alloc&) {
            if (attempt >= kConstructAttempts) throw;
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }
}

struct Harness {
    // The engine carries megabytes of fixed DSP state; the original plugin
    // tests link with an 8 MB stack for the same reason. Keep instances on the
    // heap like the VST3 factory does.
    std::unique_ptr<Mpc3000Plugin> pluginPtr = makePluginRetrying();
    Mpc3000Plugin& plugin = *pluginPtr;
    std::vector<float> left;
    std::vector<float> right;

    explicit Harness(int maxBlock = kBlockSize)
        : left(static_cast<std::size_t>(maxBlock), 0.0f),
          right(static_cast<std::size_t>(maxBlock), 0.0f) {
        plugin.prepare(opk::PrepareContext{kSampleRate, maxBlock});
    }

    void render(int frames, std::span<const opk::Event> events = {}) {
        REQUIRE(frames <= static_cast<int>(left.size()));
        float* channels[2] = {left.data(), right.data()};
        opk::AudioBlock audio{channels, 2, frames};
        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = static_cast<int>(left.size());
        plugin.process(context, audio, events);
    }

    // Renders an arbitrary length in prepared-size blocks.
    void renderFor(int frames, std::span<const opk::Event> events = {}) {
        while (frames > 0) {
            const int n = std::min(frames, static_cast<int>(left.size()));
            render(n, events);
            frames -= n;
        }
    }

    float peak(int frames) const {
        float p = 0.0f;
        for (int i = 0; i < frames; ++i) {
            p = std::max(p, std::fabs(left[static_cast<std::size_t>(i)]));
            p = std::max(p, std::fabs(right[static_cast<std::size_t>(i)]));
        }
        return p;
    }
};

// 16-bit mono WAV in memory, so the engine's real WAV decoder is exercised.
std::vector<std::uint8_t> makeSineWav(int frames, int sampleRate, double hz, double amp) {
    const int dataBytes = frames * 2;
    std::vector<std::uint8_t> wav(static_cast<std::size_t>(44 + dataBytes), 0);
    auto put32 = [&wav](int offset, std::uint32_t value) {
        std::memcpy(wav.data() + offset, &value, 4);
    };
    auto put16 = [&wav](int offset, std::uint16_t value) {
        std::memcpy(wav.data() + offset, &value, 2);
    };
    std::memcpy(wav.data() + 0, "RIFF", 4);
    put32(4, static_cast<std::uint32_t>(36 + dataBytes));
    std::memcpy(wav.data() + 8, "WAVE", 4);
    std::memcpy(wav.data() + 12, "fmt ", 4);
    put32(16, 16);
    put16(20, 1); // PCM
    put16(22, 1); // mono
    put32(24, static_cast<std::uint32_t>(sampleRate));
    put32(28, static_cast<std::uint32_t>(sampleRate * 2));
    put16(32, 2);
    put16(34, 16);
    std::memcpy(wav.data() + 36, "data", 4);
    put32(40, static_cast<std::uint32_t>(dataBytes));
    for (int i = 0; i < frames; ++i) {
        const double phase = 2.0 * 3.14159265358979323846 * hz * static_cast<double>(i) /
                             static_cast<double>(sampleRate);
        const auto sample = static_cast<std::int16_t>(
            std::lround(std::sin(phase) * amp * 32767.0));
        std::memcpy(wav.data() + 44 + static_cast<std::size_t>(i) * 2, &sample, 2);
    }
    return wav;
}

// Loads a 100 ms sine into the sampler and maps it to one pad.
void loadPadSample(Mpc3000Plugin& plugin, int pad) {
    const auto wav = makeSineWav(4800, 48000, 220.0, 0.8);
    std::string error;
    REQUIRE(plugin.engine().loadSampleFromMemory(wav.data(), wav.size(), "sine", &error));
    const int slot = plugin.engine().currentSlotIndex();
    REQUIRE(slot >= 0);
    REQUIRE(plugin.engine().assignPadSample(pad, slot, 0));
}

bool allFinite(const Harness& harness, int frames) {
    for (int i = 0; i < frames; ++i) {
        if (!std::isfinite(harness.left[static_cast<std::size_t>(i)]) ||
            !std::isfinite(harness.right[static_cast<std::size_t>(i)])) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE("MPC 3000 host parameter surface matches the engine catalogue", "[mpc3000][params]") {
    Mpc3000Plugin plugin;
    REQUIRE(plugin.params().size() == static_cast<int>(Mpc3000Plugin::kNumParams));
    REQUIRE(plugin.params().size() == 54);

    const auto& store = plugin.engine().params();
    std::set<std::string> ids;
    std::set<std::uint32_t> wireIds;

    for (int i = 0; i < plugin.params().size(); ++i) {
        const opk::ParamInfo& info = plugin.params().info(i);
        const char* engineId = Mpc3000Plugin::kEngineIds[static_cast<std::size_t>(i)];
        const auto* spec = store.find(engineId);
        REQUIRE(spec != nullptr);

        CHECK(lower(engineId) == std::string(info.id));
        CHECK(info.min == Approx(static_cast<float>(spec->min)));
        CHECK(info.max == Approx(static_cast<float>(spec->max)));
        CHECK(info.defaultValue == Approx(static_cast<float>(spec->def)));
        CHECK(std::string(info.unit) == spec->unit);
        CHECK(ids.insert(std::string(info.id)).second);
        CHECK(wireIds.insert(opk::paramWireId(info.id)).second);
        CHECK(plugin.params().stableId(i) == opk::stableParamId(info.id));
    }
}

TEST_CASE("default parameter values are mirrored into the engine", "[mpc3000][params]") {
    Harness harness;
    const auto& store = harness.plugin.engine().params();
    for (int i = 0; i < harness.plugin.params().size(); ++i) {
        const auto* spec = store.find(Mpc3000Plugin::kEngineIds[static_cast<std::size_t>(i)]);
        REQUIRE(spec != nullptr);
        CHECK(store.getReal(spec->id) == Approx(spec->def).margin(1.0e-4));
    }
}

TEST_CASE("paramChanged stores the value and the audio thread applies it", "[mpc3000][params]") {
    Harness harness;
    harness.plugin.paramChanged(Mpc3000Plugin::kMasterGain, 6.0f);
    CHECK(harness.plugin.paramValue(Mpc3000Plugin::kMasterGain) == Approx(6.0f));
    // Not applied to the engine until the next block.
    CHECK(harness.plugin.engine().params().getReal("master.gain") == Approx(0.0).margin(1.0e-6));

    harness.render(64);
    CHECK(harness.plugin.engine().params().getReal("master.gain") == Approx(6.0).margin(1.0e-4));

    // Out-of-range and NaN input are clamped by the parameter metadata.
    harness.plugin.paramChanged(Mpc3000Plugin::kMasterGain, 999.0f);
    CHECK(harness.plugin.paramValue(Mpc3000Plugin::kMasterGain) == Approx(12.0f));
    harness.plugin.paramChanged(Mpc3000Plugin::kMasterGain, std::nanf(""));
    CHECK(std::isfinite(harness.plugin.paramValue(Mpc3000Plugin::kMasterGain)));
}

TEST_CASE("choice parameters map onto the engine's discrete values", "[mpc3000][params]") {
    Harness harness;
    harness.plugin.paramChanged(Mpc3000Plugin::kMasterCharacter, 2.0f);
    harness.plugin.paramChanged(Mpc3000Plugin::kFilterMode, 1.0f);
    harness.plugin.paramChanged(Mpc3000Plugin::kOutstageDeemphasis, 1.0f);
    harness.plugin.paramChanged(Mpc3000Plugin::kOutstageOsFactor, 8.0f);
    harness.render(64);

    const auto& store = harness.plugin.engine().params();
    CHECK(store.getReal("master.character") == Approx(2.0));
    CHECK(store.getReal("filter.mode") == Approx(1.0));
    CHECK(store.getReal("outstage.deemphasis") == Approx(1.0));
    CHECK(store.getReal("outstage.osFactor") == Approx(8.0));
}

TEST_CASE("a fresh instance renders silence", "[mpc3000][process]") {
    Harness harness;
    for (int block = 0; block < 8; ++block) {
        harness.render(256);
        CHECK(harness.peak(256) == 0.0f);
    }
}

TEST_CASE("melodic notes play the built-in synth", "[mpc3000][process]") {
    Harness harness;
    const opk::Event on = noteOn(30, 0.8f); // below the 36.. drum map: melodic
    float peak = 0.0f;
    for (int block = 0; block < 16; ++block) {
        harness.render(256, std::span<const opk::Event>(&on, 1));
        peak = std::max(peak, harness.peak(256));
    }
    CHECK(peak > 1.0e-4f);
    CHECK(allFinite(harness, 256));
}

TEST_CASE("pad notes trigger a loaded sample", "[mpc3000][process]") {
    Harness harness;
    loadPadSample(harness.plugin, 0);
    const opk::Event on = noteOn(36, 1.0f); // GM drum start -> pad 0
    harness.render(256, std::span<const opk::Event>(&on, 1));
    CHECK(harness.plugin.engine().padState(0).active);
    CHECK(harness.peak(256) > 1.0e-3f);

    const opk::Event off = noteOff(36);
    harness.render(256, std::span<const opk::Event>(&off, 1));
    harness.renderFor(48000); // well past the 30 ms default release
    CHECK_FALSE(harness.plugin.engine().padState(0).active);
}

TEST_CASE("velocity-zero note-on releases like a note-off", "[mpc3000][process]") {
    Harness harness;
    loadPadSample(harness.plugin, 0);
    const opk::Event on = noteOn(36, 1.0f);
    harness.render(64, std::span<const opk::Event>(&on, 1));
    REQUIRE(harness.plugin.engine().padState(0).active);

    const opk::Event zero = noteOn(36, 0.0f);
    harness.render(64, std::span<const opk::Event>(&zero, 1));
    harness.renderFor(48000);
    CHECK_FALSE(harness.plugin.engine().padState(0).active);
}

TEST_CASE("MIDI CC, pitch bend and channel pressure are finite", "[mpc3000][midi]") {
    Harness harness;
    std::array<opk::Event, 4> events = {
        midi(0xB0, 74, 100), midi(0xE0, 0, 64), midi(0xD0, 90, 0),
        noteOn(64, 0.7f),
    };
    harness.render(256, events);
    CHECK(allFinite(harness, 256));
}

TEST_CASE("extreme parameter values stay finite and bounded", "[mpc3000][extremes]") {
    Harness harness;
    for (int i = 0; i < harness.plugin.params().size(); ++i) {
        harness.plugin.paramChanged(i, harness.plugin.params().info(i).min);
    }
    harness.render(256);
    CHECK(allFinite(harness, 256));
    CHECK(harness.peak(256) < 100.0f);

    for (int i = 0; i < harness.plugin.params().size(); ++i) {
        harness.plugin.paramChanged(i, harness.plugin.params().info(i).max);
    }
    const opk::Event on = noteOn(60, 1.0f);
    harness.render(256, std::span<const opk::Event>(&on, 1));
    CHECK(allFinite(harness, 256));
    CHECK(harness.peak(256) < 100.0f);
}

TEST_CASE("rendering is deterministic across two identical instances", "[mpc3000][determinism]") {
    const auto run = []() {
        Harness harness;
        loadPadSample(harness.plugin, 0);
        std::vector<float> out;
        const opk::Event events[] = {noteOn(36, 0.9f), noteOn(60, 0.6f)};
        for (int block = 0; block < 32; ++block) {
            harness.render(128, std::span<const opk::Event>(events, 2));
            out.insert(out.end(), harness.left.begin(), harness.left.begin() + 128);
            out.insert(out.end(), harness.right.begin(), harness.right.begin() + 128);
        }
        return out;
    };

    const std::vector<float> first = run();
    const std::vector<float> second = run();
    REQUIRE(first.size() == second.size());
    CHECK(std::memcmp(first.data(), second.data(), first.size() * sizeof(float)) == 0);
}

TEST_CASE("state round-trips parameters and transport", "[mpc3000][state]") {
    // One engine instance at a time. An MPC3000 engine commits ~130 MB (the
    // 128 MB DSP wave RAM is fixed by the engine), so keeping the source and
    // the restored instance alive together doubled the suite's peak and made
    // a transient allocation failure possible on a loaded machine.
    std::vector<std::byte> buffer(1u << 20);
    std::array<float, Mpc3000Plugin::kNumParams> expected{};
    std::size_t written = 0;
    {
        Harness source;
        source.plugin.paramChanged(Mpc3000Plugin::kMasterGain, -6.0f);
        source.plugin.paramChanged(Mpc3000Plugin::kDelayMix, 77.0f);
        source.plugin.paramChanged(Mpc3000Plugin::kCompRatio, 9.0f);
        source.render(64);
        source.plugin.engine().transport().tempo = 123.0;

        opk::StateWriter writer{std::span<std::byte>(buffer.data(), buffer.size())};
        source.plugin.saveState(writer);
        REQUIRE(writer.finalize());
        written = writer.bytesWritten();
        for (int i = 0; i < source.plugin.params().size(); ++i) {
            expected[static_cast<std::size_t>(i)] = source.plugin.paramValue(i);
        }
    }

    opk::StateReader reader{std::span<const std::byte>(buffer.data(), written)};
    REQUIRE(reader.ok());

    Harness restored;
    REQUIRE(restored.plugin.loadState(reader));
    for (int i = 0; i < restored.plugin.params().size(); ++i) {
        CHECK(restored.plugin.paramValue(i) == Approx(expected[static_cast<std::size_t>(i)]));
    }
    CHECK(restored.plugin.engine().transport().tempo == Approx(123.0));
    CHECK(restored.plugin.engine().params().getReal("fx.delay.mix") == Approx(77.0));
    CHECK(restored.plugin.engine().params().getReal("fx.comp.ratio") == Approx(9.0));
}

TEST_CASE("loadState rejects foreign, future and truncated payloads", "[mpc3000][state]") {
    Harness harness;
    std::vector<std::byte> buffer(256);

    SECTION("foreign magic") {
        opk::StateWriter writer{std::span<std::byte>(buffer.data(), buffer.size())};
        writer.writeU32(0xDEADBEEFu);
        writer.writeU32(1);
        REQUIRE(writer.finalize());
        opk::StateReader reader{std::span<const std::byte>(buffer.data(), writer.bytesWritten())};
        REQUIRE(reader.ok());
        CHECK_FALSE(harness.plugin.loadState(reader));
    }
    SECTION("future version") {
        opk::StateWriter writer{std::span<std::byte>(buffer.data(), buffer.size())};
        writer.writeU32(0x3133504Du);
        writer.writeU32(99);
        REQUIRE(writer.finalize());
        opk::StateReader reader{std::span<const std::byte>(buffer.data(), writer.bytesWritten())};
        REQUIRE(reader.ok());
        CHECK_FALSE(harness.plugin.loadState(reader));
    }
    SECTION("truncated payload") {
        opk::StateWriter writer{std::span<std::byte>(buffer.data(), buffer.size())};
        writer.writeU32(0x3133504Du);
        writer.writeU32(1);
        REQUIRE(writer.finalize());
        opk::StateReader reader{std::span<const std::byte>(buffer.data(), writer.bytesWritten())};
        REQUIRE(reader.ok());
        CHECK_FALSE(harness.plugin.loadState(reader));
    }
}

TEST_CASE("mono host output is the stereo downmix", "[mpc3000][process]") {
    auto renderMono = []() {
        auto plugin = makePluginRetrying();
        plugin->prepare(opk::PrepareContext{kSampleRate, kBlockSize});
        std::array<float, 128> mono{};
        float* channels[1] = {mono.data()};
        opk::AudioBlock audio{channels, 1, 128};
        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = kBlockSize;
        const opk::Event on = noteOn(30, 0.8f);
        plugin->process(context, audio, std::span<const opk::Event>(&on, 1));
        return mono;
    };

    const std::array<float, 128> mono = renderMono();
    Harness stereo;
    const opk::Event on = noteOn(30, 0.8f);
    stereo.render(128, std::span<const opk::Event>(&on, 1));
    for (int i = 0; i < 128; ++i) {
        const float expected =
            0.5f * (stereo.left[static_cast<std::size_t>(i)] + stereo.right[static_cast<std::size_t>(i)]);
        CHECK(mono[static_cast<std::size_t>(i)] == Approx(expected).margin(1.0e-7f));
    }
}

TEST_CASE("blocks larger than the prepared maximum are chunked safely", "[mpc3000][process]") {
    Harness harness(64); // scratch holds 64 frames
    loadPadSample(harness.plugin, 0);
    // Harness's buffers are 64 frames; use a local 512-frame block through the
    // same plugin to prove process() chunks instead of overflowing.
    std::array<float, 512> left{};
    std::array<float, 512> right{};
    float* channels[2] = {left.data(), right.data()};
    opk::AudioBlock audio{channels, 2, 512};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = 512;
    const opk::Event on = noteOn(36, 1.0f);
    harness.plugin.process(context, audio, std::span<const opk::Event>(&on, 1));
    for (int i = 0; i < 512; ++i) {
        CHECK(std::isfinite(left[static_cast<std::size_t>(i)]));
        CHECK(std::isfinite(right[static_cast<std::size_t>(i)]));
    }
    CHECK(std::any_of(left.begin(), left.end(), [](float v) { return v != 0.0f; }));
}

TEST_CASE("meters publish output level and voice count", "[mpc3000][meters]") {
    Harness harness;
    harness.render(64);
    const opk::MeterIndex level = harness.plugin.meters().find("out.l");
    const opk::MeterIndex voices = harness.plugin.meters().find("voices");
    REQUIRE(level != opk::kInvalidMeter);
    REQUIRE(voices != opk::kInvalidMeter);
    CHECK(harness.plugin.meters().value(level) <= -59.0f);

    const opk::Event on = noteOn(30, 0.9f);
    harness.render(256, std::span<const opk::Event>(&on, 1));
    CHECK(harness.plugin.meters().value(level) > -60.0f);
    CHECK(harness.plugin.meters().value(voices) >= 0.0f);
}

TEST_CASE("latency follows the engine output stage", "[mpc3000][process]") {
    Harness harness;
    CHECK(harness.plugin.latencySamples() == harness.plugin.engine().getLatencySamples());
    CHECK(harness.plugin.latencySamples() >= 0);
}

TEST_CASE("file import action reports state instead of failing", "[mpc3000][ui]") {
    Harness harness;
    // An unknown path is refused by the engine; the action still returns a
    // JSON object and never throws.
    const std::string state = harness.plugin.uiAction("file.import", "Z:/does/not/exist.wav");
    CHECK(state.find("\"ok\":false") != std::string::npos);
    CHECK(state.find("error") != std::string::npos);

    const std::string idle = harness.plugin.uiStateJson();
    CHECK(idle.find("\"activeSynth\"") != std::string::npos);
    CHECK(idle.find("\"slots\"") != std::string::npos);
}
