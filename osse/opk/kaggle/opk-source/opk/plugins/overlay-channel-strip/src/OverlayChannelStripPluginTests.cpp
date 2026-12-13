// Host-free tests for the Overlay Channel Strip OPK port (slice 1): EQ render
// determinism, audibility, parameter response, extreme values and state.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "OverlayChannelStripPlugin.h"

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

Render render(opk::plugins::OverlayChannelStripPlugin& plugin, int blocks = 8) {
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

TEST_CASE("channel strip render is deterministic", "[strip]") {
    opk::plugins::OverlayChannelStripPlugin a;
    opk::plugins::OverlayChannelStripPlugin b;
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("channel strip render is finite and audible", "[strip]") {
    opk::plugins::OverlayChannelStripPlugin plugin;
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 1.0e-4f);
    CHECK(result.peak < 32.0f);
}

TEST_CASE("EQ gain changes the render", "[strip]") {
    opk::plugins::OverlayChannelStripPlugin a;
    opk::plugins::OverlayChannelStripPlugin b;
    b.paramChanged(opk::plugins::OverlayChannelStripPlugin::kLowGain, 12.0f);
    b.paramChanged(opk::plugins::OverlayChannelStripPlugin::kHighGain, -12.0f);
    CHECK(render(a).hash != render(b).hash);
}

TEST_CASE("console voicing changes the render", "[strip]") {
    opk::plugins::OverlayChannelStripPlugin a;
    opk::plugins::OverlayChannelStripPlugin b;
    b.paramChanged(opk::plugins::OverlayChannelStripPlugin::kEqMode, 3.0f);
    CHECK(render(a).hash != render(b).hash);
}

TEST_CASE("extreme parameter values stay finite", "[strip]") {
    for (int p = 0; p < opk::plugins::OverlayChannelStripPlugin::kNumParams; ++p) {
        opk::plugins::OverlayChannelStripPlugin plugin;
        plugin.paramChanged(p, plugin.params().info(p).max);
        const Render result = render(plugin, 2);
        INFO("parameter " << p);
        CHECK(result.finite);
        CHECK(result.peak < 100.0f);
    }
}

TEST_CASE("channel strip programs recall presets", "[strip][presets]") {
    using Plugin = opk::plugins::OverlayChannelStripPlugin;
    Plugin plugin;
    REQUIRE(plugin.numPrograms() >= 2);
    CHECK(std::string(plugin.programName(0)) == "Init");

    plugin.setProgram(1);
    CHECK(plugin.currentProgram() == 1);
    CHECK(plugin.paramValue(Plugin::kEqOn) == Catch::Approx(1.0f));
    CHECK(plugin.paramValue(Plugin::kHpfOn) == Catch::Approx(1.0f));

    plugin.setProgram(0);
    CHECK(plugin.paramValue(Plugin::kEqOn) == Catch::Approx(0.0f));
}

TEST_CASE("channel strip state round-trips parameters", "[strip][state]") {
    opk::plugins::OverlayChannelStripPlugin source;
    source.paramChanged(opk::plugins::OverlayChannelStripPlugin::kLowGain, 7.5f);
    source.paramChanged(opk::plugins::OverlayChannelStripPlugin::kOutput, -6.0f);

    std::array<std::byte, 4096> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    opk::plugins::OverlayChannelStripPlugin destination;
    REQUIRE(destination.loadState(reader));
    CHECK(destination.paramValue(opk::plugins::OverlayChannelStripPlugin::kLowGain) ==
          Catch::Approx(7.5f));
    CHECK(destination.paramValue(opk::plugins::OverlayChannelStripPlugin::kOutput) ==
          Catch::Approx(-6.0f));
}
