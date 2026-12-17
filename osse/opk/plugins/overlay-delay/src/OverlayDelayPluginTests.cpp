// Host-free tests for the Overlay Delay OPK port: deterministic render,
// finite/audible output, dry passthrough, echo timing, parameter extremes and
// state round-trip.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "OverlayDelayPlugin.h"

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 256;
constexpr float kPi = 3.14159265358979323846f;

using opk::plugins::OverlayDelayPlugin;
using opk::plugins::Param;

void set(OverlayDelayPlugin& plugin, Param param, float value) {
    plugin.paramChanged(static_cast<opk::ParamIndex>(param), value);
}

struct Render {
    std::uint64_t hash = 1469598103934665603ull;
    bool finite = true;
    float peak = 0.0f;
    int peakIndex = -1;
    std::vector<float> left;
};

void hashFloat(std::uint64_t& hash, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; ++i) {
        hash ^= (bits >> (8 * i)) & 0xFFu;
        hash *= 1099511628211ull;
    }
}

Render render(OverlayDelayPlugin& plugin, int blocks = 8, bool impulse = false) {
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    float* channels[2] = {left.data(), right.data()};

    Render result;
    double phase = 0.0;
    bool sentImpulse = false;
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlockSize;

    for (int block = 0; block < blocks; ++block) {
        for (int i = 0; i < kBlockSize; ++i) {
            float dry = 0.0f;
            if (impulse) {
                if (!sentImpulse) {
                    dry = 0.5f;
                    sentImpulse = true;
                }
            } else {
                dry = 0.4f * std::sin(static_cast<float>(phase));
                phase += 2.0 * kPi * 220.0 / kSampleRate;
                if (phase > 2.0 * kPi) phase -= 2.0 * kPi;
            }
            left[static_cast<std::size_t>(i)] = dry;
            right[static_cast<std::size_t>(i)] = dry;
        }

        const opk::AudioBlock audio{channels, 2, kBlockSize};
        plugin.process(context, audio, {});

        for (int i = 0; i < kBlockSize; ++i) {
            for (int ch = 0; ch < 2; ++ch) {
                const float value = channels[ch][i];
                result.finite = result.finite && std::isfinite(value);
                if (std::abs(value) > result.peak) {
                    result.peak = std::abs(value);
                    result.peakIndex = block * kBlockSize + i;
                }
                hashFloat(result.hash, value);
            }
            result.left.push_back(left[static_cast<std::size_t>(i)]);
        }
    }
    return result;
}

TEST_CASE("Overlay Delay renders finite audible stereo", "[overlay-delay]") {
    OverlayDelayPlugin plugin;
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 0.001f);
}

TEST_CASE("Overlay Delay is deterministic", "[overlay-delay]") {
    OverlayDelayPlugin a;
    OverlayDelayPlugin b;
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("Overlay Delay with mix 0 is a dry passthrough", "[overlay-delay]") {
    OverlayDelayPlugin plugin;
    set(plugin, opk::plugins::kMix, 0.0f);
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

TEST_CASE("Overlay Delay echo arrives at the set time", "[overlay-delay]") {
    OverlayDelayPlugin plugin;
    set(plugin, opk::plugins::kSync, 0.0f);
    set(plugin, opk::plugins::kTimeMs, 100.0f);
    set(plugin, opk::plugins::kFeedback, 0.0f);
    set(plugin, opk::plugins::kMix, 1.0f);
    set(plugin, opk::plugins::kLowCut, 20.0f);
    set(plugin, opk::plugins::kHighCut, 20000.0f);
    set(plugin, opk::plugins::kDuck, 0.0f);
    const Render result = render(plugin, 32, true);
    CHECK(result.finite);
    // 100 ms at 48 kHz = 4800 samples; allow for the loop's filters.
    CHECK(result.peakIndex >= 4600);
    CHECK(result.peakIndex <= 5000);
}

TEST_CASE("Overlay Delay stays finite at parameter extremes", "[overlay-delay]") {
    for (const bool useMax : {true, false}) {
        OverlayDelayPlugin plugin;
        for (int i = 0; i < opk::plugins::kNumParams; ++i) {
            const auto& info = plugin.params().info(i);
            plugin.paramChanged(i, useMax ? info.max : info.min);
        }
        const Render result = render(plugin, 4);
        CHECK(result.finite);
    }
}

TEST_CASE("Overlay Delay actions adjust the time", "[overlay-delay]") {
    OverlayDelayPlugin plugin;
    set(plugin, opk::plugins::kSync, 0.0f);
    set(plugin, opk::plugins::kTimeMs, 200.0f);

    const std::string state = plugin.uiAction("halveTime", {});
    CHECK(state.find("\"echo\"") != std::string::npos);
    CHECK(plugin.paramValue(opk::plugins::kTimeMs) == Catch::Approx(100.0f));

    plugin.uiAction("doubleTime", {});
    CHECK(plugin.paramValue(opk::plugins::kTimeMs) == Catch::Approx(200.0f));
}

TEST_CASE("Overlay Delay tap tempo sets the free time", "[overlay-delay]") {
    OverlayDelayPlugin plugin;
    set(plugin, opk::plugins::kSync, 1.0f);

    plugin.uiAction("tapTempo", {});
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    plugin.uiAction("tapTempo", {});

    CHECK(plugin.paramValue(opk::plugins::kSync) == Catch::Approx(0.0f));
    CHECK(plugin.paramValue(opk::plugins::kTimeMs) >= 1.0f);
    CHECK(plugin.paramValue(opk::plugins::kTimeMs) <= 2000.0f);
}

TEST_CASE("Overlay Delay legacy division migrates to note division", "[overlay-delay]") {
    OverlayDelayPlugin plugin;
    const opk::ParamIndex division = plugin.params().find("division");
    REQUIRE(division != opk::kInvalidParam);

    std::array<std::byte, 512> bytes{};
    opk::StateWriter writer(std::span<std::byte>(bytes.data(), bytes.size()));
    writer.writeU32(1);
    writer.writeU64(plugin.params().stableId(division));
    writer.writeF32(plugin.params().normalise(division, 4.0f)); // 1/8
    REQUIRE(writer.finalize());

    opk::StateReader reader(
        std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(plugin.loadState(reader));
    CHECK(plugin.paramValue(opk::plugins::kNoteDiv) == Catch::Approx(8.0f)); // 1/8
}

TEST_CASE("Overlay Delay Temporal engine renders finite audible stereo",
          "[overlay-delay][temporal]") {
    OverlayDelayPlugin plugin;
    set(plugin, opk::plugins::kEngine, 1.0f);
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 0.001f);
}

TEST_CASE("Overlay Delay Temporal engine is deterministic", "[overlay-delay][temporal]") {
    OverlayDelayPlugin a;
    OverlayDelayPlugin b;
    set(a, opk::plugins::kEngine, 1.0f);
    set(b, opk::plugins::kEngine, 1.0f);
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("Overlay Delay Temporal engine differs from the Overlay engine",
          "[overlay-delay][temporal]") {
    OverlayDelayPlugin overlay;
    OverlayDelayPlugin temporal;
    // Short delay + long render so the wet path is exercised in both engines;
    // at the default 250 ms sync time an 8-block render never reaches an echo.
    for (auto* plugin : {&overlay, &temporal}) {
        set(*plugin, opk::plugins::kSync, 0.0f);
        set(*plugin, opk::plugins::kTimeMs, 60.0f);
        set(*plugin, opk::plugins::kFeedback, 0.5f);
        set(*plugin, opk::plugins::kMix, 0.6f);
    }
    set(temporal, opk::plugins::kEngine, 1.0f);
    CHECK(render(overlay, 32).hash != render(temporal, 32).hash);
}

TEST_CASE("Overlay Delay Temporal engine with mix 0 is a dry passthrough",
          "[overlay-delay][temporal]") {
    OverlayDelayPlugin plugin;
    set(plugin, opk::plugins::kEngine, 1.0f);
    set(plugin, opk::plugins::kMix, 0.0f);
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

TEST_CASE("Overlay Delay state round-trips", "[overlay-delay]") {
    OverlayDelayPlugin plugin;
    const float saved = plugin.paramValue(opk::plugins::kFeedback);

    std::array<std::byte, 4096> bytes{};
    opk::StateWriter writer(std::span<std::byte>(bytes.data(), bytes.size()));
    plugin.saveState(writer);
    REQUIRE(writer.finalize());

    set(plugin, opk::plugins::kFeedback, saved + 0.2f);
    REQUIRE(plugin.paramValue(opk::plugins::kFeedback) ==
            Catch::Approx(saved + 0.2f));

    opk::StateReader reader(
        std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(plugin.loadState(reader));
    CHECK(plugin.paramValue(opk::plugins::kFeedback) == Catch::Approx(saved));
}

} // namespace
