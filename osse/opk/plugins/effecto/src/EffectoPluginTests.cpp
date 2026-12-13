// Host-free tests for the Effecto OPK port.
//
// The original Effecto suites are re-expressed here:
//   - tools/engine_tests.cpp (output gain / limiter contracts, trigger
//     activation) runs against the ported effecto::Engine directly;
//   - tools/plugin_tests.cpp (host audio passthrough, gesture processing,
//     input-following, silence, state round-trip) runs against EffectoPlugin
//     through the opk::Plugin contract.
// Added for OPK: parameter-surface checks, determinism, extreme values, state
// round-trip of the gesture bank, block-size handling, mono hosts, meters and
// the filter response curve.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "EffectoPlugin.h"
#include "effecto/Engine.h"
#include "effecto/FactoryBank.h"

using opk::plugins::EffectoPlugin;

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;
constexpr double kTwoPi = 6.283185307179586476925286766559;

// The ceiling the engine enforces on its output (-0.1 dBFS). Kept as a literal
// so a change to the limiter is caught here rather than followed silently.
constexpr float kCeiling = 0.989f;

std::uint64_t hashFloat(std::uint64_t hash, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; ++i) {
        hash ^= (bits >> (8 * i)) & 0xFFu;
        hash *= 1099511628211ull;
    }
    return hash;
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

void processBlock(EffectoPlugin& plugin, std::vector<float>& left, std::vector<float>& right,
                  const std::vector<opk::Event>& events = {}, double bpm = 120.0,
                  double ppq = -1.0, bool playing = false) {
    float* channels[2] = {left.data(), right.data()};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlockSize;
    context.transport.bpm = bpm;
    context.transport.ppqPosition = ppq;
    context.transport.playing = playing;
    plugin.process(context, opk::AudioBlock{channels, 2, static_cast<int>(left.size())},
                   std::span<const opk::Event>(events.data(), events.size()));
}

void prepare(EffectoPlugin& plugin) {
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
}

struct Render {
    std::uint64_t hash = 1469598103934665603ull;
    bool finite = true;
    float peak = 0.0f;
    double maxDiff = 0.0;
};

// Feeds `amplitude * sin(2*pi*hz)` through the plugin, optionally triggering a
// pad on the first block, and hashes the output.
Render render(EffectoPlugin& plugin, int blocks, int note = -1, float amplitude = 0.25f,
              double hz = 1000.0) {
    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    Render result;
    double phase = 0.0;

    for (int block = 0; block < blocks; ++block) {
        std::vector<opk::Event> events;
        if (note >= 0 && block == 0) events.push_back(noteOn(note, 0.9f));

        for (int i = 0; i < kBlockSize; ++i) {
            phase += kTwoPi * hz / kSampleRate;
            const float s = amplitude * static_cast<float>(std::sin(phase));
            left[static_cast<std::size_t>(i)] = s;
            right[static_cast<std::size_t>(i)] = s;
        }

        std::vector<float> in = left;
        processBlock(plugin, left, right, events);

        for (int i = 0; i < kBlockSize; ++i) {
            const float l = left[static_cast<std::size_t>(i)];
            const float r = right[static_cast<std::size_t>(i)];
            result.finite = result.finite && std::isfinite(l) && std::isfinite(r);
            result.peak = std::max(result.peak, std::max(std::fabs(l), std::fabs(r)));
            result.maxDiff =
                std::max(result.maxDiff, static_cast<double>(std::fabs(l - in[static_cast<std::size_t>(i)])));
            result.hash = hashFloat(result.hash, l);
            result.hash = hashFloat(result.hash, r);
        }
    }
    return result;
}

double correlation(const std::vector<float>& a, const std::vector<float>& b) {
    const std::size_t n = std::min(a.size(), b.size());
    double ab = 0.0, aa = 0.0, bb = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        ab += static_cast<double>(a[i]) * b[i];
        aa += static_cast<double>(a[i]) * a[i];
        bb += static_cast<double>(b[i]) * b[i];
    }
    return (aa > 0.0 && bb > 0.0) ? ab / std::sqrt(aa * bb) : 0.0;
}

void triggerAndCapture(EffectoPlugin& plugin, int note, int blocks, std::vector<float>& out,
                       double hz = 1000.0, float amplitude = 0.25f) {
    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    double phase = 0.0;
    out.clear();

    for (int block = 0; block < blocks; ++block) {
        std::vector<opk::Event> events;
        if (block == 0) events.push_back(noteOn(note, 0.9f));

        for (int i = 0; i < kBlockSize; ++i) {
            phase += kTwoPi * hz / kSampleRate;
            const float s = amplitude * static_cast<float>(std::sin(phase));
            left[static_cast<std::size_t>(i)] = s;
            right[static_cast<std::size_t>(i)] = s;
        }

        processBlock(plugin, left, right, events);
        out.insert(out.end(), left.begin(), left.end());
    }
}

} // namespace

// ===========================================================================
// Original suite: perform-engine output gain and limiter (tools/engine_tests)
// ===========================================================================

namespace {

struct Rig {
    effecto::Engine engine;
    std::map<std::string, float> norms;

    Rig() {
        // Shipped defaults: output trim at 0 dB, everything else neutral.
        norms["output"] = 0.8f;

        engine.prepare(kSampleRate, kBlockSize);
        engine.setRouting({"stutter", "glitch", "varispeed", "ring", "filter", "degrade",
                           "phaser", "comb", "flutter", "shaper", "space", "gate", "slicer",
                           "drop"},
                          {});

        engine.setParamAccess(
            [this](int index) {
                const auto it = norms.find(effecto::paramId(static_cast<effecto::Param>(index)));
                return it == norms.end() ? 0.0f : it->second;
            },
            [](int index, float n) {
                const std::string id = effecto::paramId(static_cast<effecto::Param>(index));
                if (id == "output") return -24.0f + 30.0f * n;
                if (id == "resonance") return 0.71f + (8.0f - 0.71f) * n;
                return n;
            });
    }

    void set(const char* id, float normalised) { norms[id] = normalised; }
};

struct EngineResult {
    double peak = 0.0;
    double maxDiff = 0.0;
    double outRms = 0.0;
    double tailDiff = 0.0;
};

EngineResult runSine(Rig& rig, float amplitude, double hz, int blocks, int warmup = 0) {
    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    std::vector<float> in(static_cast<std::size_t>(kBlockSize), 0.0f);

    EngineResult r;
    double phase = 0.0;
    double sumOut = 0.0;
    long long count = 0;

    for (int b = 0; b < blocks; ++b) {
        for (int i = 0; i < kBlockSize; ++i) {
            phase += kTwoPi * hz / kSampleRate;
            const auto s = amplitude * static_cast<float>(std::sin(phase));
            left[static_cast<std::size_t>(i)] = s;
            right[static_cast<std::size_t>(i)] = s;
            in[static_cast<std::size_t>(i)] = s;
        }

        rig.engine.process(left.data(), right.data(), kBlockSize, 120.0, -1.0, false);

        if (b < warmup) continue;

        for (int i = 0; i < kBlockSize; ++i) {
            const double out = left[static_cast<std::size_t>(i)];
            const double diff = std::abs(out - static_cast<double>(in[static_cast<std::size_t>(i)]));

            r.peak = std::max(r.peak, std::abs(out));
            r.maxDiff = std::max(r.maxDiff, diff);
            sumOut += out * out;
            ++count;

            if (b >= blocks - 8) r.tailDiff = std::max(r.tailDiff, diff);
        }
    }

    r.outRms = std::sqrt(sumOut / static_cast<double>(std::max(1LL, count)));
    return r;
}

} // namespace

TEST_CASE("quiet signal is bit-exact at the output", "[engine][original]") {
    Rig rig;
    const auto r = runSine(rig, 0.05f, 1000.0, 64); // -26 dBFS

    CHECK(r.maxDiff == 0.0);
    CHECK(r.peak <= static_cast<double>(kCeiling));
}

TEST_CASE("output trim is the only gain below the ceiling", "[engine][original]") {
    Rig rig;
    rig.set("output", 0.6f); // -6 dB

    const auto r = runSine(rig, 0.05f, 1000.0, 64, 8); // trim ramps over 20 ms

    const double gain = std::pow(10.0, -6.0 / 20.0);
    CHECK(std::abs(r.maxDiff - 0.05 * (1.0 - gain)) < 1.0e-6);
    CHECK(std::abs(r.peak - 0.05 * gain) < 1.0e-6);
    CHECK(r.peak <= static_cast<double>(kCeiling));
}

TEST_CASE("hot input never exceeds the ceiling", "[engine][original]") {
    Rig rig;
    const auto r = runSine(rig, 2.0f, 1000.0, 64); // +6 dBFS

    CHECK(r.peak <= static_cast<double>(kCeiling) + 1.0e-6);
    CHECK(r.peak >= 0.98); // the limiter actually engaged
}

TEST_CASE("boosted trim never exceeds the ceiling", "[engine][original]") {
    Rig rig;
    rig.set("output", 1.0f); // +6 dB

    const auto r = runSine(rig, 0.5f, 1000.0, 64); // 1.0 before the trim

    CHECK(r.peak <= static_cast<double>(kCeiling) + 1.0e-6);
    CHECK(r.peak >= 0.98);
}

TEST_CASE("limiter recovers after a hot burst", "[engine][original]") {
    Rig rig;

    runSine(rig, 2.0f, 1000.0, 2);                        // hot burst
    const auto quiet = runSine(rig, 0.05f, 1000.0, 48, 8); // ~0.4 s of recovery

    // The release is 80 ms, so after 0.4 s the residual gain error must be far
    // below audibility: under 0.02 dB on the sample values.
    CHECK(quiet.tailDiff < 1.0e-3);
    CHECK(quiet.peak <= static_cast<double>(kCeiling));
}

TEST_CASE("a sustained hot burst holds the ceiling", "[engine][original]") {
    Rig rig;
    const auto r = runSine(rig, 2.0f, 1000.0, 64);

    CHECK(r.peak <= static_cast<double>(kCeiling) + 1.0e-6);
    CHECK(r.peak >= 0.98);
}

TEST_CASE("a triggered stutter stays active in the engine", "[engine][original]") {
    Rig rig;
    rig.set("mix", 1.0f);   // wet: the chain output is what we watch
    rig.set("sgate", 1.0f); // the stutter cycle is open for its whole length

    effecto::Bank bank;
    std::memset(&bank, 0, sizeof(bank));
    effecto::GestureData g;
    std::memset(&g, 0, sizeof(g));
    g.slot = 5;
    effecto::copyText(g.name, effecto::kNameLen, "TRIGGER STUTTER");
    g.modules = effecto::kModStutter;
    g.lengthBeats = 1.0f;
    bank.gestures[5] = g;
    bank.present[5] = true;
    rig.engine.setBank(bank);

    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    double phase = 0.0;
    int active = 0;
    double outPeak = 0.0;

    for (int b = 0; b < 80; ++b) {
        for (int i = 0; i < kBlockSize; ++i) {
            phase += kTwoPi * 1000.0 / kSampleRate;
            const float s = 0.25f * static_cast<float>(std::sin(phase));
            left[static_cast<std::size_t>(i)] = s;
            right[static_cast<std::size_t>(i)] = s;
        }

        if (b == 20) rig.engine.enqueueTrigger(5);

        rig.engine.process(left.data(), right.data(), kBlockSize, 120.0, -1.0, false);

        if (rig.engine.getActiveSlot() == 5) ++active;
        if (b >= 20)
            for (int i = 0; i < kBlockSize; ++i)
                outPeak = std::max(outPeak, static_cast<double>(std::abs(left[static_cast<std::size_t>(i)])));
    }

    CHECK(active > 0);
    CHECK(outPeak > 1.0e-4);
}

// ===========================================================================
// Original suite: plugin audio contracts (tools/plugin_tests)
// ===========================================================================

TEST_CASE("defaults pass the host's audio through unchanged", "[plugin][original]") {
    EffectoPlugin plugin;
    prepare(plugin);

    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    std::vector<float> in(kBlockSize, 0.0f);
    double phase = 0.0;
    double maxDiff = 0.0;

    for (int block = 0; block < 16; ++block) {
        for (int i = 0; i < kBlockSize; ++i) {
            phase += kTwoPi * 1000.0 / kSampleRate;
            const float s = 0.25f * static_cast<float>(std::sin(phase));
            left[static_cast<std::size_t>(i)] = s;
            right[static_cast<std::size_t>(i)] = s;
            in[static_cast<std::size_t>(i)] = s;
        }
        processBlock(plugin, left, right);
        for (int i = 0; i < kBlockSize; ++i)
            maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(left[static_cast<std::size_t>(i)] -
                                                                      in[static_cast<std::size_t>(i)])));
    }

    CHECK(maxDiff <= 1.0e-6);
}

TEST_CASE("defaults keep silence silent (no built-in source)", "[plugin][original]") {
    EffectoPlugin plugin;
    prepare(plugin);

    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    float peak = 0.0f;

    for (int block = 0; block < 16; ++block) {
        processBlock(plugin, left, right);
        for (int i = 0; i < kBlockSize; ++i)
            peak = std::max(peak, std::fabs(left[static_cast<std::size_t>(i)]));
    }

    CHECK(peak < 1.0e-4f);
}

TEST_CASE("a MIDI-triggered gesture processes the host's audio", "[plugin][original]") {
    EffectoPlugin plugin;
    prepare(plugin);

    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    double phase = 0.0;
    double maxDiff = 0.0;
    float peak = 0.0f;

    // Slot 18 (note 42) is FILTER CLOSE: a 2-beat filter sweep.
    for (int block = 0; block < 96; ++block) {
        std::vector<opk::Event> events;
        if (block == 0) events.push_back(noteOn(42, 0.9f));

        for (int i = 0; i < kBlockSize; ++i) {
            phase += kTwoPi * 1000.0 / kSampleRate;
            const float s = 0.25f * static_cast<float>(std::sin(phase));
            left[static_cast<std::size_t>(i)] = s;
            right[static_cast<std::size_t>(i)] = s;
        }
        std::vector<float> in = left;
        processBlock(plugin, left, right, events);

        for (int i = 0; i < kBlockSize; ++i) {
            maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(
                                           left[static_cast<std::size_t>(i)] -
                                           in[static_cast<std::size_t>(i)])));
            peak = std::max(peak, std::fabs(left[static_cast<std::size_t>(i)]));
        }
    }

    CHECK(maxDiff > 0.02);
    CHECK(peak > 0.01f);
    CHECK(peak <= 1.0f);
}

TEST_CASE("the gesture follows the host's input, not a fixed source", "[plugin][original]") {
    EffectoPlugin a;
    EffectoPlugin b;
    prepare(a);
    prepare(b);

    std::vector<float> outA;
    std::vector<float> outB;
    triggerAndCapture(a, 24, 96, outA, 1000.0); // slot 0: HALF REPEAT
    triggerAndCapture(b, 24, 96, outB, 3000.0);

    auto peak = [](const std::vector<float>& values) {
        float p = 0.0f;
        for (const float value : values) p = std::max(p, std::fabs(value));
        return p;
    };

    // Not vacuous: both renders carry audio before they are compared.
    CHECK(peak(outA) > 0.01f);
    CHECK(peak(outB) > 0.01f);
    CHECK(std::abs(correlation(outA, outB)) < 0.9);
}

TEST_CASE("a gesture on silent input stays silent", "[plugin][original]") {
    EffectoPlugin plugin;
    prepare(plugin);

    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    float peak = 0.0f;

    for (int block = 0; block < 96; ++block) {
        std::vector<opk::Event> events;
        if (block == 0) events.push_back(noteOn(24, 0.9f));
        processBlock(plugin, left, right, events);
        for (int i = 0; i < kBlockSize; ++i)
            peak = std::max(peak, std::fabs(left[static_cast<std::size_t>(i)]));
    }

    CHECK(peak < 1.0e-3f);
}

TEST_CASE("parameters survive a state round-trip", "[plugin][original][state]") {
    EffectoPlugin plugin;
    prepare(plugin);

    plugin.paramChanged(EffectoPlugin::kMix, 0.42f);
    plugin.paramChanged(EffectoPlugin::kCutoff, 4321.0f);
    plugin.paramChanged(EffectoPlugin::kSDiv, 4.0f);
    REQUIRE(plugin.setChain({"filter", "stutter", "degrade"}, {"filter"}));

    std::vector<std::byte> bytes(1 << 20);
    opk::StateWriter writer(bytes);
    plugin.saveState(writer);
    REQUIRE(writer.finalize());

    EffectoPlugin restored;
    prepare(restored);

    plugin.paramChanged(EffectoPlugin::kMix, 0.0f);
    plugin.paramChanged(EffectoPlugin::kCutoff, 200.0f);

    opk::StateReader reader(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(restored.loadState(reader));

    CHECK(restored.paramValue(EffectoPlugin::kMix) == Catch::Approx(0.42f));
    CHECK(restored.paramValue(EffectoPlugin::kCutoff) == Catch::Approx(4321.0f));
    CHECK(restored.paramValue(EffectoPlugin::kSDiv) == Catch::Approx(4.0f));
    CHECK(restored.chain() == std::vector<std::string>{"filter", "stutter", "degrade"});
    CHECK(restored.bypass() == std::vector<std::string>{"filter"});
}

TEST_CASE("the gesture bank round-trips through state and still plays", "[plugin][original][state]") {
    EffectoPlugin plugin;
    prepare(plugin);

    // Edit slot 3 the way the UI customizer would: longer, with a lane that
    // drives the stutter division to 1/32.
    auto& bank = plugin.bank();
    bank.gestures[3].lengthBeats = 3.5f;
    bank.gestures[3].laneCount = 1;
    effecto::copyText(bank.gestures[3].lanes[0].paramId, effecto::kIdLen, "sdiv");
    bank.gestures[3].lanes[0].pointCount = 2;
    bank.gestures[3].lanes[0].points[0] = effecto::LanePoint{0.0f, 1.0f, 1.0f};
    bank.gestures[3].lanes[0].points[1] = effecto::LanePoint{1.0f, 1.0f, 1.0f};
    plugin.engine().setBank(bank);

    std::vector<std::byte> bytes(1 << 20);
    opk::StateWriter writer(bytes);
    plugin.saveState(writer);
    REQUIRE(writer.finalize());

    EffectoPlugin restored;
    prepare(restored);
    opk::StateReader reader(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(restored.loadState(reader));

    CHECK(restored.bank().present[3]);
    CHECK(restored.bank().gestures[3].lengthBeats == Catch::Approx(3.5f));
    CHECK(restored.bank().gestures[3].laneCount == 1);
    CHECK(std::string(restored.bank().gestures[3].lanes[0].paramId) == "sdiv");
    CHECK(restored.bank().gestures[3].lanes[0].pointCount == 2);
    CHECK(restored.bank().gestures[3].lanes[0].points[0].v == Catch::Approx(1.0f));
    CHECK(restored.bank().gestures[3].lanes[0].points[1].t == Catch::Approx(1.0f));

    // The restored bank is live: triggering slot 3 changes the audio.
    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    float peak = 0.0f;
    for (int block = 0; block < 32; ++block) {
        std::vector<opk::Event> events;
        if (block == 0) events.push_back(noteOn(27, 0.9f)); // slot 3
        for (int i = 0; i < kBlockSize; ++i) {
            left[static_cast<std::size_t>(i)] = 0.2f * std::sin(0.1f * static_cast<float>(i));
            right[static_cast<std::size_t>(i)] = left[static_cast<std::size_t>(i)];
        }
        processBlock(restored, left, right, events);
        for (int i = 0; i < kBlockSize; ++i)
            peak = std::max(peak, std::fabs(left[static_cast<std::size_t>(i)]));
    }
    CHECK(peak > 1.0e-4f);
}

// ===========================================================================
// OPK additions: parameter surface, determinism, extremes, block sizes
// ===========================================================================

TEST_CASE("parameter surface matches the generated schema", "[plugin][opk]") {
    EffectoPlugin plugin;
    REQUIRE(plugin.params().size() == EffectoPlugin::kNumParams);
    REQUIRE(opk::generated::kEffectoParams.size() ==
            static_cast<std::size_t>(EffectoPlugin::kNumParams));

    std::vector<std::uint64_t> stableIds;
    for (int i = 0; i < plugin.params().size(); ++i) {
        const opk::ParamInfo& info = plugin.params().info(i);
        CHECK(info.id == opk::generated::kEffectoParams[static_cast<std::size_t>(i)].id);
        CHECK(info.defaultValue ==
              opk::generated::kEffectoParams[static_cast<std::size_t>(i)].defaultValue);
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

TEST_CASE("parameter ranges and defaults match the JUCE processor", "[plugin][opk]") {
    EffectoPlugin plugin;
    const auto& params = plugin.params();

    CHECK(params.info(EffectoPlugin::kSDiv).max == 4.0f);
    CHECK(params.info(EffectoPlugin::kSDiv).defaultValue == 2.0f);
    CHECK(params.info(EffectoPlugin::kCutoff).min == 20.0f);
    CHECK(params.info(EffectoPlugin::kCutoff).max == 20000.0f);
    CHECK(params.info(EffectoPlugin::kCutoff).defaultValue == 12000.0f);
    CHECK(params.info(EffectoPlugin::kResonance).min == 0.71f);
    CHECK(params.info(EffectoPlugin::kResonance).max == 8.0f);
    CHECK(params.info(EffectoPlugin::kOutput).min == -24.0f);
    CHECK(params.info(EffectoPlugin::kOutput).max == 6.0f);
    CHECK(params.info(EffectoPlugin::kGSeed).max == 999.0f);
    CHECK(params.info(EffectoPlugin::kSync).defaultValue == 1.0f);
    CHECK(params.info(EffectoPlugin::kMidiThru).defaultValue == 1.0f);
}

TEST_CASE("paramChanged clamps, ignores NaN and paramValue reads back", "[plugin][opk]") {
    EffectoPlugin plugin;

    plugin.paramChanged(EffectoPlugin::kBits, 99.0f);
    CHECK(plugin.paramValue(EffectoPlugin::kBits) == 16.0f);

    const float previous = plugin.paramValue(EffectoPlugin::kCutoff);
    plugin.paramChanged(EffectoPlugin::kCutoff, std::numeric_limits<float>::quiet_NaN());
    CHECK(plugin.paramValue(EffectoPlugin::kCutoff) == previous);

    // A ParamValue event carries a normalised value and is denormalised.
    EffectoPlugin automation;
    prepare(automation);
    opk::Event event;
    event.type = opk::EventType::ParamValue;
    event.param = EffectoPlugin::kCutoff;
    event.value = automation.params().normalise(EffectoPlugin::kCutoff, 1000.0f);
    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    processBlock(automation, left, right, {event});
    CHECK(automation.paramValue(EffectoPlugin::kCutoff) == Catch::Approx(1000.0f));
}

TEST_CASE("two instances render bit-identical output", "[plugin][opk][determinism]") {
    EffectoPlugin a;
    EffectoPlugin b;
    prepare(a);
    prepare(b);

    const Render ra = render(a, 32, 24);
    const Render rb = render(b, 32, 24);
    CHECK(ra.finite);
    CHECK(ra.hash == rb.hash);
    CHECK(ra.peak == rb.peak);
}

TEST_CASE("extreme parameter values stay finite and bounded", "[plugin][opk][extremes]") {
    EffectoPlugin plugin;
    prepare(plugin);

    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < EffectoPlugin::kNumParams; ++i) {
            const opk::ParamInfo& info = plugin.params().info(i);
            plugin.paramChanged(i, pass == 0 ? info.min : info.max);
        }
        const Render result = render(plugin, 16, 24);
        CHECK(result.finite);
        CHECK(result.peak <= kCeiling + 1.0e-4f);
    }
}

TEST_CASE("large, tiny and zero-size blocks are handled", "[plugin][opk]") {
    EffectoPlugin plugin;
    prepare(plugin);

    for (const int size : {1, 17, 4096}) {
        std::vector<float> left(static_cast<std::size_t>(size), 0.1f);
        std::vector<float> right(static_cast<std::size_t>(size), 0.1f);
        processBlock(plugin, left, right, {noteOn(24, 0.9f)});
        bool finite = true;
        for (int i = 0; i < size; ++i)
            finite = finite && std::isfinite(left[static_cast<std::size_t>(i)]);
        CHECK(finite);
    }

    std::vector<float> empty;
    float* channels[2] = {empty.data(), empty.data()};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    plugin.process(context, opk::AudioBlock{channels, 2, 0}, {});
    SUCCEED("zero-size block does not crash");
}

TEST_CASE("mono host output is rendered", "[plugin][opk]") {
    EffectoPlugin plugin;
    prepare(plugin);

    std::vector<float> mono(kBlockSize, 0.0f);
    float* channels[1] = {mono.data()};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    const opk::Event event = noteOn(24, 0.9f);
    for (int block = 0; block < 8; ++block) {
        for (auto& sample : mono) sample = 0.2f;
        plugin.process(context, opk::AudioBlock{channels, 1, kBlockSize},
                       std::span<const opk::Event>(&event, block == 0 ? 1 : 0));
    }

    bool finite = true;
    for (const float value : mono) finite = finite && std::isfinite(value);
    CHECK(finite);
}

TEST_CASE("meters publish input and output levels", "[plugin][opk]") {
    EffectoPlugin plugin;
    prepare(plugin);
    render(plugin, 8, 24);

    bool any = false;
    for (int i = 0; i < plugin.meters().size(); ++i) {
        any = any || plugin.meters().value(i) > plugin.meters().info(i).min;
    }
    CHECK(any);
}

TEST_CASE("the filter response curve follows cutoff", "[plugin][opk]") {
    EffectoPlugin plugin;
    prepare(plugin);

    REQUIRE(plugin.response() != nullptr);
    CHECK(plugin.response()->pointCount() > 0);

    plugin.paramChanged(EffectoPlugin::kCutoff, 20000.0f);
    std::vector<float> left(kBlockSize, 0.0f);
    std::vector<float> right(kBlockSize, 0.0f);
    processBlock(plugin, left, right);

    float openAtMid = 0.0f;
    for (int i = 0; i < plugin.response()->pointCount(); ++i) {
        if (plugin.response()->frequency(i) >= 900.0f) {
            openAtMid = plugin.response()->gainDb(i);
            break;
        }
    }

    plugin.paramChanged(EffectoPlugin::kCutoff, 200.0f);
    processBlock(plugin, left, right);

    float closedAtMid = 0.0f;
    for (int i = 0; i < plugin.response()->pointCount(); ++i) {
        if (plugin.response()->frequency(i) >= 900.0f) {
            closedAtMid = plugin.response()->gainDb(i);
            break;
        }
    }

    CHECK(closedAtMid < openAtMid - 6.0f);
}

TEST_CASE("trigger quantize delays the pad until the grid line", "[plugin][opk]") {
    EffectoPlugin plugin;
    prepare(plugin);
    plugin.paramChanged(EffectoPlugin::kTriggerQuantize, 1.0f); // 1/4 beat

    std::vector<float> left(kBlockSize, 0.01f);
    std::vector<float> right(kBlockSize, 0.01f);

    double ppq = 0.01;
    bool activeImmediately = false;
    bool activeLater = false;

    for (int block = 0; block < 40; ++block) {
        std::vector<opk::Event> events;
        if (block == 0) events.push_back(noteOn(24, 0.9f));
        processBlock(plugin, left, right, events, 120.0, ppq, true);
        ppq += static_cast<double>(kBlockSize) / kSampleRate * 2.0; // 120 BPM

        if (block == 0 && plugin.engine().getActiveSlot() == 0) activeImmediately = true;
        if (block > 2 && plugin.engine().getActiveSlot() == 0) activeLater = true;
    }

    CHECK_FALSE(activeImmediately);
    CHECK(activeLater);
}

TEST_CASE("every factory gesture alters the audio and stays bounded", "[plugin][opk][bank]") {
    for (int slot = 0; slot < effecto::kSlots; ++slot) {
        EffectoPlugin dryPlugin;
        prepare(dryPlugin);
        const Render dry = render(dryPlugin, 96, -1);

        EffectoPlugin triggered;
        prepare(triggered);
        const Render wet = render(triggered, 96, 24 + slot);

        INFO("slot " << slot);
        CHECK(wet.finite);
        CHECK(wet.peak <= kCeiling + 1.0e-4f);
        CHECK(wet.hash != dry.hash);
    }
}

TEST_CASE("the factory bank has all 24 pads and the original chain order", "[plugin][opk]") {
    EffectoPlugin plugin;
    for (int slot = 0; slot < effecto::kSlots; ++slot) CHECK(plugin.bank().present[slot]);

    REQUIRE(plugin.chain().size() == 7);
    CHECK(plugin.chain()[0] == "stutter");
    CHECK(plugin.chain()[6] == "drop");
}

TEST_CASE("UI actions trigger, stop and restore the factory bank", "[plugin][opk]") {
    EffectoPlugin plugin;
    prepare(plugin);

    std::vector<float> left(kBlockSize, 0.2f);
    std::vector<float> right(kBlockSize, 0.2f);

    plugin.uiAction("trigger.0", "");
    for (int block = 0; block < 4; ++block) processBlock(plugin, left, right);
    CHECK(plugin.engine().getActiveSlot() == 0);

    plugin.uiAction("stop.0", "");
    for (int block = 0; block < 64; ++block) processBlock(plugin, left, right);
    CHECK(plugin.engine().getActiveSlot() == -1);

    plugin.bank().present[7] = false;
    plugin.uiAction("bank.factory", "");
    CHECK(plugin.bank().present[7]);
}
