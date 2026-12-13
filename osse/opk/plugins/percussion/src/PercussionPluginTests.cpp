// Percussion OPK port tests.
//
//  * the original headless suite from
//    `Percussion/source/PERCUSSION VST/tests/PercussionTests.cpp` re-expressed
//    in Catch2 (note render, all-notes-off, state round-trip, mute groups,
//    note repeat, 16 Levels, round robin / velocity layers, pad sends, host
//    clock, delay/reverb returns, arp, allocation-free process);
//  * the OPK plugin contract: parameter registry, pad map, meters, scope,
//    response curve, programs, determinism, extremes, mono hosts, oversized
//    blocks, sample rates and state validation.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "PercussionPlugin.h"
#include "percussion/PercussionEngine.h"

namespace {

using Plugin = opk::plugins::PercussionPlugin;
namespace pc = opk::plugins::percussion;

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

void prepare(Plugin& plugin) { plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize}); }

Render render(Plugin& plugin, int frames, std::vector<TimedEvent> events = {},
              int channels = 2, bool playing = false, double bpm = 120.0,
              int blockSize = kBlockSize) {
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
        context.transport.playing = playing;
        context.transport.bpm = bpm;
        context.transport.ppqPosition = static_cast<double>(done) / kSampleRate * bpm / 60.0;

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

bool anyAudible(const Render& r, float threshold = 1.0e-4f) {
    return peakOf(r) > threshold;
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

} // namespace

// ------------------------------------------------------------- the contract --

TEST_CASE("parameter registry", "[contract]") {
    Plugin plugin;
    REQUIRE(plugin.params().size() == Plugin::kNumParams);

    static constexpr const char* kExpected[] = {
        "tune",       "decay",      "tone",       "snap",        "drive",
        "level",      "wave",       "pitchdrop",  "pitchdecay",  "submix",
        "cutoff",     "resonance",  "glide",      "glidetime",   "bpm",
        "noterepeat", "repeatrate", "levels",     "levelsbase",  "roundrobin",
        "velocitylayers", "delaytime", "delayfb", "delayreturn", "reverbreturn",
        "arpmode",    "arprate",    "clocksync",  "uni_mix",     "uni_oversample",
        "uni_autogain"};
    REQUIRE(Plugin::kNumParams == static_cast<int>(std::size(kExpected)));
    for (int i = 0; i < Plugin::kNumParams; ++i) {
        INFO("param " << i);
        CHECK(plugin.params().info(i).id == kExpected[i]);
        CHECK(plugin.params().find(kExpected[i]) == i);
        CHECK(plugin.params().stableId(i) == opk::stableParamId(kExpected[i]));
        CHECK(plugin.paramValue(i) == Catch::Approx(plugin.params().info(i).defaultValue));
    }

    // Stable IDs are unique.
    for (int i = 0; i < Plugin::kNumParams; ++i)
        for (int j = i + 1; j < Plugin::kNumParams; ++j)
            CHECK(plugin.params().stableId(i) != plugin.params().stableId(j));

    // Original ranges and defaults.
    CHECK(plugin.params().info(Plugin::kTune).min == -24.0f);
    CHECK(plugin.params().info(Plugin::kTune).max == 24.0f);
    CHECK(plugin.params().info(Plugin::kDecay).min == 0.1f);
    CHECK(plugin.params().info(Plugin::kDecay).max == 4.0f);
    CHECK(plugin.params().info(Plugin::kWave).max == 3.0f);
    CHECK(plugin.params().info(Plugin::kWave).defaultValue == 2.0f);
    CHECK(plugin.params().info(Plugin::kLevelsBase).min == 1.0f);
    CHECK(plugin.params().info(Plugin::kLevelsBase).max == 24.0f);
    CHECK(plugin.params().info(Plugin::kRoundRobin).max == 8.0f);
    CHECK(plugin.params().info(Plugin::kVelocityLayers).max == 3.0f);
    CHECK(plugin.params().info(Plugin::kCutoff).min == 200.0f);
    CHECK(plugin.params().info(Plugin::kCutoff).max == 20000.0f);
    CHECK(plugin.params().info(Plugin::kDelayTime).min == 0.01f);
    CHECK(plugin.params().info(Plugin::kDelayTime).max == 2.0f);

    // 27 meters: output pair, voice count and the 24 pad activity meters.
    REQUIRE(plugin.meters().size() == 3 + pc::numPads);
    CHECK(plugin.meters().find("out.l") >= 0);
    CHECK(plugin.meters().find("out.r") >= 0);
    CHECK(plugin.meters().find("voices") >= 0);
    for (int pad = 0; pad < pc::numPads; ++pad) {
        char id[8] = {};
        std::snprintf(id, sizeof(id), "pad.%02d", pad + 1);
        CHECK(plugin.meters().find(id) >= 0);
    }
}

TEST_CASE("note renders finite audible audio", "[engine]") {
    Plugin plugin;
    prepare(plugin);

    const Render out = render(plugin, 8 * kBlockSize, {{0, noteOn(0, 36, 0.9f)}});
    CHECK(allFinite(out));
    CHECK(anyAudible(out, 0.01f));
}

TEST_CASE("all notes off clears voices", "[engine]") {
    Plugin plugin;
    prepare(plugin);

    render(plugin, kBlockSize, {{0, noteOn(0, 36, 0.9f)}});
    CHECK(plugin.engine().getActiveVoiceCount() > 0);

    render(plugin, kBlockSize, {{0, midiEvent(0, 0xB0, 123, 0)}});
    CHECK(plugin.engine().getActiveVoiceCount() == 0);
}

TEST_CASE("state round-trip", "[state]") {
    Plugin plugin;
    prepare(plugin);

    plugin.paramChanged(Plugin::kLevel, 0.42f);
    plugin.paramChanged(Plugin::kDecay, 2.5f);
    plugin.paramChanged(Plugin::kCutoff, 3456.0f);
    plugin.paramChanged(Plugin::kWave, 3.0f);
    plugin.paramChanged(Plugin::kLevelsBase, 7.0f);
    plugin.engine().setPadMuteGroup(4, 3);
    plugin.engine().setPadDelaySend(4, 0.6f);
    plugin.engine().setPadReverbSend(4, 0.3f);

    const std::vector<std::byte> state = saveState(plugin);
    CHECK(state.size() > opk::kStateHeaderSize);

    Plugin restored;
    prepare(restored);
    REQUIRE(loadState(restored, state));

    CHECK(restored.paramValue(Plugin::kLevel) == Catch::Approx(0.42f));
    CHECK(restored.paramValue(Plugin::kDecay) == Catch::Approx(2.5f));
    CHECK(restored.paramValue(Plugin::kCutoff) == Catch::Approx(3456.0f));
    CHECK(restored.paramValue(Plugin::kWave) == Catch::Approx(3.0f));
    CHECK(restored.paramValue(Plugin::kLevelsBase) == Catch::Approx(7.0f));
    CHECK(restored.engine().getPadMuteGroup(4) == 3);
    CHECK(restored.engine().getPadDelaySend(4) == Catch::Approx(0.6f));
    CHECK(restored.engine().getPadReverbSend(4) == Catch::Approx(0.3f));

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
            w.writeU32(0x53435250u);
            w.writeU32(2);
            w.writeU32(0);
        });
        CHECK_FALSE(loadState(plugin, bytes));
    }
    // Impossible parameter count.
    {
        const auto bytes = writePayload([](opk::StateWriter& w) {
            w.writeU32(0x53435250u);
            w.writeU32(1);
            w.writeU32(1000);
        });
        CHECK_FALSE(loadState(plugin, bytes));
    }
    // Truncated entry list.
    {
        const auto bytes = writePayload([](opk::StateWriter& w) {
            w.writeU32(0x53435250u);
            w.writeU32(1);
            w.writeU32(2);
            w.writeU64(1234);
            w.writeF32(0.5f);
        });
        CHECK_FALSE(loadState(plugin, bytes));
    }
    // Unknown parameter IDs are ignored, missing ones keep their value.
    {
        Plugin fresh;
        prepare(fresh);
        fresh.paramChanged(Plugin::kLevel, 0.5f);
        const auto bytes = writePayload([](opk::StateWriter& w) {
            w.writeU32(0x53435250u);
            w.writeU32(1);
            w.writeU32(1);
            w.writeU64(opk::stableParamId("not.a.param"));
            w.writeF32(0.9f);
            w.writeU32(0);
        });
        REQUIRE(loadState(fresh, bytes));
        CHECK(fresh.paramValue(Plugin::kLevel) == Catch::Approx(0.5f));
    }
}

TEST_CASE("mute groups cut voices", "[engine]") {
    Plugin plugin;
    prepare(plugin);

    plugin.engine().setPadMuteGroup(0, 5);
    plugin.engine().setPadMuteGroup(3, 5);
    CHECK(plugin.engine().getPadMuteGroup(3) == 5);

    render(plugin, 256, {{0, noteOn(0, 36, 0.9f)}});
    render(plugin, 256, {{0, noteOn(0, 39, 0.9f)}});
    CHECK(plugin.engine().getActiveVoiceCount() == 1);

    plugin.engine().setPadMuteGroup(0, 0);
    plugin.engine().setPadMuteGroup(3, 0);
}

TEST_CASE("note repeat", "[engine]") {
    Plugin plugin;
    prepare(plugin);
    plugin.paramChanged(Plugin::kBpm, 120.0f);
    plugin.paramChanged(Plugin::kRepeatRate, 2.0f); // 1/16
    plugin.paramChanged(Plugin::kNoteRepeat, 1.0f);

    render(plugin, kBlockSize, {{0, noteOn(0, 36, 0.9f)}});
    const int before = plugin.engine().getRepeatCount();
    for (int b = 0; b < 93; ++b) render(plugin, kBlockSize);
    const int repeats = plugin.engine().getRepeatCount() - before;
    INFO("note repeats in ~1 s: " << repeats);
    CHECK(repeats >= 6);
    CHECK(repeats <= 10);

    render(plugin, kBlockSize, {{0, noteOff(0, 36)}});
    const int afterRelease = plugin.engine().getRepeatCount();
    for (int b = 0; b < 40; ++b) render(plugin, kBlockSize);
    CHECK(plugin.engine().getRepeatCount() == afterRelease);
}

TEST_CASE("16 levels", "[engine]") {
    Plugin plugin;
    prepare(plugin);

    CHECK(pc::Engine::sixteenLevelValue(0) == Catch::Approx(0.0f));
    CHECK(pc::Engine::sixteenLevelValue(15) == Catch::Approx(1.0f));

    plugin.engine().setPerformanceSettings(1, 0, 1, 1); // tune mode, base pad 0
    plugin.engine().triggerPad(15, 0.9f);
    CHECK(plugin.engine().getLastTuneAdd() == Catch::Approx(12.0f).margin(1e-4));
    plugin.engine().triggerPad(0, 0.9f);
    CHECK(plugin.engine().getLastTuneAdd() == Catch::Approx(-12.0f).margin(1e-4));

    plugin.engine().setPerformanceSettings(0, 0, 1, 1);
}

TEST_CASE("round robin and velocity layers", "[engine]") {
    Plugin plugin;
    prepare(plugin);

    plugin.engine().setPerformanceSettings(0, 0, 4, 1);
    plugin.engine().triggerPad(3, 0.9f);
    const int v0 = plugin.engine().getLastVariant();
    plugin.engine().triggerPad(3, 0.9f);
    const int v1 = plugin.engine().getLastVariant();
    plugin.engine().triggerPad(3, 0.9f);
    const int v2 = plugin.engine().getLastVariant();
    CHECK(v1 == (v0 + 1) % 4);
    CHECK(v2 == (v0 + 2) % 4);

    plugin.engine().setPerformanceSettings(0, 0, 1, 3);
    plugin.engine().triggerPad(0, 0.2f);
    CHECK(plugin.engine().getLastLayer() == 0);
    plugin.engine().triggerPad(0, 0.62f);
    CHECK(plugin.engine().getLastLayer() == 1);
    plugin.engine().triggerPad(0, 0.95f);
    CHECK(plugin.engine().getLastLayer() == 2);

    plugin.engine().setPerformanceSettings(0, 0, 1, 1);
}

TEST_CASE("pad sends and host clock", "[engine]") {
    Plugin plugin;
    prepare(plugin);

    plugin.engine().setPadDelaySend(4, 0.6f);
    plugin.engine().setPadReverbSend(4, 0.3f);
    CHECK(plugin.engine().getPadDelaySend(4) == Catch::Approx(0.6f));
    CHECK(plugin.engine().getPadReverbSend(4) == Catch::Approx(0.3f));

    pc::Settings s;
    s.hostBpm = 143.0f;
    s.syncToHost = true;
    CHECK(pc::Engine::effectiveBpm(s) == Catch::Approx(143.0f));
    s.syncToHost = false;
    CHECK(pc::Engine::effectiveBpm(s) == Catch::Approx(120.0f));
}

TEST_CASE("delay and reverb returns render audio", "[engine]") {
    Plugin plugin;
    prepare(plugin);
    plugin.paramChanged(Plugin::kDelayReturn, 1.0f);
    plugin.paramChanged(Plugin::kReverbReturn, 1.0f);
    plugin.engine().setPadDelaySend(0, 1.0f);
    plugin.engine().setPadReverbSend(0, 1.0f);

    const Render out = render(plugin, 8 * kBlockSize, {{0, noteOn(0, 36, 0.9f)}});
    CHECK(allFinite(out));
    CHECK(anyAudible(out, 0.01f));
}

TEST_CASE("arp over held pads", "[engine]") {
    Plugin plugin;
    prepare(plugin);
    plugin.paramChanged(Plugin::kBpm, 120.0f);
    plugin.paramChanged(Plugin::kArpRate, 2.0f); // 1/16
    plugin.paramChanged(Plugin::kArpMode, 2.0f); // Up

    render(plugin, kBlockSize, {{0, noteOn(0, 36, 0.9f)}, {0, noteOn(0, 38, 0.9f)}});
    const int before = plugin.engine().getArpCount();
    Render out;
    for (int b = 0; b < 93; ++b) out = render(plugin, kBlockSize);
    const int steps = plugin.engine().getArpCount() - before;
    INFO("arp steps in ~1 s: " << steps);
    CHECK(steps >= 6);
    CHECK(steps <= 10);
    CHECK(allFinite(out));

    render(plugin, kBlockSize, {{0, noteOff(0, 36)}, {0, noteOff(0, 38)}});
}

TEST_CASE("pad map wraps the keyboard", "[engine]") {
    Plugin plugin;
    prepare(plugin);

    render(plugin, 128, {{0, noteOn(0, 36, 0.9f)}});
    CHECK(plugin.engine().getPadActivity()[0] > 0.0f);

    render(plugin, 128, {{0, noteOn(0, 60, 0.9f)}}); // 60 - 36 = 24 -> pad 0
    CHECK(plugin.engine().getPadActivity()[0] > 0.0f);

    render(plugin, 128, {{0, noteOn(0, 35, 0.9f)}}); // one below the block wraps to 23
    CHECK(plugin.engine().getPadActivity()[23] > 0.0f);
}

TEST_CASE("ui pad triggers", "[engine]") {
    Plugin plugin;
    prepare(plugin);

    // A message-thread trigger is drained by the next audio block.
    plugin.engine().triggerPadFromUI(2);
    render(plugin, 64);
    CHECK(plugin.engine().getPadActivity()[2] > 0.0f);

    // The surface button action `pad.NN` goes through the same queue.
    REQUIRE(plugin.uiAction("pad.05", "").empty());
    render(plugin, 64);
    CHECK(plugin.engine().getPadActivity()[4] > 0.0f);

    // Malformed actions are ignored.
    CHECK(plugin.uiAction("pad.xx", "").empty());
    CHECK(plugin.uiAction("nope", "").empty());
}

TEST_CASE("velocity zero note-on is a note-off", "[engine]") {
    Plugin plugin;
    prepare(plugin);
    render(plugin, 64, {{0, noteOn(0, 36, 0.0f)}});
    CHECK(plugin.engine().getActiveVoiceCount() == 0);
}

TEST_CASE("determinism", "[robustness]") {
    auto run = [] {
        Plugin plugin;
        prepare(plugin);
        plugin.engine().setPerformanceSettings(0, 0, 4, 3);
        plugin.paramChanged(Plugin::kArpMode, 3.0f); // Random arp, deterministic seed
        Render out;
        for (int b = 0; b < 32; ++b) {
            std::vector<TimedEvent> events;
            if (b == 0) events.push_back({0, noteOn(0, 36, 0.9f)});
            if (b == 1) events.push_back({0, noteOn(0, 38, 0.7f)});
            if (b == 5) events.push_back({0, noteOn(0, 44, 0.5f)});
            if (b == 20) events.push_back({0, noteOff(0, 36)});
            const Render block = render(plugin, kBlockSize, std::move(events));
            out.l.insert(out.l.end(), block.l.begin(), block.l.end());
            out.r.insert(out.r.end(), block.r.begin(), block.r.end());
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
        for (int note = 36; note < 36 + pc::numPads; ++note)
            events.push_back({0, noteOn(0, note, 1.0f)});
        const Render out = render(plugin, 4 * kBlockSize, std::move(events));
        CHECK(allFinite(out));
        CHECK(peakOf(out) < 4.0f);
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
    const Render out = render(plugin, 512, {{0, noteOn(0, 36, 0.9f)}}, 2, false, 120.0, 512);
    CHECK(allFinite(out));
    CHECK(anyAudible(out));
}

TEST_CASE("sample rates", "[robustness]") {
    for (double sampleRate : {44100.0, 96000.0}) {
        INFO("sample rate " << sampleRate);
        Plugin plugin;
        plugin.prepare(opk::PrepareContext{sampleRate, kBlockSize});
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
    const opk::MeterIndex pad1 = plugin.meters().find("pad.01");
    CHECK(plugin.meters().value(outL) > -60.0f);
    CHECK(plugin.meters().value(voices) > 0.0f);
    CHECK(plugin.meters().value(pad1) > 0.0f);

    std::array<float, 2048> interleaved{};
    const int frames = plugin.scope()->read(interleaved.data(), 1024);
    CHECK(frames > 0);
    bool nonzero = false;
    for (int i = 0; i < frames * 2; ++i) nonzero = nonzero || interleaved[static_cast<std::size_t>(i)] != 0.0f;
    CHECK(nonzero);
}

TEST_CASE("response curve follows the filter", "[contract]") {
    Plugin plugin;
    prepare(plugin);
    REQUIRE(plugin.response() != nullptr);
    REQUIRE(plugin.response()->pointCount() > 0);

    plugin.paramChanged(Plugin::kCutoff, 20000.0f);
    render(plugin, 64);
    const float open = plugin.response()->gainDb(plugin.response()->pointCount() / 2);

    plugin.paramChanged(Plugin::kCutoff, 200.0f);
    render(plugin, 64);
    const float closed = plugin.response()->gainDb(plugin.response()->pointCount() / 2);

    CHECK(closed < open);
}

TEST_CASE("programs", "[contract]") {
    Plugin plugin;
    prepare(plugin);
    REQUIRE(plugin.numPrograms() == 4);
    CHECK(std::string_view(plugin.programName(0)) == "Init (Default)");
    CHECK(std::string_view(plugin.programName(1)) == "Tight Kick");
    CHECK(std::string_view(plugin.programName(2)) == "Boomy 808");
    CHECK(std::string_view(plugin.programName(3)) == "Snappy");

    plugin.setProgram(1);
    CHECK(plugin.currentProgram() == 1);
    CHECK(plugin.paramValue(Plugin::kTune) == Catch::Approx(-2.0f));
    CHECK(plugin.paramValue(Plugin::kDecay) == Catch::Approx(0.35f));

    plugin.setProgram(0);
    CHECK(plugin.paramValue(Plugin::kTune) == Catch::Approx(0.0f));
    CHECK(plugin.paramValue(Plugin::kDecay) == Catch::Approx(1.0f));
}

TEST_CASE("process performs no heap allocation", "[rt]") {
    Plugin plugin;
    prepare(plugin);

    // Warm up: first-use initialisation is allowed to allocate.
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
