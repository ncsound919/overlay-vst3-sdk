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
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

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

// ---- MPC3000 React editor protocol helpers (ui/src/types/protocol.ts) ----
using Json = nlohmann::json;

void sendUi(Mpc3000Plugin& plugin, const Json& message) {
    const std::string text = message.dump();
    REQUIRE(plugin.uiHandleRawMessage(text));
}

std::vector<Json> pumpUi(Mpc3000Plugin& plugin) {
    std::vector<std::string> raw;
    plugin.uiPumpRawMessages(raw);
    std::vector<Json> events;
    for (const auto& text : raw) {
        Json parsed = Json::parse(text, nullptr, false);
        if (!parsed.is_discarded() && parsed.is_object()) events.push_back(std::move(parsed));
    }
    return events;
}

const Json* findEvent(const std::vector<Json>& events, const std::string& type) {
    const Json* found = nullptr;
    for (const auto& event : events) {
        if (event.contains("type") && event["type"].is_string() &&
            event["type"].get<std::string>() == type) {
            found = &event;
        }
    }
    return found;
}

std::string decodePeakMagic(const std::string& base64) {
    auto value = [&base64](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    if (base64.size() < 6) return {};
    const int a = value(base64[0]);
    const int b = value(base64[1]);
    const int c = value(base64[2]);
    const int d = value(base64[3]);
    if (a < 0 || b < 0 || c < 0 || d < 0) return {};
    const unsigned char out[3] = {
        static_cast<unsigned char>((a << 2) | (b >> 4)),
        static_cast<unsigned char>(((b & 15) << 4) | (c >> 2)),
        static_cast<unsigned char>(((c & 3) << 6) | d),
    };
    return std::string(reinterpret_cast<const char*>(out), 3);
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
    CHECK(idle.find("\"automation\"") != std::string::npos);
    CHECK(idle.find("\"learning\"") != std::string::npos);
}

TEST_CASE("MIDI learn binds the next CC and drives the parameter", "[mpc3000][midi][learn]") {
    Harness harness;
    auto& plugin = harness.plugin;

    // The AutomationPanel contract: arm a parameter, the next CC binds to it.
    const std::string armed = plugin.uiAction("automation.learn", "master.gain");
    CHECK(armed.find("\"learning\":\"master.gain\"") != std::string::npos);

    // A CC on any channel teaches the armed mapping and does not apply yet.
    const opk::Event cc74 = midi(0xB2, 74, 0);
    harness.render(64, std::span<const opk::Event>(&cc74, 1));

    const std::string afterLearn = plugin.uiStateJson();
    CHECK(afterLearn.find("\"learning\":null") != std::string::npos);
    CHECK(afterLearn.find("\"master.gain\":{\"cc\":74") != std::string::npos);

    // Now the same CC moves the mapped parameter and reports it to the host.
    const float before = plugin.paramValue(Mpc3000Plugin::kMasterGain);
    const opk::Event ccFull = midi(0xB2, 74, 127);
    harness.render(64, std::span<const opk::Event>(&ccFull, 1));
    CHECK(plugin.paramValue(Mpc3000Plugin::kMasterGain) > before);

    opk::ParamChange change;
    bool reported = false;
    while (plugin.paramChanges()->pop(change)) {
        if (change.index == Mpc3000Plugin::kMasterGain) {
            reported = true;
            CHECK(change.normalised == Approx(1.0f));
        }
    }
    CHECK(reported);
    CHECK(plugin.engine().params().getReal("master.gain") ==
          Approx(plugin.paramValue(Mpc3000Plugin::kMasterGain)));

    // The CC reaches the engine on the same block (dirty applied before render).
    harness.render(64);
    CHECK(plugin.engine().params().getReal("master.gain") ==
          Approx(plugin.paramValue(Mpc3000Plugin::kMasterGain)));
}

TEST_CASE("automation.set and clear edit the CC map", "[mpc3000][midi][learn]") {
    Harness harness;
    auto& plugin = harness.plugin;

    const std::string set = plugin.uiAction(
        "automation.set", "id=fx.delay.mix;cc=10;min=0.25;max=0.75;slew=0");
    CHECK(set.find("\"fx.delay.mix\":{\"cc\":10") != std::string::npos);
    CHECK(set.find("\"min\":0.25") != std::string::npos);
    CHECK(set.find("\"max\":0.75") != std::string::npos);

    // CC value 0 lands on min, 127 on max.
    const opk::Event ccZero = midi(0xB0, 10, 0);
    harness.render(64, std::span<const opk::Event>(&ccZero, 1));
    const float normalisedLo = plugin.params().normalise(
        Mpc3000Plugin::kDelayMix, plugin.paramValue(Mpc3000Plugin::kDelayMix));
    CHECK(normalisedLo == Approx(0.25f).margin(1.0e-3f));

    const opk::Event ccFull = midi(0xB0, 10, 127);
    harness.render(64, std::span<const opk::Event>(&ccFull, 1));
    const float normalisedHi = plugin.params().normalise(
        Mpc3000Plugin::kDelayMix, plugin.paramValue(Mpc3000Plugin::kDelayMix));
    CHECK(normalisedHi == Approx(0.75f).margin(1.0e-3f));

    // Unrelated CC does nothing.
    const float held = plugin.paramValue(Mpc3000Plugin::kDelayMix);
    const opk::Event other = midi(0xB0, 11, 64);
    harness.render(64, std::span<const opk::Event>(&other, 1));
    CHECK(plugin.paramValue(Mpc3000Plugin::kDelayMix) == Approx(held));

    const std::string cleared = plugin.uiAction("automation.clear", "fx.delay.mix");
    CHECK(cleared.find("fx.delay.mix") == std::string::npos);
    const opk::Event ccBack = midi(0xB0, 10, 0);
    harness.render(64, std::span<const opk::Event>(&ccBack, 1));
    CHECK(plugin.paramValue(Mpc3000Plugin::kDelayMix) == Approx(held));
}

TEST_CASE("automation slew ramps toward the target", "[mpc3000][midi][learn]") {
    Harness harness;
    auto& plugin = harness.plugin;
    plugin.uiAction("automation.set", "id=mix.ch-1.gain;cc=20;min=0;max=1;slew=500");

    // Start from a known position: 0 dB sits at normalised ~0.83 on -60..12 dB.
    const float startNorm = plugin.params().normalise(
        Mpc3000Plugin::kMixCh1Gain, plugin.paramValue(Mpc3000Plugin::kMixCh1Gain));

    const opk::Event ccFull = midi(0xB0, 20, 127);
    harness.render(64, std::span<const opk::Event>(&ccFull, 1));
    const float afterOneBlock = plugin.params().normalise(
        Mpc3000Plugin::kMixCh1Gain, plugin.paramValue(Mpc3000Plugin::kMixCh1Gain));

    // 64 frames at 48 kHz is ~1.3 ms of a 500 ms ramp: it has started, not arrived.
    CHECK(afterOneBlock > startNorm);
    CHECK(afterOneBlock < startNorm + 0.05f);

    // Run the ramp out (500 ms > 0.6 s of blocks); it must reach the target.
    for (int block = 0; block < 40; ++block) harness.render(512);
    const float settled = plugin.params().normalise(
        Mpc3000Plugin::kMixCh1Gain, plugin.paramValue(Mpc3000Plugin::kMixCh1Gain));
    CHECK(settled == Approx(1.0f).margin(1.0e-3f));
}

TEST_CASE("MIDI learn bindings round-trip through state", "[mpc3000][state][learn]") {
    std::vector<std::byte> buffer(1u << 20);
    std::size_t written = 0;
    {
        Harness source;
        source.plugin.uiAction("automation.set", "id=fx.reverb.mix;cc=91;min=0;max=1;slew=0");
        source.plugin.uiAction("automation.set", "id=mix.master.pan;cc=12;min=0.1;max=0.9;slew=20");
        opk::StateWriter writer{std::span<std::byte>(buffer.data(), buffer.size())};
        source.plugin.saveState(writer);
        REQUIRE(writer.finalize());
        written = writer.bytesWritten();
    }

    Harness restored;
    opk::StateReader reader{std::span<const std::byte>(buffer.data(), written)};
    REQUIRE(reader.ok());
    REQUIRE(restored.plugin.loadState(reader));
    const std::string state = restored.plugin.uiStateJson();
    CHECK(state.find("\"fx.reverb.mix\":{\"cc\":91") != std::string::npos);
    CHECK(state.find("\"mix.master.pan\":{\"cc\":12") != std::string::npos);
    CHECK(state.find("\"slew\":20") != std::string::npos);

    // The restored binding is live.
    const opk::Event cc = midi(0xB0, 91, 127);
    restored.render(64, std::span<const opk::Event>(&cc, 1));
    const float norm = restored.plugin.params().normalise(
        Mpc3000Plugin::kReverbMix, restored.plugin.paramValue(Mpc3000Plugin::kReverbMix));
    CHECK(norm == Approx(1.0f).margin(1.0e-3f));
}

TEST_CASE("hosted VST3 section is present and reports errors", "[mpc3000][host]") {
    Harness harness;
    auto& plugin = harness.plugin;

    const std::string idle = plugin.uiStateJson();
    CHECK(idle.find("\"host\":{") != std::string::npos);
    CHECK(idle.find("\"availableHost\":true") != std::string::npos);
    CHECK(idle.find("\"effects\":[]") != std::string::npos);
    CHECK(idle.find("\"instrument\":null") != std::string::npos);

    // Loading from an empty scan list is refused and reported, not a crash.
    plugin.uiAction("host.loadEffect", "0");
    const std::string afterLoad = plugin.uiStateJson();
    CHECK(afterLoad.find("\"error\":\"") != std::string::npos);
    CHECK(afterLoad.find("\"effects\":[]") != std::string::npos);

    // Loading, unloading and bypassing on an empty chain are harmless.
    plugin.uiAction("host.unloadEffect", "0");
    plugin.uiAction("host.unloadInstrument", "");
    plugin.uiAction("host.bypassEffect", "0;1");
    plugin.uiAction("host.bypassInstrument", "1");
    CHECK(plugin.latencySamples() == harness.plugin.engine().getLatencySamples());

    // Scanning an empty directory succeeds and finds nothing.
    const auto emptyDir = std::filesystem::temp_directory_path() / "mpc3000-opk-host-empty";
    std::filesystem::create_directories(emptyDir);
    plugin.uiAction("host.scan", emptyDir.string());
    CHECK(plugin.uiStateJson().find("\"available\":[]") != std::string::npos);
    std::filesystem::remove_all(emptyDir);
}

TEST_CASE("hosted VST3 chain state round-trips when empty", "[mpc3000][state][host]") {
    std::vector<std::byte> buffer(1u << 20);
    std::size_t written = 0;
    {
        Harness source;
        opk::StateWriter writer{std::span<std::byte>(buffer.data(), buffer.size())};
        source.plugin.saveState(writer);
        REQUIRE(writer.finalize());
        written = writer.bytesWritten();
    }
    Harness restored;
    opk::StateReader reader{std::span<const std::byte>(buffer.data(), written)};
    REQUIRE(reader.ok());
    REQUIRE(restored.plugin.loadState(reader));
    CHECK(restored.plugin.uiStateJson().find("\"instrument\":null") != std::string::npos);
    CHECK(restored.plugin.uiStateJson().find("\"effects\":[]") != std::string::npos);
}

// Real-plugin integration: set MPC3000_HOST_TEST_DIR to a folder with one or
// more VST3 bundles (for example the OPK build's VST3 folder). Skipped when
// unset so the suite stays host-independent.
TEST_CASE("hosted VST3 effects chain loads, processes and round-trips state",
          "[mpc3000][host][integration]") {
    const char* dir = std::getenv("MPC3000_HOST_TEST_DIR");
    if (dir == nullptr || *dir == '\0') {
        WARN("MPC3000_HOST_TEST_DIR not set; hosted VST3 integration test skipped");
        return;
    }

    Harness harness;
    auto& plugin = harness.plugin;
    plugin.uiAction("host.scan", dir);
    const std::string scannedState = plugin.uiStateJson();
    INFO(scannedState);
    REQUIRE(scannedState.find("\"available\":[") != std::string::npos);
    // Pick the first available plugin whose name this suite can host (any
    // non-instrument effect reported by the scan).
    int effectIndex = -1;
    {
        const std::size_t pos = scannedState.find("\"available\":[");
        std::size_t cursor = pos;
        while (true) {
            const std::size_t indexAt = scannedState.find("\"index\":", cursor);
            if (indexAt == std::string::npos) break;
            const std::size_t instrumentAt = scannedState.find("\"instrument\":", indexAt);
            if (instrumentAt == std::string::npos) break;
            const bool isInstrument =
                scannedState.compare(instrumentAt + 13, 4, "true") == 0;
            // Only the first entry list (before "effects") belongs to the scan.
            const std::size_t effectsAt = scannedState.find("\"effects\":", indexAt);
            if (indexAt > effectsAt) break;
            if (!isInstrument) {
                effectIndex = std::atoi(scannedState.substr(indexAt + 8).c_str());
                break;
            }
            cursor = instrumentAt + 13;
        }
    }
    if (effectIndex < 0) {
        WARN("no non-instrument VST3 found in MPC3000_HOST_TEST_DIR; skipped");
        return;
    }

    plugin.uiAction("host.loadEffect", std::to_string(effectIndex));
    const std::string loadedState = plugin.uiStateJson();
    INFO(loadedState);
    CHECK(loadedState.find("\"effects\":[{\"index\":0") != std::string::npos);

    // Prepare again so the newly loaded slot gets the audio lifecycle, then
    // render notes through the engine -> hosted chain.
    harness.plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    CHECK(plugin.latencySamples() >= plugin.engine().getLatencySamples());

    const opk::Event on = noteOn(30, 0.9f);
    harness.render(256, std::span<const opk::Event>(&on, 1));
    bool finite = true;
    for (const float v : harness.left) finite = finite && std::isfinite(v);
    for (const float v : harness.right) finite = finite && std::isfinite(v);
    CHECK(finite);

    // Bypass toggles through the action contract.
    plugin.uiAction("host.bypassEffect", "0;1");
    CHECK(plugin.uiStateJson().find("\"bypassed\":true") != std::string::npos);

    // Save with the hosted effect, restore into a fresh instance.
    std::vector<std::byte> buffer(2u << 20);
    std::size_t written = 0;
    {
        opk::StateWriter writer{std::span<std::byte>(buffer.data(), buffer.size())};
        plugin.saveState(writer);
        REQUIRE(writer.finalize());
        written = writer.bytesWritten();
    }
    {
        Harness restored;
        opk::StateReader reader{std::span<const std::byte>(buffer.data(), written)};
        REQUIRE(reader.ok());
        REQUIRE(restored.plugin.loadState(reader));
        const std::string restoredState = restored.plugin.uiStateJson();
        INFO(restoredState);
        CHECK(restoredState.find("\"effects\":[{\"index\":0") != std::string::npos);
        CHECK(restoredState.find("\"bypassed\":true") != std::string::npos);
        restored.plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
        const opk::Event on2 = noteOn(30, 0.9f);
        restored.render(256, std::span<const opk::Event>(&on2, 1));
        CHECK(std::isfinite(restored.left[0]));
    }

    plugin.uiAction("host.unloadEffect", "0");
    CHECK(plugin.uiStateJson().find("\"effects\":[]") != std::string::npos);
}

TEST_CASE("MPC 3000 editor protocol: UI_READY returns a complete snapshot", "[mpc3000][ui]") {
    Mpc3000Plugin plugin;
    CHECK(plugin.uiUsesCustomProtocol());

    sendUi(plugin, Json{{"type", "UI_READY"}});
    const std::vector<Json> events = pumpUi(plugin);
    const Json* snapshot = findEvent(events, "SNAPSHOT");
    REQUIRE(snapshot != nullptr);
    CHECK((*snapshot)["protocolVersion"] == "1.1.0");
    CHECK((*snapshot)["params"].is_object());
    CHECK((*snapshot)["params"].size() > 1000);
    CHECK((*snapshot)["params"].contains("fx.delay.mix"));
    CHECK((*snapshot)["params"].contains("pad.0.level"));
    CHECK((*snapshot)["params"].contains("mix.ch-1.gain"));
    CHECK((*snapshot)["params"].contains("mix.master.gain"));
    CHECK((*snapshot)["params"].contains("outstage.reconFc"));
    CHECK((*snapshot)["transport"]["playMode"] == "pattern");
    CHECK((*snapshot)["performance"]["noteRepeatRate"] == "1/16");
    CHECK((*snapshot)["project"]["programMode"] == "drum");
    CHECK((*snapshot)["sample"].is_null());
    CHECK((*snapshot)["slices"].is_array());
    CHECK((*snapshot)["pads"].size() == 128);
    CHECK((*snapshot)["memory"]["slotsCap"] == 128);
    CHECK((*snapshot)["sequencer"]["patterns"].is_array());
    CHECK((*snapshot)["sequencer"]["trackCount"] == 8);
    CHECK((*snapshot)["mixer"]["channels"].size() == 8);
    CHECK((*snapshot)["mixer"]["buses"].size() == 2);
    CHECK((*snapshot)["mixer"]["selectedChannelId"] == "ch-1");
    CHECK((*snapshot)["fx"]["master"].is_array());
    REQUIRE((*snapshot)["synths"]["synths"].size() == 1);
    CHECK((*snapshot)["synths"]["synths"][0]["id"] == "chipstring");
    CHECK((*snapshot)["synths"]["synths"][0]["params"].size() > 30);
    CHECK((*snapshot)["pluginHost"]["scanned"] == false);
    CHECK((*snapshot)["midi"]["learning"] == false);
}

TEST_CASE("MPC 3000 editor protocol: parameter, mixer, fx and transport commands", "[mpc3000][ui]") {
    Harness harness;
    sendUi(harness.plugin, Json{{"type", "UI_READY"}});
    (void)pumpUi(harness.plugin);

    // PARAM_SET flows through EngineHost and comes back as PARAM_CHANGED.
    sendUi(harness.plugin, Json{{"type", "PARAM_SET"}, {"id", "fx.delay.mix"}, {"value", 0.42}});
    harness.render(64);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    {
        const auto events = pumpUi(harness.plugin);
        const Json* changed = findEvent(events, "PARAM_CHANGED");
        REQUIRE(changed != nullptr);
        CHECK((*changed)["id"] == "fx.delay.mix");
        CHECK((*changed)["value"].get<double>() == Approx(0.42).margin(1.0e-4));
        CHECK(harness.plugin.engine().params().getNormalized("fx.delay.mix") ==
              Approx(0.42).margin(1.0e-4));
    }

    // A curated host parameter stays mirrored for host automation/state.
    sendUi(harness.plugin, Json{{"type", "PARAM_SET"}, {"id", "master.gain"}, {"value", 0.75}});
    harness.render(64);
    CHECK(harness.plugin.params().normalise(0, harness.plugin.paramValue(0)) ==
          Approx(0.75).margin(1.0e-3));

    // Mixer patch updates the engine and replies with a snapshot.
    sendUi(harness.plugin, Json{{"type", "MIXER_SET_CHANNEL"},
                                {"channelId", "ch-2"},
                                {"patch", Json{{"gainDb", -6.5}, {"pan", 25.0}, {"mute", true}}}});
    {
        const auto events = pumpUi(harness.plugin);
        const Json* snapshot = findEvent(events, "SNAPSHOT");
        REQUIRE(snapshot != nullptr);
        const Json& channel = (*snapshot)["mixer"]["channels"][1];
        CHECK(channel["gainDb"].get<double>() == Approx(-6.5).margin(1.0e-4));
        CHECK(channel["pan"].get<double>() == Approx(25.0).margin(1.0e-3));
        CHECK(channel["mute"] == true);
    }

    // FX chain set and verify in the snapshot.
    sendUi(harness.plugin, Json{{"type", "FX_CHAIN_SET"},
                                {"bus", "master"},
                                {"slots", Json::array({Json{{"type", "comp"}, {"bypass", false}}})}});
    {
        const auto chain = harness.plugin.engine().fxChainForBus(0);
        REQUIRE(chain.size() == 1);
        CHECK(chain[0].type == "comp");
    }

    // Transport play drains on the audio thread, then the tick reports it.
    sendUi(harness.plugin, Json{{"type", "TRANSPORT"}, {"command", "play"}});
    harness.render(64);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    {
        const auto events = pumpUi(harness.plugin);
        const Json* transport = findEvent(events, "TRANSPORT_STATE");
        REQUIRE(transport != nullptr);
        CHECK((*transport)["state"]["playing"] == true);
        CHECK(harness.plugin.engine().transport().playing == true);
    }

    // Sequencer loop edit replies with a snapshot of the new state.
    sendUi(harness.plugin, Json{{"type", "SEQUENCER_SET_LOOP"},
                                {"enabled", true},
                                {"startBeat", 4.0},
                                {"endBeat", 12.0}});
    {
        const auto events = pumpUi(harness.plugin);
        const Json* snapshot = findEvent(events, "SNAPSHOT");
        REQUIRE(snapshot != nullptr);
        CHECK((*snapshot)["transport"]["loopEnabled"] == true);
        CHECK((*snapshot)["transport"]["loopStartBeat"].get<double>() == Approx(4.0));
        CHECK((*snapshot)["transport"]["loopEndBeat"].get<double>() == Approx(12.0));
    }

    // Project save emits a usable payload; load echoes PROJECT_LOADED + SNAPSHOT.
    sendUi(harness.plugin, Json{{"type", "PROJECT_SAVE"}});
    std::string projectPayload;
    {
        const auto events = pumpUi(harness.plugin);
        const Json* saved = findEvent(events, "PROJECT_SNAPSHOT");
        REQUIRE(saved != nullptr);
        projectPayload = (*saved)["payload"].get<std::string>();
        REQUIRE_FALSE(projectPayload.empty());
    }
    sendUi(harness.plugin, Json{{"type", "PROJECT_LOAD"}, {"payload", projectPayload}});
    {
        const auto events = pumpUi(harness.plugin);
        const Json* loaded = findEvent(events, "PROJECT_LOADED");
        REQUIRE(loaded != nullptr);
        CHECK((*loaded)["ok"] == true);
        CHECK(findEvent(events, "SNAPSHOT") != nullptr);
    }
}

TEST_CASE("MPC 3000 editor protocol: pad triggers, peaks and errors", "[mpc3000][ui]") {
    Harness harness;
    loadPadSample(harness.plugin, 0);

    sendUi(harness.plugin, Json{{"type", "UI_READY"}});
    std::string sampleId;
    {
        const auto events = pumpUi(harness.plugin);
        const Json* snapshot = findEvent(events, "SNAPSHOT");
        REQUIRE(snapshot != nullptr);
        REQUIRE_FALSE((*snapshot)["sample"].is_null());
        sampleId = (*snapshot)["sample"]["id"].get<std::string>();
        CHECK((*snapshot)["pads"][0]["sliceIndex"].is_number());
    }

    // PAD_TRIGGER goes through the EngineHost command queue.
    sendUi(harness.plugin, Json{{"type", "PAD_TRIGGER"}, {"pad", 0}, {"velocity", 127}});
    harness.render(64);
    CHECK(harness.plugin.engine().padState(0).active);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    {
        const auto events = pumpUi(harness.plugin);
        bool padActive = false;
        for (const auto& event : events) {
            if (event.value("type", "") == "PAD_STATE" && event.value("pad", -1) == 0 &&
                event.value("active", false)) {
                padActive = true;
            }
        }
        CHECK(padActive);
    }
    sendUi(harness.plugin, Json{{"type", "PAD_RELEASE"}, {"pad", 0}});
    harness.render(64);

    // Peaks request returns the MPKP binary payload, base64 encoded.
    sendUi(harness.plugin, Json{{"type", "PEAKS_REQUEST"},
                                {"sampleId", sampleId},
                                {"level", 0},
                                {"buckets", 64}});
    {
        const auto events = pumpUi(harness.plugin);
        const Json* peaks = findEvent(events, "PEAKS_DATA");
        REQUIRE(peaks != nullptr);
        const std::string data = (*peaks)["data"].get<std::string>();
        REQUIRE_FALSE(data.empty());
        CHECK(decodePeakMagic(data) == "MPK");
    }

    // Unknown parameters are ignored; malformed/invalid messages do not throw.
    sendUi(harness.plugin, Json{{"type", "PARAM_SET"}, {"id", "no.such.param"}, {"value", 1.0}});
    REQUIRE(harness.plugin.uiHandleRawMessage("{not json"));
    const auto ignored = pumpUi(harness.plugin);
    CHECK(findEvent(ignored, "ERROR") == nullptr);

    // Preview range / stop and zero-crossing round-trip.
    sendUi(harness.plugin, Json{{"type", "PREVIEW_RANGE"}, {"startFrame", 0}, {"endFrame", 1000}});
    sendUi(harness.plugin, Json{{"type", "PREVIEW_STOP"}});
    sendUi(harness.plugin, Json{{"type", "FIND_ZERO_CROSSING"}, {"frame", 1000}, {"radius", 64}, {"target", "start"}});
    {
        const auto events = pumpUi(harness.plugin);
        const Json* crossing = findEvent(events, "ZERO_CROSSING_RESULT");
        REQUIRE(crossing != nullptr);
        CHECK((*crossing)["target"] == "start");
        CHECK((*crossing)["snappedFrame"].is_number());
    }
}
