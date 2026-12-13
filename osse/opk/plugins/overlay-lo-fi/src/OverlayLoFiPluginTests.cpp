// Host-free tests for the Overlay Lo-Fi OPK port: deterministic render,
// finite/audible output, neutral passthrough, parameter extremes, the real MP3
// codec path and state round-trip.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "OverlayLoFiPlugin.h"

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 256;
constexpr float kPi = 3.14159265358979323846f;

using opk::plugins::OverlayLoFiPlugin;
using opk::plugins::Param;

void set(OverlayLoFiPlugin& plugin, Param param, float value) {
    plugin.paramChanged(static_cast<opk::ParamIndex>(param), value);
}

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

Render render(OverlayLoFiPlugin& plugin, int blocks = 8) {
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    float* channels[2] = {left.data(), right.data()};

    Render result;
    double phase = 0.0;
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlockSize;

    for (int block = 0; block < blocks; ++block) {
        for (int i = 0; i < kBlockSize; ++i) {
            const float dry = 0.4f * std::sin(static_cast<float>(phase));
            left[static_cast<std::size_t>(i)] = dry;
            right[static_cast<std::size_t>(i)] = dry * 0.8f;
            phase += 2.0 * kPi * 220.0 / kSampleRate;
            if (phase > 2.0 * kPi) phase -= 2.0 * kPi;
        }

        const opk::AudioBlock audio{channels, 2, kBlockSize};
        plugin.process(context, audio, {});

        for (int i = 0; i < kBlockSize; ++i) {
            for (int ch = 0; ch < 2; ++ch) {
                const float value = channels[ch][i];
                result.finite = result.finite && std::isfinite(value);
                result.peak = std::max(result.peak, std::abs(value));
                hashFloat(result.hash, value);
            }
        }
    }
    return result;
}

void makeNeutral(OverlayLoFiPlugin& plugin) {
    for (const Param param : {opk::plugins::kNoiseOn, opk::plugins::kWobbleOn,
                              opk::plugins::kDistortOn, opk::plugins::kSatOn,
                              opk::plugins::kDigitalOn, opk::plugins::kSpaceOn,
                              opk::plugins::kMagneticOn, opk::plugins::kEchoOn,
                              opk::plugins::kDriftOn, opk::plugins::kEqOn}) {
        set(plugin, param, 0.0f);
    }
    set(plugin, opk::plugins::kMagnitude, 1.0f);
    set(plugin, opk::plugins::kWidth, 1.0f);
    set(plugin, opk::plugins::kWidthIn, 1.0f);
    set(plugin, opk::plugins::kCompress, 0.0f);
    set(plugin, opk::plugins::kClip, 0.0f);
    set(plugin, opk::plugins::kInputGain, 0.0f);
    set(plugin, opk::plugins::kOutput, 0.0f);
}

TEST_CASE("Overlay Lo-Fi renders finite audible stereo", "[overlay-lo-fi]") {
    OverlayLoFiPlugin plugin;
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 0.001f);
}

TEST_CASE("Overlay Lo-Fi is deterministic", "[overlay-lo-fi]") {
    OverlayLoFiPlugin a;
    OverlayLoFiPlugin b;
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("Overlay Lo-Fi neutral settings pass audio through", "[overlay-lo-fi]") {
    OverlayLoFiPlugin plugin;
    makeNeutral(plugin);
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});

    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    for (int i = 0; i < kBlockSize; ++i) {
        left[static_cast<std::size_t>(i)] =
            0.5f * std::sin(2.0f * kPi * 330.0f * static_cast<float>(i) / 48000.0f);
        right[static_cast<std::size_t>(i)] = -0.25f * left[static_cast<std::size_t>(i)];
    }
    const std::vector<float> dryLeft = left;
    const std::vector<float> dryRight = right;

    float* channels[2] = {left.data(), right.data()};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlockSize;
    plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, {});

    for (int i = 0; i < kBlockSize; ++i) {
        CHECK(left[static_cast<std::size_t>(i)] ==
              Catch::Approx(dryLeft[static_cast<std::size_t>(i)]).margin(1.0e-6f));
        CHECK(right[static_cast<std::size_t>(i)] ==
              Catch::Approx(dryRight[static_cast<std::size_t>(i)]).margin(1.0e-6f));
    }
}

TEST_CASE("Overlay Lo-Fi stays finite at parameter extremes", "[overlay-lo-fi]") {
    for (const bool useMax : {true, false}) {
        OverlayLoFiPlugin plugin;
        for (int i = 0; i < opk::plugins::kNumParams; ++i) {
            const auto& info = plugin.params().info(i);
            plugin.paramChanged(i, useMax ? info.max : info.min);
        }
        const Render result = render(plugin, 4);
        CHECK(result.finite);
    }
}

TEST_CASE("Overlay Lo-Fi real MP3 codec path is finite", "[overlay-lo-fi]") {
    OverlayLoFiPlugin plugin;
    set(plugin, opk::plugins::kMagneticOn, 1.0f);
    set(plugin, opk::plugins::kMagneticMode, 1.0f);   // Codec
    set(plugin, opk::plugins::kCodecAlgorithm, 1.0f); // MP3
    set(plugin, opk::plugins::kCodecMix, 1.0f);
    set(plugin, opk::plugins::kMagneticMix, 1.0f);
    set(plugin, opk::plugins::kCodecQuality, 0.6f);
    set(plugin, opk::plugins::kCodecDropouts, 0.0f);
    const Render result = render(plugin, 8);
    CHECK(result.finite);
    CHECK(result.peak > 0.0f);
}

TEST_CASE("Overlay Lo-Fi state round-trips", "[overlay-lo-fi]") {
    OverlayLoFiPlugin plugin;
    const float saved = plugin.paramValue(opk::plugins::kWobbleRate);

    std::array<std::byte, 4096> bytes{};
    opk::StateWriter writer(std::span<std::byte>(bytes.data(), bytes.size()));
    plugin.saveState(writer);
    REQUIRE(writer.finalize());

    set(plugin, opk::plugins::kWobbleRate, saved + 1.0f);
    REQUIRE(plugin.paramValue(opk::plugins::kWobbleRate) ==
            Catch::Approx(saved + 1.0f));

    opk::StateReader reader(
        std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(plugin.loadState(reader));
    CHECK(plugin.paramValue(opk::plugins::kWobbleRate) == Catch::Approx(saved));
}

} // namespace
