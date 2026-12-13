// Host-free tests for the Temporal Delay OPK port.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "TemporalDelayPlugin.h"

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;
constexpr int kBlocks = 16;

struct Render {
    std::uint64_t hash = 1469598103934665603ull;
    bool finite = true;
    float peak = 0.0f;
    std::array<double, kBlocks> blockEnergy{};
};

void hashFloat(std::uint64_t& hash, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; ++i) {
        hash ^= (bits >> (8 * i)) & 0xFFu;
        hash *= 1099511628211ull;
    }
}

void configure(opk::plugins::TemporalDelayPlugin& plugin) {
    plugin.paramChanged(opk::plugins::TemporalDelayPlugin::kTimeMs, 50.0f);
    plugin.paramChanged(opk::plugins::TemporalDelayPlugin::kFeedback, 0.4f);
    plugin.paramChanged(opk::plugins::TemporalDelayPlugin::kMix, 0.5f);
}

Render render(opk::plugins::TemporalDelayPlugin& plugin) {
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    Render result;

    for (int block = 0; block < kBlocks; ++block) {
        for (int i = 0; i < kBlockSize; ++i) {
            const int n = block * kBlockSize + i;
            const float t = static_cast<float>(n / kSampleRate);
            const float input = block < 4 ? 0.2f * std::sin(2.0f * 3.14159265f * 440.0f * t) : 0.0f;
            left[static_cast<std::size_t>(i)] = input;
            right[static_cast<std::size_t>(i)] = input;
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
                result.blockEnergy[static_cast<std::size_t>(block)] +=
                    static_cast<double>(std::fabs(sample));
                hashFloat(result.hash, sample);
            }
        }
    }
    return result;
}

} // namespace

TEST_CASE("temporal delay render is deterministic", "[temporal]") {
    opk::plugins::TemporalDelayPlugin a;
    opk::plugins::TemporalDelayPlugin b;
    configure(a);
    configure(b);
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("temporal delay echoes after input stops", "[temporal]") {
    opk::plugins::TemporalDelayPlugin plugin;
    configure(plugin);
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 1e-4f);
    double tail = 0.0;
    for (int block = 12; block < kBlocks; ++block)
        tail += result.blockEnergy[static_cast<std::size_t>(block)];
    CHECK(tail > 1e-4); // echo arrives once the delay time has glided down
}

TEST_CASE("mix zero passes the dry signal", "[temporal]") {
    opk::plugins::TemporalDelayPlugin plugin;
    plugin.paramChanged(opk::plugins::TemporalDelayPlugin::kMix, 0.0f);
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});

    std::vector<float> left(kBlockSize, 0.25f);
    std::vector<float> right(kBlockSize, -0.5f);
    float* channels[2] = {left.data(), right.data()};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlockSize;
    plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, {});

    for (int i = 0; i < kBlockSize; ++i) {
        REQUIRE(left[static_cast<std::size_t>(i)] == Catch::Approx(0.25f).margin(1e-6f));
        REQUIRE(right[static_cast<std::size_t>(i)] == Catch::Approx(-0.5f).margin(1e-6f));
    }
}

TEST_CASE("delay time changes the render", "[temporal]") {
    opk::plugins::TemporalDelayPlugin a;
    opk::plugins::TemporalDelayPlugin b;
    configure(a);
    configure(b);
    b.paramChanged(opk::plugins::TemporalDelayPlugin::kTimeMs, 300.0f);
    CHECK(render(a).hash != render(b).hash);
}

TEST_CASE("extreme parameter values stay finite", "[temporal]") {
    for (int p = 0; p < opk::plugins::TemporalDelayPlugin::kNumParams; ++p) {
        opk::plugins::TemporalDelayPlugin plugin;
        plugin.paramChanged(p, plugin.params().info(p).max);
        const Render result = render(plugin);
        INFO("parameter " << p);
        CHECK(result.finite);
    }
}

TEST_CASE("temporal delay state round-trips parameters", "[temporal][state]") {
    opk::plugins::TemporalDelayPlugin source;
    source.paramChanged(opk::plugins::TemporalDelayPlugin::kFeedback, 0.7f);
    source.paramChanged(opk::plugins::TemporalDelayPlugin::kTimeMs, 123.0f);

    std::array<std::byte, 512> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    opk::plugins::TemporalDelayPlugin destination;
    REQUIRE(destination.loadState(reader));
    CHECK(destination.paramValue(opk::plugins::TemporalDelayPlugin::kFeedback) ==
          Catch::Approx(0.7f));
    CHECK(destination.paramValue(opk::plugins::TemporalDelayPlugin::kTimeMs) ==
          Catch::Approx(123.0f));
}
