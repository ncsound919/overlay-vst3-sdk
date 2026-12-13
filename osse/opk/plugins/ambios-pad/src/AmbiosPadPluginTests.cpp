// Host-free tests for the Ambios Pad OPK port: determinism, note rendering,
// release behaviour, parameter response and state round-trip.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "AmbiosPadPlugin.h"

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;
constexpr int kBlocks = 8;

struct Render {
    std::uint64_t hash = 1469598103934665603ull;
    bool finite = true;
    float peak = 0.0f;
    std::array<float, kBlocks> blockPeaks{};
};

void hashFloat(std::uint64_t& hash, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; ++i) {
        hash ^= (bits >> (8 * i)) & 0xFFu;
        hash *= 1099511628211ull;
    }
}

Render render(opk::plugins::AmbiosPadPlugin& plugin, bool noteOff = true) {
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    Render result;

    for (int block = 0; block < kBlocks; ++block) {
        opk::EventList events;
        if (block == 0) {
            opk::Event noteOn;
            noteOn.type = opk::EventType::NoteOn;
            noteOn.note = 60;
            noteOn.value = 0.8f;
            CHECK(events.add(noteOn));
        }
        if (block == 3 && noteOff) {
            opk::Event noteOffEvent;
            noteOffEvent.type = opk::EventType::NoteOff;
            noteOffEvent.note = 60;
            CHECK(events.add(noteOffEvent));
        }

        float* channels[2] = {left.data(), right.data()};
        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = kBlockSize;
        plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, events.view());

        for (int i = 0; i < kBlockSize; ++i) {
            for (const float sample :
                 {left[static_cast<std::size_t>(i)], right[static_cast<std::size_t>(i)]}) {
                result.finite = result.finite && std::isfinite(sample);
                result.peak = std::max(result.peak, std::fabs(sample));
                result.blockPeaks[static_cast<std::size_t>(block)] =
                    std::max(result.blockPeaks[static_cast<std::size_t>(block)], std::fabs(sample));
                hashFloat(result.hash, sample);
            }
        }
    }
    return result;
}

} // namespace

TEST_CASE("pad render is deterministic", "[ambios]") {
    opk::plugins::AmbiosPadPlugin a;
    opk::plugins::AmbiosPadPlugin b;
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("pad note produces finite audible output", "[ambios]") {
    opk::plugins::AmbiosPadPlugin plugin;
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 1e-4f);
}

TEST_CASE("pad release decays after note off", "[ambios]") {
    opk::plugins::AmbiosPadPlugin plugin;
    plugin.paramChanged(opk::plugins::AmbiosPadPlugin::kRelease, 0.05f);
    const Render result = render(plugin, true);
    CHECK(result.finite);
    CHECK(result.blockPeaks[7] < result.blockPeaks[2]);
}

TEST_CASE("morph changes the render", "[ambios]") {
    opk::plugins::AmbiosPadPlugin a;
    opk::plugins::AmbiosPadPlugin b;
    b.paramChanged(opk::plugins::AmbiosPadPlugin::kMorph, 0.9f);
    CHECK(render(a).hash != render(b).hash);
}

TEST_CASE("extreme parameter values stay finite", "[ambios]") {
    for (int p = 0; p < opk::plugins::AmbiosPadPlugin::kNumParams; ++p) {
        opk::plugins::AmbiosPadPlugin plugin;
        plugin.paramChanged(p, plugin.params().info(p).max);
        const Render result = render(plugin);
        INFO("parameter " << p);
        CHECK(result.finite);
    }
}

TEST_CASE("pad state round-trips parameters", "[ambios][state]") {
    opk::plugins::AmbiosPadPlugin source;
    source.paramChanged(opk::plugins::AmbiosPadPlugin::kAttack, 4.0f);
    source.paramChanged(opk::plugins::AmbiosPadPlugin::kMorph, 0.75f);

    std::array<std::byte, 512> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    opk::plugins::AmbiosPadPlugin destination;
    REQUIRE(destination.loadState(reader));
    CHECK(destination.paramValue(opk::plugins::AmbiosPadPlugin::kAttack) == Catch::Approx(4.0f));
    CHECK(destination.paramValue(opk::plugins::AmbiosPadPlugin::kMorph) == Catch::Approx(0.75f));
}
