// Beat House OPK port tests.
//
//  * the whole DrumEngine suite from
//    BeatHouse/source/packages/drum-engine/DrumEngineTests.cpp, ported from its
//    console runner to Catch2 (pads, groove, step sequencer, session player,
//    drum clip, chop slicer, mute group, pad bank);
//  * cross-checks proving the allocation-free real-time ports produce exactly
//    the events / slices / chokes of the originals (DrumScheduler vs
//    BhScheduler, MpcPadBank+MuteGroup vs BhPadBank);
//  * the procedural voice bank (every pad audible and finite, velocity,
//    choke, determinism);
//  * the OPK plugin contract (parameter registry, note map, pad mutes,
//    transport-driven sequencer, state round-trip, determinism, extreme
//    values, mono hosts, meters).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "BeatHouseKit.h"
#include "BeatHousePlugin.h"
#include "BeatHouseRt.h"

#include "beathouse/ChopSlicer.h"
#include "beathouse/Core/DrumScheduler.h"
#include "beathouse/DrumClip.h"
#include "beathouse/DrumSessionPlayer.h"
#include "beathouse/GrooveEngine.h"
#include "beathouse/MpcPadBank.h"
#include "beathouse/MuteGroup.h"
#include "beathouse/Pads.h"
#include "beathouse/StepSequencer.h"

namespace {

using Plugin = opk::plugins::BeatHousePlugin;
namespace bh = opk::plugins::bh;

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;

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

// ------------------------------------------------------------------ render --

struct Render {
    std::vector<float> l;
    std::vector<float> r;
};

void prepare(Plugin& plugin) {
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
}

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

double rmsOf(const std::vector<float>& v, std::size_t from = 0, std::size_t to = 0) {
    if (to == 0 || to > v.size()) to = v.size();
    if (from >= to) return 0.0;
    double sum = 0.0;
    for (std::size_t i = from; i < to; ++i) sum += static_cast<double>(v[i]) * v[i];
    return std::sqrt(sum / static_cast<double>(to - from));
}

bool allFinite(const std::vector<float>& v) {
    for (float x : v) {
        if (!std::isfinite(x)) return false;
    }
    return true;
}

bool anyAudible(const std::vector<float>& v, float threshold = 1.0e-4f) {
    for (float x : v) {
        if (std::fabs(x) > threshold) return true;
    }
    return false;
}

bool contains(const std::vector<int>& values, int value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}

// The plugin owns ~200 KB of pattern ring and hit tables; the Catch2 test
// thread stack does not have room for several instances, so tests allocate.
std::unique_ptr<Plugin> makePlugin() {
    return std::make_unique<Plugin>();
}

} // namespace

// ===========================================================================
// DrumEngine suite, ported from DrumEngineTests.cpp
// ===========================================================================

TEST_CASE("pads: mapping table", "[drum-engine]") {
    using namespace beathouse;

    CHECK(Pads::get(0).name == std::string("808 Kick"));
    CHECK(Pads::get(3).role == std::string("snare"));
    CHECK(Pads::get(23).role == std::string("toms"));
    CHECK(Pads::get(-1).index == 0);
    CHECK(Pads::get(99).index == 23);

    const Pad* snare = Pads::findByRole("snare");
    REQUIRE(snare != nullptr);
    CHECK(snare->index == 3);

    CHECK(std::string(Pads::roleToChannel("kick")).rfind("Drums/", 0) == 0);
    CHECK(Pads::isDrumRole("kick"));
    CHECK(Pads::isDrumRole("ghost"));
    CHECK_FALSE(Pads::isDrumRole("perc"));
}

TEST_CASE("groove engine: options, ranges, determinism", "[drum-engine]") {
    using namespace beathouse;

    GrooveEngine engine;
    GrooveEngine::Options options;
    options.velocityLayers = 3;
    options.roundRobin = 3;
    options.microTimingMs = 2.0;
    engine.prepare(options);

    CHECK(engine.velocityLayers() == 3);
    CHECK(engine.roundRobin() == 3);

    for (int step = 0; step < 4; ++step) {
        const int velocity = engine.velocityFor(0, step, 1234);
        CHECK(velocity >= 1);
        CHECK(velocity <= 127);
        CHECK(velocity >= 45);
        CHECK(velocity <= 125);
        const int rr = engine.roundRobinFor(0, step, 1234);
        CHECK(rr >= 0);
        CHECK(rr < 3);
    }

    CHECK(engine.velocityFor(0, 5, 777) == engine.velocityFor(0, 5, 777));

    const double offset = engine.timingOffsetMs(2, 42);
    CHECK(offset >= -2.0);
    CHECK(offset <= 2.0);

    // Clamps of the documented option ranges.
    GrooveEngine::Options clamped;
    clamped.velocityLayers = 0;
    clamped.roundRobin = 99;
    engine.prepare(clamped);
    CHECK(engine.velocityLayers() == 1);
    CHECK(engine.roundRobin() == GrooveEngine::kMaxRoundRobin);
}

TEST_CASE("step sequencer: grid, ghosts, downbeats", "[drum-engine]") {
    using namespace beathouse;

    StepSequencer grid;
    Hit hit;
    hit.padIndex = 3;
    hit.step = 4;
    hit.velocity = 100;
    grid.addHit(hit);

    Hit hit2;
    hit2.padIndex = 5;
    hit2.step = 4;
    hit2.velocity = 40;
    grid.addHit(hit2);

    CHECK(grid.hits().size() == 2);
    CHECK_FALSE(grid.isEmpty());
    CHECK_FALSE(grid.toMidiNotes().empty());

    grid.clearStep(4);
    CHECK(grid.hits().empty());

    // Invalid hits are rejected.
    Hit invalid;
    invalid.padIndex = -1;
    grid.addHit(invalid);
    invalid.padIndex = 1;
    invalid.step = -1;
    grid.addHit(invalid);
    CHECK(grid.hits().empty());

    StepSequencer::GhostHit ghost;
    ghost.padIndex = 5;
    ghost.step = 2;
    ghost.velocity = 35;
    ghost.strength = 0.4;
    grid.addGhostHit(ghost);
    CHECK(grid.isStepGhost(2));
    CHECK_FALSE(grid.isStepGhost(4));
    CHECK(grid.ghostHits().size() == 1);
    grid.clearGhostStep(2);
    CHECK(grid.ghostHits().empty());

    grid.setDownbeat(0);
    grid.setDownbeat(4);
    grid.setDownbeat(8);
    grid.setDownbeat(0); // duplicate ignored
    CHECK(grid.downbeats().size() == 3);
    CHECK(grid.snapToDownbeat(2) == 4);
    CHECK(grid.snapToDownbeat(8) == 8);
    CHECK(grid.snapToDownbeat(9) == 0); // wraps to the first downbeat
    grid.setDownbeat(16);              // out of the bar is rejected
    CHECK(grid.downbeats().size() == 3);
    grid.clearDownbeat(4);
    CHECK(grid.downbeats().size() == 2);
}

TEST_CASE("session player: scales, generation, density, determinism", "[drum-engine]") {
    using namespace beathouse;

    CHECK(DrumSessionPlayer::scaleForKey("A minor").size() == 7);
    CHECK(DrumSessionPlayer::scaleForKey("C major") ==
          std::vector<int>({0, 2, 4, 5, 7, 9, 11}));
    CHECK(DrumSessionPlayer::scaleForKey("").size() == 7); // empty key -> C major

    DrumSessionPlayer player;
    DrumSessionPlayer::Options options;
    options.genre = "trap";
    options.key = "F# minor";
    options.bpm = 140.0;
    options.bars = 4;
    options.seed = 12345;

    DrumSessionPlayer::Options heavy = options;
    heavy.density = 2;
    const StepSequencer light = player.generate(options);
    const StepSequencer loud = player.generate(heavy);

    CHECK_FALSE(light.hits().empty());
    CHECK(loud.hits().size() >= light.hits().size());
    CHECK(light.hits().size() <= 16u * 4u * 3u);

    for (const Hit& hit : light.hits()) {
        CHECK(hit.velocity >= 1);
        CHECK(hit.velocity <= 127);
        CHECK(hit.step >= 0);
        CHECK(hit.step < 16 * 4);
    }

    const StepSequencer replay = player.generate(options);
    REQUIRE(replay.hits().size() == light.hits().size());
    for (std::size_t i = 0; i < light.hits().size(); ++i) {
        CHECK(replay.hits()[i].velocity == light.hits()[i].velocity);
        CHECK(replay.hits()[i].padIndex == light.hits()[i].padIndex);
    }
}

TEST_CASE("drum clip: bars, loop, midi export", "[drum-engine]") {
    using namespace beathouse;

    DrumClip clip;
    clip.setBars(4);
    CHECK(clip.bars() == 4);
    CHECK(clip.durationInSteps() == 64);
    CHECK(clip.loops());
    CHECK(clip.autoScales());
    CHECK(clip.slotInGrid(67) == 3);

    clip.setBars(0); // clamped
    CHECK(clip.bars() == 1);
    clip.setBars(4);

    DrumSessionPlayer player;
    DrumSessionPlayer::Options options;
    options.bars = 2;
    DrumClip patternClip;
    patternClip.setBars(2);
    const StepSequencer generated = player.generate(options);
    for (const Hit& hit : generated.hits()) patternClip.grid().addHit(hit);
    CHECK_FALSE(patternClip.toMidiMessages(2).empty());
    CHECK(patternClip.toMidiMessages(2).size() <= generated.hits().size());

    // One-shot clips do not fold hits into the loop.
    patternClip.setLoop(false);
    CHECK(patternClip.toMidiMessages(2).size() <= generated.hits().size());
}

TEST_CASE("chop slicer: slices and round robin", "[drum-engine]") {
    using namespace beathouse;

    DrumSessionPlayer player;
    DrumSessionPlayer::Options options;
    options.bars = 4;
    DrumClip clip;
    clip.setBars(4);
    const StepSequencer generated = player.generate(options);
    for (const Hit& hit : generated.hits()) clip.grid().addHit(hit);

    ChopSlicer slicer;
    const std::vector<ChopSlicer::Slice> slices = slicer.slice(clip, 4);
    REQUIRE(slices.size() == 16);
    CHECK(slices.front().stepLength == 4);
    CHECK(slices[1].stepStart == slices[0].stepStart + 4);
    CHECK(slices[4].stepStart == 16);
    CHECK(slices.back().stepStart == 60);

    CHECK(slicer.trigger(0, 4) == 1);
    CHECK(slicer.trigger(0, 4) == 2);

    // Degenerate input is clamped, never crashes (1 slice per bar).
    CHECK(slicer.slice(clip, 0).size() == 4);
    CHECK(slicer.slice(clip, -3).size() == 4);
}

TEST_CASE("mute group: choke semantics", "[drum-engine]") {
    using namespace beathouse;

    MuteGroup group;
    group.assign(0, 1);
    group.assign(1, 1);
    group.assign(2, 2);

    CHECK(group.groupOf(0) == 1);
    CHECK_FALSE(group.isActive(0));

    CHECK(group.trigger(0).empty());
    CHECK(group.isActive(0));

    const std::vector<int> released = group.trigger(1);
    CHECK(contains(released, 0));
    CHECK_FALSE(group.isActive(0));
    CHECK(group.isActive(1));

    group.choke(1);
    CHECK_FALSE(group.isActive(1));

    group.trigger(2);
    group.releaseAll();
    CHECK_FALSE(group.isActive(2));

    // Out-of-range pads are ignored.
    CHECK(group.trigger(-1).empty());
    group.assign(99, 3);
    CHECK(group.groupOf(99) == -1);
}

TEST_CASE("mpc pad bank: slices and choke", "[drum-engine]") {
    using namespace beathouse;

    MpcPadBank bank;
    bank.assignSlices(0, 0, 3, 1);
    bank.assignSlices(1, 0, 1, 1);

    CHECK(bank.sliceCount(0) == 3);
    CHECK(bank.trigger(0) == std::vector<int>({0}));
    CHECK(bank.trigger(0) == std::vector<int>({1}));
    CHECK(bank.trigger(0) == std::vector<int>({2}));
    CHECK(bank.trigger(0) == std::vector<int>({0}));

    const MpcPadBank::TriggerResult result = bank.triggerWithChoke(1);
    CHECK(contains(result.released, 0));
    CHECK_FALSE(result.slices.empty());
}

// ===========================================================================
// Real-time ports vs the originals
// ===========================================================================

TEST_CASE("pad bank: allocation-free port matches MpcPadBank + MuteGroup",
          "[rt-port]") {
    beathouse::MpcPadBank original;
    bh::BhPadBank port;
    bh::BhPattern config;

    std::uint32_t rng = 12345;
    auto next = [&rng]() {
        rng = rng * 1664525u + 1013904223u;
        return rng;
    };

    for (int pad = 0; pad < bh::kPads; ++pad) {
        const int slices = 1 + static_cast<int>(next() % 5);
        const int group = (next() % 3 == 0) ? -1 : static_cast<int>(next() % 3);
        original.assignSlices(pad, pad, slices, group);
        config.pads[static_cast<std::size_t>(pad)].sliceStart = static_cast<std::int16_t>(pad);
        config.pads[static_cast<std::size_t>(pad)].sliceCount = static_cast<std::int16_t>(slices);
        config.pads[static_cast<std::size_t>(pad)].group = static_cast<std::int16_t>(group);
    }
    port.configure(config);

    for (int i = 0; i < 500; ++i) {
        const int pad = static_cast<int>(next() % bh::kPads);
        const beathouse::MpcPadBank::TriggerResult expected = original.triggerWithChoke(pad);
        const bh::BhPadBank::Trigger actual = port.triggerWithChoke(pad);

        if (expected.slices.empty()) {
            CHECK(actual.slice == -1);
        } else {
            CHECK(actual.slice == expected.slices[0]);
        }

        std::vector<int> released;
        for (int p = 0; p < bh::kPads; ++p) {
            if ((actual.released & (1u << static_cast<unsigned>(p))) != 0) released.push_back(p);
        }
        CHECK(released == expected.released);
    }
}

TEST_CASE("scheduler: allocation-free port matches DrumScheduler", "[rt-port]") {
    beathouse::StepSequencer grid;
    std::uint32_t rng = 987654321;
    auto next = [&rng]() {
        rng = rng * 1664525u + 1013904223u;
        return rng;
    };

    for (int i = 0; i < 220; ++i) {
        beathouse::Hit hit;
        hit.padIndex = static_cast<int>(next() % 24);
        hit.step = static_cast<int>(next() % 64);
        hit.velocity = 1 + static_cast<int>(next() % 127);
        hit.timeOffsetMs = static_cast<double>(static_cast<int>(next() % 41) - 20);
        grid.addHit(hit);
    }

    beathouse::DrumScheduler original;
    original.prepare(48000.0);
    original.setPattern(grid);
    original.setBars(2);
    original.setEnabled(true);

    bh::BhPattern pattern;
    pattern.hitCount = static_cast<int>(grid.hits().size());
    for (std::size_t i = 0; i < grid.hits().size(); ++i) {
        const beathouse::Hit& hit = grid.hits()[i];
        pattern.hits[i] = {static_cast<std::uint16_t>(hit.step),
                           static_cast<std::uint8_t>(hit.padIndex),
                           static_cast<std::uint8_t>(hit.velocity), 0,
                           static_cast<float>(hit.timeOffsetMs)};
    }

    bh::BhScheduler port;
    port.prepare(48000.0);
    port.loadPattern(pattern);
    port.setBars(2);
    port.setEnabled(true);

    std::int64_t position = 0;
    for (int block = 0; block < 60; ++block) {
        beathouse::DrumScheduler::Event originalEvents[512];
        bh::BhEvent portEvents[512];

        const int originalCount =
            original.renderBlock(position, 127.0, true, 512, originalEvents, 512);
        const int portCount = port.renderBlock(position, 127.0, true, 512, portEvents, 512);

        REQUIRE(originalCount == portCount);
        for (int i = 0; i < originalCount; ++i) {
            CHECK(originalEvents[i].offsetSamples == portEvents[i].offsetSamples);
            CHECK(originalEvents[i].padIndex == portEvents[i].padIndex);
            CHECK(originalEvents[i].velocity == portEvents[i].velocity);
            CHECK(originalEvents[i].noteOff == portEvents[i].noteOff);
        }

        position += 512;
        if (block == 25) position += 12345; // transport discontinuity (seek)
    }

    CHECK(port.droppedEvents() == 0);
}

TEST_CASE("scheduler: 16th timing, loop and seek flush", "[rt-port]") {
    bh::BhPattern pattern;
    pattern.hitCount = 3;
    pattern.hits[0] = {0, 0, 100, 0, 0.0f};  // kick on step 0
    pattern.hits[1] = {2, 9, 80, 0, 0.0f};   // hat on step 2
    pattern.hits[2] = {4, 3, 110, 0, 0.0f};  // snare on step 4

    bh::BhScheduler scheduler;
    scheduler.prepare(48000.0);
    scheduler.loadPattern(pattern);
    scheduler.setBars(1);

    // 120 bpm: one 16th = 6000 samples, one bar = 96000 samples.
    std::vector<std::pair<std::int64_t, int>> hits;
    bh::BhEvent events[64];
    for (std::int64_t start = 0; start < 200000; start += 6000) {
        const int count = scheduler.renderBlock(start, 120.0, true, 6000, events, 64);
        for (int i = 0; i < count; ++i) {
            if (!events[i].noteOff) hits.emplace_back(start + events[i].offsetSamples,
                                                     events[i].padIndex);
        }
    }

    REQUIRE(hits.size() >= 6);
    CHECK(hits[0] == std::make_pair<std::int64_t, int>(0, 0));
    CHECK(hits[1] == std::make_pair<std::int64_t, int>(12000, 9));
    CHECK(hits[2] == std::make_pair<std::int64_t, int>(24000, 3));
    CHECK(hits[3] == std::make_pair<std::int64_t, int>(96000, 0));
    CHECK(hits[4] == std::make_pair<std::int64_t, int>(108000, 9));

    // A jump flushes pending note-offs at the start of the new block.
    bh::BhScheduler seek;
    seek.prepare(48000.0);
    seek.loadPattern(pattern);
    seek.setBars(1);
    bh::BhEvent seekEvents[64];
    CHECK(seek.renderBlock(0, 120.0, true, 512, seekEvents, 64) == 1); // kick
    CHECK(seek.renderBlock(512, 120.0, true, 512, seekEvents, 64) == 0);
    const int flushed = seek.renderBlock(50000, 120.0, true, 512, seekEvents, 64);
    REQUIRE(flushed >= 1);
    CHECK(seekEvents[0].noteOff);
    CHECK(seekEvents[0].padIndex == 0);

    // Disabled sequencer: no hits, releases still flow.
    scheduler.setEnabled(false);
    CHECK(scheduler.renderBlock(300000, 120.0, true, 6000, events, 64) == 0);
    CHECK(scheduler.renderBlock(300000, 120.0, false, 6000, events, 64) == 0);
}

// ===========================================================================
// Voice bank
// ===========================================================================

TEST_CASE("voice bank: every pad is audible and finite", "[voices]") {
    for (int pad = 0; pad < bh::kPads; ++pad) {
        bh::VoiceBank bank;
        bank.prepare(kSampleRate);
        bank.trigger(pad, 1.0f, 0.0f, 1.0f, -1, 0.0f, 1.0f, 0.5f, 0.4f);

        std::vector<float> left(24000, 0.0f);
        std::vector<float> right(24000, 0.0f);
        bank.render(left.data(), right.data(), static_cast<int>(left.size()), 1.0f);

        INFO("pad " << pad);
        CHECK(allFinite(left));
        CHECK(allFinite(right));
        CHECK(anyAudible(left, 1.0e-3f));
        CHECK(peakOf(left) <= 1.5f);
    }
}

TEST_CASE("voice bank: velocity scales level", "[voices]") {
    auto renderAt = [](float velocity) {
        bh::VoiceBank bank;
        bank.prepare(kSampleRate);
        bank.trigger(0, velocity, 0.0f, 1.0f, -1, 0.0f, 1.0f, 0.5f, 0.4f);
        std::vector<float> left(12000, 0.0f);
        std::vector<float> right(12000, 0.0f);
        bank.render(left.data(), right.data(), static_cast<int>(left.size()), 1.0f);
        return peakOf(left);
    };

    const float soft = renderAt(0.25f);
    const float hard = renderAt(1.0f);
    CHECK(soft > 0.0f);
    CHECK(hard > soft * 1.5f);
}

TEST_CASE("voice bank: choke groups cut the ringing voice", "[voices]") {
    auto tailEnergy = [](bool choke) {
        bh::VoiceBank bank;
        bank.prepare(kSampleRate);
        bank.trigger(10, 1.0f, 0.0f, 1.0f, 0, 0.0f, 1.0f, 0.5f, 0.4f); // open hat, group 0
        std::vector<float> left(24000, 0.0f);
        std::vector<float> right(24000, 0.0f);
        bank.render(left.data(), right.data(), 2400, 1.0f); // 50 ms
        if (choke) {
            bank.trigger(9, 1.0f, 0.0f, 1.0f, 0, 0.0f, 1.0f, 0.5f, 0.4f); // closed hat
        }
        bank.render(left.data() + 2400, right.data() + 2400, 21600, 1.0f);
        return rmsOf(left, 4800, 24000);
    };

    const double free = tailEnergy(false);
    const double choked = tailEnergy(true);
    CHECK(free > 1.0e-3);
    CHECK(choked < free * 0.5);
}

TEST_CASE("voice bank: deterministic render", "[voices]") {
    auto renderRun = []() {
        bh::VoiceBank bank;
        bank.prepare(kSampleRate);
        std::vector<float> left(24000, 0.0f);
        std::vector<float> right(24000, 0.0f);

        for (int i = 0; i < 12; ++i) {
            bank.trigger(i * 2 % 24, 0.5f + static_cast<float>(i % 5) * 0.1f,
                         static_cast<float>(i % 7) * 2.0f, 1.0f, i % 3,
                         0.0f, 1.0f, 0.5f, 0.4f);
            bank.render(left.data() + i * 1000, right.data() + i * 1000, 1000, 1.0f);
        }
        return left;
    };

    const std::vector<float> a = renderRun();
    const std::vector<float> b = renderRun();
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        REQUIRE(a[i] == b[i]);
    }
}

// ===========================================================================
// OPK plugin
// ===========================================================================

TEST_CASE("plugin: parameter registry matches the schema", "[plugin]") {
    const auto pluginPtr = makePlugin();
    Plugin& plugin = *pluginPtr;

    REQUIRE(plugin.params().size() == Plugin::kNumParams);
    CHECK(plugin.params().size() ==
          static_cast<int>(opk::generated::kBeatHouseParams.size()));

    for (int i = 0; i < plugin.params().size(); ++i) {
        CHECK(plugin.params().info(i).id == opk::generated::kBeatHouseParams[static_cast<std::size_t>(i)].id);
        CHECK(plugin.paramValue(i) ==
              Catch::Approx(opk::generated::kBeatHouseParams[static_cast<std::size_t>(i)]
                                .defaultValue));
    }

    // Wire ids are unique: a collision fails plugin initialization.
    std::vector<std::uint32_t> wireIds;
    for (int i = 0; i < plugin.params().size(); ++i) {
        wireIds.push_back(opk::paramWireId(plugin.params().info(i).id));
    }
    std::sort(wireIds.begin(), wireIds.end());
    CHECK(std::adjacent_find(wireIds.begin(), wireIds.end()) == wireIds.end());

    CHECK(plugin.info().isInstrument);
}

TEST_CASE("plugin: note map, keyboard wrap and pad mutes", "[plugin]") {
    const auto pluginPtr = makePlugin();
    Plugin& plugin = *pluginPtr;
    prepare(plugin);

    const Render pad0 = render(plugin, 4096, {{0, noteOn(0, 36)}});
    CHECK(anyAudible(pad0.l));

    plugin.reset();
    const Render wrap = render(plugin, 4096, {{0, noteOn(0, 60)}}); // 36 + 24 wraps
    CHECK(anyAudible(wrap.l));

    plugin.reset();
    plugin.paramChanged(Plugin::kPadsWrap, 0.0f);
    const Render noWrap = render(plugin, 4096, {{0, noteOn(0, 60)}});
    CHECK_FALSE(anyAudible(noWrap.l));
    plugin.paramChanged(Plugin::kPadsWrap, 1.0f);

    plugin.reset();
    plugin.paramChanged(Plugin::kPadMuteFirst + 4, 1.0f); // mute pad 4
    const Render muted = render(plugin, 4096, {{0, noteOn(0, 36 + 4)}});
    CHECK_FALSE(anyAudible(muted.l));
    plugin.paramChanged(Plugin::kPadMuteFirst + 4, 0.0f);

    // Velocity 0 note-on is a note-off, not a hit.
    plugin.reset();
    const Render zeroVelocity = render(plugin, 4096, {{0, noteOn(0, 36, 0.0f)}});
    CHECK_FALSE(anyAudible(zeroVelocity.l));
}

TEST_CASE("plugin: sequencer follows the transport", "[plugin]") {
    const auto pluginPtr = makePlugin();
    Plugin& plugin = *pluginPtr;
    prepare(plugin);

    const Render playing = render(plugin, 96000, {}, 2, true, 120.0);
    CHECK(anyAudible(playing.l));

    plugin.reset();
    const Render stopped = render(plugin, 96000, {}, 2, false, 120.0);
    CHECK_FALSE(anyAudible(stopped.l));

    plugin.reset();
    plugin.paramChanged(Plugin::kSeqEnabled, 0.0f);
    const Render disabled = render(plugin, 96000, {}, 2, true, 120.0);
    CHECK_FALSE(anyAudible(disabled.l));
    plugin.paramChanged(Plugin::kSeqEnabled, 1.0f);

    // Different seeds give different patterns.
    plugin.paramChanged(Plugin::kPlayerSeed, 1000.0f);
    const Render seedA = render(plugin, 48000, {}, 2, true, 120.0);
    plugin.reset();
    plugin.paramChanged(Plugin::kPlayerSeed, 2000.0f);
    const Render seedB = render(plugin, 48000, {}, 2, true, 120.0);
    CHECK(seedA.l != seedB.l);
}

TEST_CASE("plugin: state round-trip", "[plugin]") {
    const auto sourcePtr = makePlugin();
    Plugin& source = *sourcePtr;
    prepare(source);

    std::vector<float> values;
    for (int i = 0; i < Plugin::kNumParams; ++i) {
        const opk::ParamInfo& info = source.params().info(i);
        const float value = info.min + (info.max - info.min) * (0.13f + 0.7f * static_cast<float>(i % 11) / 11.0f);
        values.push_back(value);
        source.paramChanged(i, value);
    }

    std::array<std::byte, 16384> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.ok());
    REQUIRE(writer.finalize());

    const auto payload = std::span<const std::byte>(buffer.data(), writer.bytesWritten());

    const auto loadedPtr = makePlugin();
    Plugin& loaded = *loadedPtr;
    prepare(loaded);
    opk::StateReader reader(payload);
    REQUIRE(reader.ok());
    REQUIRE(loaded.loadState(reader));

    for (int i = 0; i < Plugin::kNumParams; ++i) {
        CHECK(loaded.paramValue(i) == Catch::Approx(values[static_cast<std::size_t>(i)]).margin(1.0e-5f));
    }

    // The restored state renders the same sound as a second fresh load.
    const auto otherPtr = makePlugin();
    Plugin& other = *otherPtr;
    prepare(other);
    opk::StateReader otherReader(payload);
    REQUIRE(other.loadState(otherReader));

    const Render a = render(loaded, 24000, {{0, noteOn(0, 36)}}, 2, true, 120.0);
    const Render b = render(other, 24000, {{0, noteOn(0, 36)}}, 2, true, 120.0);
    CHECK(a.l == b.l);

    // A corrupt or foreign payload is rejected without touching the state.
    opk::StateReader bad(std::span<const std::byte>(buffer.data(), 8));
    CHECK_FALSE(loaded.loadState(bad));
}

TEST_CASE("plugin: deterministic render", "[plugin]") {
    auto run = []() {
        const auto pluginPtr = makePlugin();
    Plugin& plugin = *pluginPtr;
        prepare(plugin);
        return render(plugin, 48000,
                      {{0, noteOn(0, 36)}, {1000, noteOn(0, 42)}, {2000, noteOn(0, 49)}},
                      2, true, 128.0);
    };

    const Render a = run();
    const Render b = run();
    REQUIRE(a.l.size() == b.l.size());
    for (std::size_t i = 0; i < a.l.size(); ++i) {
        REQUIRE(a.l[i] == b.l[i]);
        REQUIRE(a.r[i] == b.r[i]);
    }
}

TEST_CASE("plugin: extreme parameter values stay finite and bounded", "[plugin]") {
    auto sweep = [](bool useMax) {
        const auto pluginPtr = makePlugin();
    Plugin& plugin = *pluginPtr;
        for (int i = 0; i < Plugin::kNumParams; ++i) {
            const opk::ParamInfo& info = plugin.params().info(i);
            plugin.paramChanged(i, useMax ? info.max : info.min);
        }
        prepare(plugin);

        std::vector<TimedEvent> events;
        for (int note = 36; note < 60; ++note) {
            events.push_back({(note - 36) * 300, noteOn((note - 36) * 300, note, 1.0f)});
        }
        const Render out = render(plugin, 48000, events, 2, true, 240.0);
        CHECK(allFinite(out.l));
        CHECK(allFinite(out.r));
        CHECK(peakOf(out.l) <= 1.0f + 1.0e-3f);
        CHECK(peakOf(out.r) <= 1.0f + 1.0e-3f);
    };

    sweep(true);
    sweep(false);
}

TEST_CASE("plugin: mono host output", "[plugin]") {
    const auto pluginPtr = makePlugin();
    Plugin& plugin = *pluginPtr;
    prepare(plugin);

    const Render mono = render(plugin, 24000, {{0, noteOn(0, 36)}}, 1);
    CHECK(allFinite(mono.l));
    CHECK(anyAudible(mono.l));
    CHECK(peakOf(mono.l) <= 1.0f + 1.0e-3f);
}

TEST_CASE("plugin: output meters follow the signal", "[plugin]") {
    const auto pluginPtr = makePlugin();
    Plugin& plugin = *pluginPtr;
    prepare(plugin);

    const opk::MeterIndex meter = plugin.meters().find("out.l");
    REQUIRE(meter != opk::kInvalidMeter);

    render(plugin, 2048, {{0, noteOn(0, 36, 1.0f)}});
    CHECK(plugin.meters().value(meter) > -60.0f);

    plugin.reset();
    CHECK(plugin.meters().value(meter) ==
          Catch::Approx(plugin.meters().info(meter).min));
}

TEST_CASE("plugin: block-size independence", "[plugin]") {
    auto run = [](int blockSize) {
        const auto pluginPtr = makePlugin();
    Plugin& plugin = *pluginPtr;
        prepare(plugin);
        return render(plugin, 24000, {{500, noteOn(500, 36)}, {1500, noteOn(1500, 45)}}, 2,
                      false, 120.0, blockSize);
    };

    // Same events at the same absolute frames: different host block sizes must
    // render identical audio (the event offsets are block-relative).
    const Render a = run(512);
    const Render b = run(64);
    REQUIRE(a.l.size() == b.l.size());
    for (std::size_t i = 0; i < a.l.size(); ++i) {
        REQUIRE(a.l[i] == b.l[i]);
    }
}
