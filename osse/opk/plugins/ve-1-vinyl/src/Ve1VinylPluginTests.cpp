// Host-free tests for the VE-1 Vinyl OPK port: determinism, audibility,
// parameter dispatch and state round-trip.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "Ve1VinylPlugin.h"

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

Render render(opk::plugins::Ve1VinylPlugin& plugin, int blocks = 8) {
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

TEST_CASE("vinyl render is deterministic", "[vinyl]") {
    opk::plugins::Ve1VinylPlugin a;
    opk::plugins::Ve1VinylPlugin b;
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("vinyl render is finite and audible", "[vinyl]") {
    opk::plugins::Ve1VinylPlugin plugin;
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 1e-4f);
    CHECK(result.peak <= 1.0f); // safety limiter at -0.1 dBFS
}

TEST_CASE("drive changes the render", "[vinyl]") {
    opk::plugins::Ve1VinylPlugin a;
    opk::plugins::Ve1VinylPlugin b;
    b.paramChanged(opk::plugins::Ve1VinylPlugin::kDrive, 100.0f);
    CHECK(render(a).hash != render(b).hash);
}

TEST_CASE("extreme parameter values stay finite", "[vinyl]") {
    for (int p = 0; p < opk::plugins::Ve1VinylPlugin::kNumParams; ++p) {
        opk::plugins::Ve1VinylPlugin plugin;
        plugin.paramChanged(p, plugin.params().info(p).max);
        const Render result = render(plugin, 2);
        INFO("parameter " << p);
        CHECK(result.finite);
        CHECK(result.peak <= 1.0f);
    }
}

TEST_CASE("stylus tracing changes the render", "[vinyl][tracing]") {
    opk::plugins::Ve1VinylPlugin a;
    opk::plugins::Ve1VinylPlugin b;
    b.paramChanged(opk::plugins::Ve1VinylPlugin::kTracing, 100.0f);
    b.paramChanged(opk::plugins::Ve1VinylPlugin::kTipRadius, 25.0f);
    const Render plain = render(a);
    const Render traced = render(b);
    CHECK(traced.finite);
    CHECK(traced.peak <= 1.0f);
    CHECK(plain.hash != traced.hash);
}

TEST_CASE("vinyl state round-trips parameters", "[vinyl][state]") {
    opk::plugins::Ve1VinylPlugin source;
    source.paramChanged(opk::plugins::Ve1VinylPlugin::kDrive, 42.0f);
    source.paramChanged(opk::plugins::Ve1VinylPlugin::kGain, -6.0f);

    std::array<std::byte, 512> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    opk::plugins::Ve1VinylPlugin destination;
    REQUIRE(destination.loadState(reader));
    CHECK(destination.paramValue(opk::plugins::Ve1VinylPlugin::kDrive) == Catch::Approx(42.0f));
    CHECK(destination.paramValue(opk::plugins::Ve1VinylPlugin::kGain) == Catch::Approx(-6.0f));
}
