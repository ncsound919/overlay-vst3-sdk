// 808 Designer OPK port tests.
//
//  * the original suite from
//    808-Designer/source/808-designer/tests/808DesignerTests.cpp re-expressed
//    on opk::Plugin (note render, trigger, sustain, state round-trip,
//    allocation-free process, parameter sweep finiteness);
//  * OPK contract cases: parameter registry, determinism, block-size
//    invariance, extremes, mono hosts, meters, scope, programs, randomize,
//    sample layer and a versioned-state round-trip.

#include <algorithm>
#include <array>
#include <atomic>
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

#include <catch2/catch_test_macros.hpp>

#include "Designer808Dsp.h"
#include "Designer808Plugin.h"

namespace {

using Plugin = opk::plugins::Designer808Plugin;
using designer808::EngineParams;

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;

// ---------------------------------------------------------------- events --

struct TimedEvent {
    int frame = 0;
    opk::Event event;
};

opk::Event noteOn(int offset, int note, float velocity = 0.9f) {
    opk::Event event;
    event.type = opk::EventType::NoteOn;
    event.sampleOffset = offset;
    event.note = static_cast<std::int16_t>(note);
    event.value = velocity;
    return event;
}

opk::Event noteOff(int offset, int note) {
    opk::Event event;
    event.type = opk::EventType::NoteOff;
    event.sampleOffset = offset;
    event.note = static_cast<std::int16_t>(note);
    return event;
}

opk::Event paramEvent(int offset, int param, float normalised) {
    opk::Event event;
    event.type = opk::EventType::ParamValue;
    event.sampleOffset = offset;
    event.param = param;
    event.value = normalised;
    return event;
}

// ---------------------------------------------------------------- render --

struct Render {
    std::vector<float> l;
    std::vector<float> r;

    float peak() const {
        float p = 0.0f;
        for (std::size_t i = 0; i < l.size(); ++i) p = std::max(p, std::fabs(l[i]));
        return p;
    }
    bool finite() const {
        for (std::size_t i = 0; i < l.size(); ++i) {
            if (!std::isfinite(l[i]) || !std::isfinite(r[i])) return false;
        }
        return true;
    }
    double energy() const {
        double sum = 0.0;
        for (std::size_t i = 0; i < l.size(); ++i) sum += static_cast<double>(l[i]) * l[i];
        return sum;
    }
};

void prepare(Plugin& plugin) { plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize}); }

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
        context.maxBlockSize = kBlockSize;
        context.samplePosition = done;

        plugin.process(context, opk::AudioBlock{channelData, channels, n}, list.view());
        done += n;
    }
    return out;
}

// ------------------------------------------------------------ test helpers --

std::vector<std::uint8_t> makeWav(int frames, int channels, int sampleRate,
                                 double frequency = 110.0) {
    const int bits = 16;
    const int bytesPerSample = bits / 8;
    const int dataBytes = frames * channels * bytesPerSample;
    std::vector<std::uint8_t> wav(44 + static_cast<std::size_t>(dataBytes), 0);
    auto put32 = [&](std::size_t at, std::uint32_t v) {
        wav[at] = static_cast<std::uint8_t>(v);
        wav[at + 1] = static_cast<std::uint8_t>(v >> 8);
        wav[at + 2] = static_cast<std::uint8_t>(v >> 16);
        wav[at + 3] = static_cast<std::uint8_t>(v >> 24);
    };
    auto put16 = [&](std::size_t at, std::uint16_t v) {
        wav[at] = static_cast<std::uint8_t>(v);
        wav[at + 1] = static_cast<std::uint8_t>(v >> 8);
    };
    std::memcpy(wav.data(), "RIFF", 4);
    put32(4, static_cast<std::uint32_t>(36 + dataBytes));
    std::memcpy(wav.data() + 8, "WAVE", 4);
    std::memcpy(wav.data() + 12, "fmt ", 4);
    put32(16, 16);
    put16(20, 1); // PCM
    put16(22, static_cast<std::uint16_t>(channels));
    put32(24, static_cast<std::uint32_t>(sampleRate));
    put32(28, static_cast<std::uint32_t>(sampleRate * channels * bytesPerSample));
    put16(32, static_cast<std::uint16_t>(channels * bytesPerSample));
    put16(34, static_cast<std::uint16_t>(bits));
    std::memcpy(wav.data() + 36, "data", 4);
    put32(40, static_cast<std::uint32_t>(dataBytes));
    for (int i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / sampleRate;
        const auto value = static_cast<std::int16_t>(
            std::sin(2.0 * 3.14159265358979 * frequency * t) * 12000.0);
        for (int channel = 0; channel < channels; ++channel) {
            put16(44 + static_cast<std::size_t>((i * channels + channel) * bytesPerSample),
                  static_cast<std::uint16_t>(value));
        }
    }
    return wav;
}

std::string tempWavPath(const char* name) {
    const auto dir = std::filesystem::temp_directory_path();
    return (dir / name).string();
}

void writeFile(const std::string& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

} // namespace

// Global allocation counter: enabled only around process() calls, so Catch2's
// own allocations are not counted.
namespace {
std::atomic<bool> gCountAllocations{false};
std::atomic<long long> gAllocationCount{0};
} // namespace

void* operator new(std::size_t size) {
    if (gCountAllocations.load(std::memory_order_relaxed)) ++gAllocationCount;
    void* pointer = std::malloc(size == 0 ? 1 : size);
    if (pointer == nullptr) throw std::bad_alloc();
    return pointer;
}
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
void* operator new[](std::size_t size) { return operator new(size); }
void operator delete[](void* pointer) noexcept { std::free(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { std::free(pointer); }

// =========================================================== original suite =

TEST_CASE("808 Designer: note-on renders finite audible audio", "[808][original]") {
    Plugin plugin;
    prepare(plugin);
    REQUIRE(plugin.info().isInstrument);

    const Render out = render(plugin, 512, {{0, noteOn(0, 36, 0.9f)}});
    CHECK(out.finite());
    CHECK(out.peak() > 0.001f);
    CHECK(plugin.engine().activeVoices() > 0);
}

TEST_CASE("808 Designer: sustain stays finite", "[808][original]") {
    Plugin plugin;
    prepare(plugin);
    render(plugin, kBlockSize, {{0, noteOn(0, 36, 0.9f)}});
    for (int block = 0; block < 16; ++block) {
        const Render out = render(plugin, kBlockSize);
        CHECK(out.finite());
    }
}

TEST_CASE("808 Designer: triggerPad starts a voice", "[808][original]") {
    Plugin plugin;
    prepare(plugin);
    plugin.triggerNoteOn(36, 0.9f);
    const Render out = render(plugin, 512);
    CHECK(plugin.engine().activeVoices() > 0);
    CHECK(out.finite());
}

TEST_CASE("808 Designer: state round-trip returns the parameter", "[808][original]") {
    Plugin plugin;
    prepare(plugin);
    std::vector<std::byte> bytes(64 * 1024);
    opk::StateWriter writer(bytes);
    plugin.saveState(writer);
    REQUIRE(writer.finalize());

    const float saved = plugin.paramValue(Plugin::kDecay);
    plugin.paramChanged(Plugin::kDecay, saved > 1.0f ? 0.1f : 9.0f);
    CHECK(std::fabs(plugin.paramValue(Plugin::kDecay) - saved) > 1.0e-3f);

    opk::StateReader reader(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(plugin.loadState(reader));
    CHECK(std::fabs(plugin.paramValue(Plugin::kDecay) - saved) < 1.0e-6f);
}

TEST_CASE("808 Designer: no parameter endpoint produces non-finite output",
          "[808][original]") {
    const float values[] = {0.0f, 0.5f, 1.0f};
    int offenders = 0, tested = 0;
    for (int param = 0; param < Plugin::kNumParams; ++param) {
        for (const float normalised : values) {
            Plugin plugin;
            prepare(plugin);
            const float plain = plugin.params().denormalise(param, normalised);
            plugin.paramChanged(param, plain);
            ++tested;

            const Render out = render(plugin, 8 * kBlockSize, {{0, noteOn(0, 36, 0.9f)}});
            if (!out.finite()) {
                ++offenders;
                std::printf("  FAIL: param '%s' at %.2f\n",
                            std::string(plugin.params().info(param).id).c_str(), normalised);
            }
        }
    }
    CHECK(tested == Plugin::kNumParams * 3);
    CHECK(offenders == 0);
}

TEST_CASE("808 Designer: process() is allocation-free", "[808][original]") {
    Plugin plugin;
    prepare(plugin);
    plugin.triggerNoteOn(38, 0.9f);

    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    float* channels[2] = {left.data(), right.data()};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlockSize;
    const opk::AudioBlock audio{channels, 2, kBlockSize};

    // Warm up one-time lazy state, then measure steady state.
    for (int warm = 0; warm < 32; ++warm) plugin.process(context, audio, {});

    gAllocationCount.store(0);
    gCountAllocations.store(true);
    for (int block = 0; block < 400; ++block) plugin.process(context, audio, {});
    gCountAllocations.store(false);
    CHECK(gAllocationCount.load() == 0);
}

// ============================================================ OPK contract =

TEST_CASE("808 Designer: parameter registry matches the schema", "[808][params]") {
    Plugin plugin;
    REQUIRE(plugin.params().size() == Plugin::kNumParams);
    REQUIRE(Plugin::kNumParams == 62);

    for (int i = 0; i < Plugin::kNumParams; ++i) {
        const opk::ParamInfo& info = plugin.params().info(i);
        CHECK(!info.id.empty());
        CHECK((info.min < info.max || info.kind == synth_foundation::ParamKind::Bool));
        CHECK(info.defaultValue >= info.min);
        CHECK(info.defaultValue <= info.max);
        for (const char c : info.id)
            CHECK(((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'));
    }

    CHECK(plugin.params().find("cutoff") == Plugin::kCutoff);
    CHECK(plugin.params().find("sub.wave") == Plugin::kSubWave);
    CHECK(plugin.params().find("cube.bend") == Plugin::kCubeBend);
    CHECK(plugin.params().find("not.a.param") == opk::kInvalidParam);

    const opk::ParamInfo& cutoff = plugin.params().info(Plugin::kCutoff);
    CHECK(cutoff.min == 40.0f);
    CHECK(cutoff.max == 18000.0f);
    CHECK(cutoff.defaultValue == 9000.0f);

    const opk::ParamInfo& wave = plugin.params().info(Plugin::kSubWave);
    CHECK(wave.kind == synth_foundation::ParamKind::Choice);
    CHECK(wave.max == 3.0f);
    CHECK(wave.defaultValue == 2.0f);

    const opk::ParamInfo& sampleOn = plugin.params().info(Plugin::kSampleOn);
    CHECK(sampleOn.kind == synth_foundation::ParamKind::Bool);
}

TEST_CASE("808 Designer: paramChanged clamps and rounds discrete values", "[808][params]") {
    Plugin plugin;
    plugin.paramChanged(Plugin::kCutoff, 1.0e9f);
    CHECK(plugin.paramValue(Plugin::kCutoff) == 18000.0f);
    plugin.paramChanged(Plugin::kCutoff, -50.0f);
    CHECK(plugin.paramValue(Plugin::kCutoff) == 40.0f);
    plugin.paramChanged(Plugin::kCutoff, std::numeric_limits<float>::quiet_NaN());
    CHECK(plugin.paramValue(Plugin::kCutoff) == 40.0f);

    plugin.paramChanged(Plugin::kSubWave, 2.7f);
    CHECK(plugin.paramValue(Plugin::kSubWave) == 3.0f);
    plugin.paramChanged(Plugin::kSampleOn, 0.4f);
    CHECK(plugin.paramValue(Plugin::kSampleOn) == 0.0f);
    plugin.paramChanged(Plugin::kSampleOn, 0.6f);
    CHECK(plugin.paramValue(Plugin::kSampleOn) == 1.0f);
}

TEST_CASE("808 Designer: determinism - identical runs are bit-identical", "[808][determinism]") {
    auto run = [] {
        Plugin plugin;
        prepare(plugin);
        plugin.paramChanged(Plugin::kNoise, 40.0f);
        plugin.paramChanged(Plugin::kSatDrive, 55.0f);
        plugin.paramChanged(Plugin::kCompOn, 1.0f);
        return render(plugin, 4096, {{0, noteOn(0, 36, 0.9f)},
                                    {512, noteOn(512, 43, 0.7f)},
                                    {1024, noteOff(1024, 36)}});
    };
    const Render a = run();
    const Render b = run();
    REQUIRE(a.l.size() == b.l.size());
    for (std::size_t i = 0; i < a.l.size(); ++i) {
        REQUIRE(a.l[i] == b.l[i]);
        REQUIRE(a.r[i] == b.r[i]);
    }
}

TEST_CASE("808 Designer: block-size invariance", "[808][determinism]") {
    Plugin whole;
    prepare(whole);
    const Render a = render(whole, 2048, {{0, noteOn(0, 36, 0.9f)}, {700, noteOn(700, 43, 0.6f)}},
                           2, 2048);

    for (const int blockSize : {16, 64, 256, 512}) {
        Plugin chunked;
        prepare(chunked);
        const Render b = render(chunked, 2048,
                                {{0, noteOn(0, 36, 0.9f)}, {700, noteOn(700, 43, 0.6f)}}, 2,
                                blockSize);
        for (std::size_t i = 0; i < a.l.size(); ++i) {
            REQUIRE(a.l[i] == b.l[i]);
            REQUIRE(a.r[i] == b.r[i]);
        }
    }
}

TEST_CASE("808 Designer: extremes stay finite and clipped", "[808][extremes]") {
    for (const float normalised : {0.0f, 1.0f}) {
        Plugin plugin;
        prepare(plugin);
        for (int i = 0; i < Plugin::kNumParams; ++i) {
            plugin.paramChanged(i, plugin.params().denormalise(i, normalised));
        }
        plugin.paramChanged(Plugin::kSampleOn, 0.0f);
        const Render out = render(plugin, 4096, {{0, noteOn(0, 36, 1.0f)}});
        CHECK(out.finite());
        // clip.ceiling caps the output at 1.0 (0 dB) in the worst case.
        CHECK(out.peak() <= 1.0001f);
    }
}

TEST_CASE("808 Designer: silence in is silence out", "[808][extremes]") {
    Plugin plugin;
    prepare(plugin);
    const Render out = render(plugin, 1024);
    CHECK(out.finite());
    CHECK(out.peak() == 0.0f);
}

TEST_CASE("808 Designer: mono host output", "[808][mono]") {
    Plugin plugin;
    prepare(plugin);
    const Render out = render(plugin, 1024, {{0, noteOn(0, 36, 0.9f)}}, 1);
    CHECK(out.finite());
    CHECK(out.peak() > 0.001f);
}

TEST_CASE("808 Designer: meters and scope publish", "[808][meters]") {
    Plugin plugin;
    prepare(plugin);
    const Render out = render(plugin, 1024, {{0, noteOn(0, 36, 0.9f)}});
    CHECK(out.peak() > 0.001f);

    const opk::MeterIndex outL = plugin.meters().find("out.l");
    REQUIRE(outL != opk::kInvalidMeter);
    CHECK(plugin.meters().value(outL) > -60.0f);
    const opk::MeterIndex voices = plugin.meters().find("voices");
    REQUIRE(voices != opk::kInvalidMeter);
    CHECK(plugin.meters().value(voices) >= 1.0f);

    std::array<float, 512> frames{};
    const int count = plugin.scope()->read(frames.data(), 256);
    CHECK(count > 0);
    float peak = 0.0f;
    for (int i = 0; i < count * 2; ++i) peak = std::max(peak, std::fabs(frames[static_cast<std::size_t>(i)]));
    CHECK(peak > 0.0f);
}

TEST_CASE("808 Designer: polyphony is capped at eight voices", "[808][voice]") {
    Plugin plugin;
    prepare(plugin);
    std::vector<TimedEvent> events;
    for (int note = 36; note < 46; ++note) events.push_back({0, noteOn(0, note, 0.8f)});
    render(plugin, 1024, events);
    CHECK(plugin.engine().activeVoices() <= designer808::kMaxVoices);
    CHECK(plugin.engine().activeVoices() >= 1);
}

TEST_CASE("808 Designer: note-off shortens the tail", "[808][voice]") {
    auto energyAfter = [](bool release) {
        Plugin plugin;
        prepare(plugin);
        std::vector<TimedEvent> events = {{0, noteOn(0, 36, 0.9f)}};
        if (release) events.push_back({2400, noteOff(2400, 36)});
        const Render out = render(plugin, 9600, events);
        double tail = 0.0;
        for (std::size_t i = 4800; i < out.l.size(); ++i) tail += std::abs(out.l[i]);
        return tail;
    };
    CHECK(energyAfter(true) < energyAfter(false));
}

// ================================================================== state ==

TEST_CASE("808 Designer: state round-trip for every parameter", "[808][state]") {
    Plugin plugin;
    prepare(plugin);
    for (int i = 0; i < Plugin::kNumParams; ++i) {
        // A distinct in-range value per parameter (normalised 0.37).
        plugin.paramChanged(i, plugin.params().denormalise(i, 0.37f));
    }
    std::vector<float> expected;
    for (int i = 0; i < Plugin::kNumParams; ++i) expected.push_back(plugin.paramValue(i));

    std::vector<std::byte> bytes(64 * 1024);
    opk::StateWriter writer(bytes);
    plugin.saveState(writer);
    REQUIRE(writer.finalize());

    for (int i = 0; i < Plugin::kNumParams; ++i)
        plugin.paramChanged(i, plugin.params().info(i).defaultValue);

    opk::StateReader reader(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(plugin.loadState(reader));
    for (int i = 0; i < Plugin::kNumParams; ++i) {
        CHECK(plugin.paramValue(i) == expected[static_cast<std::size_t>(i)]);
    }
}

TEST_CASE("808 Designer: state survives a bad magic and unknown ids", "[808][state]") {
    Plugin plugin;
    prepare(plugin);

    SECTION("bad magic is rejected") {
        std::vector<std::byte> bytes(1024);
        opk::StateWriter writer(bytes);
        writer.writeU32(0xDEADBEEFu);
        writer.writeU32(0u);
        REQUIRE(writer.finalize());
        opk::StateReader reader(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
        REQUIRE(reader.ok());
        CHECK_FALSE(plugin.loadState(reader));
    }

    SECTION("unknown parameter ids are ignored") {
        std::vector<std::byte> bytes(1024);
        opk::StateWriter writer(bytes);
        writer.writeU32(Plugin::kStateMagic);
        writer.writeU32(1u);
        writer.writeU64(opk::stableParamId("not.a.param"));
        writer.writeF32(0.5f);
        writer.writeString("");
        REQUIRE(writer.finalize());
        opk::StateReader reader(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
        REQUIRE(reader.ok());
        CHECK(plugin.loadState(reader));
        CHECK(plugin.paramValue(Plugin::kDecay) == plugin.params().info(Plugin::kDecay).defaultValue);
    }
}

TEST_CASE("808 Designer: state round-trips the loaded sample path", "[808][state][sample]") {
    const std::string path = tempWavPath("opk-808-state.wav");
    writeFile(path, makeWav(256, 2, 44100));

    Plugin plugin;
    prepare(plugin);
    plugin.uiAction("loadSample", path);
    REQUIRE(plugin.sampleSlot().hasSample());
    CHECK(plugin.paramValue(Plugin::kSampleOn) == 1.0f);

    std::vector<std::byte> bytes(64 * 1024);
    opk::StateWriter writer(bytes);
    plugin.saveState(writer);
    REQUIRE(writer.finalize());

    plugin.uiAction("clearSample", "");
    REQUIRE_FALSE(plugin.sampleSlot().hasSample());

    opk::StateReader reader(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(plugin.loadState(reader));
    CHECK(plugin.sampleSlot().hasSample());
    CHECK(plugin.paramValue(Plugin::kSampleOn) == 1.0f);

    std::filesystem::remove(path);
}

// ================================================================ sample ==

TEST_CASE("808 Designer: sample layer renders and follows its switches", "[808][sample]") {
    const auto wav = makeWav(2048, 2, 48000);
    Plugin plugin;
    prepare(plugin);

    std::string error;
    REQUIRE(plugin.loadSampleFromMemory(wav.data(), wav.size(), "test.wav", error));
    REQUIRE(plugin.sampleSlot().hasSample());

    plugin.paramChanged(Plugin::kSampleOn, 0.0f);
    const Render dry = render(plugin, 2048, {{0, noteOn(0, 36, 0.9f)}});

    plugin.paramChanged(Plugin::kSampleOn, 1.0f);
    plugin.paramChanged(Plugin::kSampleLevel, 1.0f);
    const Render wet = render(plugin, 2048, {{0, noteOn(0, 36, 0.9f)}});

    CHECK(wet.finite());
    CHECK(wet.peak() > dry.peak());
}

TEST_CASE("808 Designer: rejects corrupt sample data", "[808][sample]") {
    Plugin plugin;
    prepare(plugin);
    const std::vector<std::uint8_t> garbage(128, 0x5A);
    std::string error;
    CHECK_FALSE(plugin.loadSampleFromMemory(garbage.data(), garbage.size(), "bad.wav", error));
    CHECK_FALSE(error.empty());
    CHECK_FALSE(plugin.sampleSlot().hasSample());
}

// =============================================================== programs ==

TEST_CASE("808 Designer: factory programs recall", "[808][programs]") {
    Plugin plugin;
    prepare(plugin);
    REQUIRE(plugin.numPrograms() == 18);
    CHECK(std::string(plugin.programName(0)) == "Classic 808");
    CHECK(std::string(plugin.programName(2)) == "Trap Boom");
    CHECK(plugin.programName(-1) == nullptr);
    CHECK(plugin.programName(18) == nullptr);

    plugin.setProgram(2); // Trap Boom: punch 55, sat.type 2, cutoff 9500
    CHECK(plugin.currentProgram() == 2);
    CHECK(plugin.paramValue(Plugin::kPunch) == 55.0f);
    CHECK(plugin.paramValue(Plugin::kSatType) == 2.0f);
    CHECK(plugin.paramValue(Plugin::kCutoff) == 9500.0f);
    CHECK(plugin.paramValue(Plugin::kTune) == -2.0f);

    plugin.setProgram(0); // recall resets untouched parameters to defaults
    CHECK(plugin.paramValue(Plugin::kPunch) == 30.0f);
    CHECK(plugin.paramValue(Plugin::kCutoff) == 8000.0f);
}

// ============================================================== randomize ==

TEST_CASE("808 Designer: randomize stays in range and is deterministic", "[808][randomize]") {
    auto firstRandomize = [] {
        Plugin plugin;
        prepare(plugin);
        plugin.uiAction("randomize", "");
        std::vector<float> values;
        for (int i = 0; i < Plugin::kNumParams; ++i) values.push_back(plugin.paramValue(i));
        return values;
    };
    const std::vector<float> a = firstRandomize();
    const std::vector<float> b = firstRandomize();
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) CHECK(a[i] == b[i]);

    Plugin plugin;
    prepare(plugin);
    plugin.uiAction("randomize", "");
    for (int i = 0; i < Plugin::kNumParams; ++i) {
        const opk::ParamInfo& info = plugin.params().info(i);
        CHECK(plugin.paramValue(i) >= info.min);
        CHECK(plugin.paramValue(i) <= info.max);
    }
    // The second call draws a different patch from the same seeded stream.
    const float before = plugin.paramValue(Plugin::kTune);
    plugin.uiAction("randomize", "");
    CHECK(plugin.paramValue(Plugin::kTune) != before);
}

// =================================================================== DSP ==

TEST_CASE("808 Designer: engine renders a single note deterministically", "[808][dsp]") {
    auto renderOnce = [] {
        designer808::Drum808Engine engine;
        engine.prepare(kSampleRate);
        EngineParams params;
        engine.beginBlock(params);
        engine.noteOn(36, 0.9, params);
        std::vector<float> left(1024), right(1024);
        designer808::SampleView none;
        for (int i = 0; i < 1024; ++i) engine.renderSample(params, &none, left[static_cast<std::size_t>(i)], right[static_cast<std::size_t>(i)]);
        return left;
    };
    const std::vector<float> a = renderOnce();
    const std::vector<float> b = renderOnce();
    float peak = 0.0f;
    for (std::size_t i = 0; i < a.size(); ++i) {
        REQUIRE(a[i] == b[i]);
        peak = std::max(peak, std::fabs(a[i]));
    }
    CHECK(peak > 0.001f);
}

TEST_CASE("808 Designer: engine survives hostile parameter combinations", "[808][dsp]") {
    Plugin plugin;
    prepare(plugin);
    // Extreme but valid settings for every continuous control.
    const std::pair<int, float> settings[] = {
        {Plugin::kCutoff, 40.0f},      {Plugin::kResonance, 100.0f},
        {Plugin::kFilterEnv, 100.0f},  {Plugin::kFilterDrive, 100.0f},
        {Plugin::kPitchDecay, 5.0f},   {Plugin::kAttack, 0.1f},
        {Plugin::kDecay, 0.05f},       {Plugin::kSatDrive, 100.0f},
        {Plugin::kCompAttack, 1.0f},   {Plugin::kCompRelease, 20.0f},
        {Plugin::kEqLow, 12.0f},       {Plugin::kEqMid, -12.0f},
        {Plugin::kEqHigh, 12.0f},      {Plugin::kWidth, 200.0f},
        {Plugin::kMonoBelow, 300.0f},  {Plugin::kOutGain, 12.0f},
        {Plugin::kClipCeiling, 0.0f},  {Plugin::kNoise, 100.0f}};
    for (const auto& [param, value] : settings) plugin.paramChanged(param, value);
    plugin.paramChanged(Plugin::kSatOn, 1.0f);
    plugin.paramChanged(Plugin::kSatMulti, 1.0f);
    plugin.paramChanged(Plugin::kCompOn, 1.0f);
    plugin.paramChanged(Plugin::kCompMulti, 1.0f);

    const Render out = render(plugin, 4096, {{0, noteOn(0, 36, 1.0f)}, {100, noteOn(100, 127, 1.0f)}});
    CHECK(out.finite());
}
