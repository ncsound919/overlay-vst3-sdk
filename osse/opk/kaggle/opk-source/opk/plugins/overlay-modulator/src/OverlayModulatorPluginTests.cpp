// Host-free tests for the Overlay Modulator OPK port (slice 1): determinism,
// audibility, parameter dispatch, extreme values and state round-trip.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "OverlayModulatorPlugin.h"

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;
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

Render render(opk::plugins::OverlayModulatorPlugin& plugin, int blocks = 8) {
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    Render result;

    for (int block = 0; block < blocks; ++block) {
        for (int i = 0; i < kBlockSize; ++i) {
            const float t = static_cast<float>((block * kBlockSize + i) / kSampleRate);
            left[static_cast<std::size_t>(i)] = 0.25f * std::sin(2.0f * kPi * 220.0f * t);
            right[static_cast<std::size_t>(i)] = 0.25f * std::sin(2.0f * kPi * 330.0f * t);
        }

        float* channels[2] = {left.data(), right.data()};
        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = kBlockSize;
        plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, {});

        for (int i = 0; i < kBlockSize; ++i) {
            for (const float sample :
                 {left[static_cast<std::size_t>(i)], right[static_cast<std::size_t>(i)]}) {
                result.finite = result.finite && std::isfinite(sample);
                result.peak = std::max(result.peak, std::fabs(sample));
                hashFloat(result.hash, sample);
            }
        }
    }
    return result;
}

} // namespace

TEST_CASE("modulator render is deterministic", "[modulator]") {
    opk::plugins::OverlayModulatorPlugin a;
    opk::plugins::OverlayModulatorPlugin b;
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("modulator render is finite and audible", "[modulator]") {
    opk::plugins::OverlayModulatorPlugin plugin;
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 1.0e-4f);
    CHECK(result.peak < 32.0f);
}

TEST_CASE("enabling an effect changes the render", "[modulator]") {
    opk::plugins::OverlayModulatorPlugin a;
    opk::plugins::OverlayModulatorPlugin b;
    b.paramChanged(opk::plugins::OverlayModulatorPlugin::kRingOn, 1.0f);
    b.paramChanged(opk::plugins::OverlayModulatorPlugin::kPhaserOn, 1.0f);
    b.paramChanged(opk::plugins::OverlayModulatorPlugin::kTremOn, 1.0f);
    CHECK(render(a).hash != render(b).hash);
}

TEST_CASE("extreme parameter values stay finite", "[modulator]") {
    for (int p = 0; p < opk::plugins::OverlayModulatorPlugin::kNumParams; ++p) {
        opk::plugins::OverlayModulatorPlugin plugin;
        plugin.paramChanged(p, plugin.params().info(p).max);
        const Render result = render(plugin, 2);
        INFO("parameter " << p);
        CHECK(result.finite);
        CHECK(result.peak < 100.0f);
    }
}

TEST_CASE("modulator state round-trips parameters", "[modulator][state]") {
    opk::plugins::OverlayModulatorPlugin source;
    source.paramChanged(opk::plugins::OverlayModulatorPlugin::kRingFreq, 440.0f);
    source.paramChanged(opk::plugins::OverlayModulatorPlugin::kOutput, -6.0f);

    std::array<std::byte, 4096> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    opk::plugins::OverlayModulatorPlugin destination;
    REQUIRE(destination.loadState(reader));
    CHECK(destination.paramValue(opk::plugins::OverlayModulatorPlugin::kRingFreq) ==
          Catch::Approx(440.0f));
    CHECK(destination.paramValue(opk::plugins::OverlayModulatorPlugin::kOutput) ==
          Catch::Approx(-6.0f));
}

TEST_CASE("shaper curve state round-trips", "[modulator][shapers][state]") {
    opk::plugins::OverlayModulatorPlugin source;
    source.setCurveText(0, "CV1|2|0,0,0|1,1,0");

    std::array<std::byte, 8192> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    opk::plugins::OverlayModulatorPlugin destination;
    REQUIRE(destination.loadState(reader));
    CHECK(destination.curveText(0) == source.curveText(0));
}

TEST_CASE("shaper curve changes the render", "[modulator][shapers]") {
    opk::plugins::OverlayModulatorPlugin a;
    opk::plugins::OverlayModulatorPlugin b;
    a.paramChanged(opk::plugins::OverlayModulatorPlugin::kShVolOn, 1.0f);
    b.paramChanged(opk::plugins::OverlayModulatorPlugin::kShVolOn, 1.0f);
    b.setCurveText(0, "CV1|2|0,0,0|1,1,0");
    CHECK(render(a).hash != render(b).hash);
}

TEST_CASE("curve UI action updates the state", "[modulator][shapers][ui]") {
    opk::plugins::OverlayModulatorPlugin plugin;
    const std::string state = plugin.uiAction("setCurve", "0|CV1|2|0,0,0|1,1,0");
    CHECK_FALSE(state.empty());
    CHECK(state.find("CV1|2|0,0,0|1,1,0") != std::string::npos);
    CHECK(plugin.curveText(0) == "CV1|2|0,0,0|1,1,0");
}

TEST_CASE("MIDI note-on retriggers the shaper", "[modulator][shapers]") {
    using Plugin = opk::plugins::OverlayModulatorPlugin;
    Plugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    plugin.paramChanged(Plugin::kShVolOn, 1.0f);
    plugin.paramChanged(Plugin::kTrigMode, 1.0f); // MIDI

    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);

    const auto run = [&](int blocks, bool noteOn) {
        for (int block = 0; block < blocks; ++block) {
            std::fill(left.begin(), left.end(), 0.0f);
            std::fill(right.begin(), right.end(), 0.0f);
            float* channels[2] = {left.data(), right.data()};

            opk::EventList events;
            if (noteOn && block == 0) {
                opk::Event event;
                event.type = opk::EventType::NoteOn;
                event.note = 60;
                event.value = 0.8f;
                event.sampleOffset = 0;
                events.add(event);
            }

            opk::ProcessContext context;
            context.sampleRate = kSampleRate;
            context.maxBlockSize = kBlockSize;
            plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, events.view());
        }
    };

    run(30, false); // let the free clock advance
    const float before = plugin.shaperPhase(0);
    run(1, true); // note-on at block start resets the phase
    const float after = plugin.shaperPhase(0);

    CHECK(before > 0.5f);
    CHECK(after < 0.05f);
}
