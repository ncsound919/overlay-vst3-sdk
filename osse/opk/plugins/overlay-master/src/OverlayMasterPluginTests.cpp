// Host-free tests for the Overlay Master OPK port: deterministic render,
// finite/audible output, parameter extremes, maximizer ceiling, linear-phase
// EQ path and state round-trip.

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

#include "OverlayMasterPlugin.h"

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 256;
constexpr float kPi = 3.14159265358979323846f;

using opk::plugins::OverlayMasterPlugin;
using opk::plugins::Param;

void set(OverlayMasterPlugin& plugin, Param param, float value) {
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

Render render(OverlayMasterPlugin& plugin, int blocks = 8, float amplitude = 0.4f) {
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
            const float dry = amplitude * std::sin(static_cast<float>(phase));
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

TEST_CASE("Overlay Master renders finite audible stereo", "[overlay-master]") {
    auto plugin = std::make_unique<OverlayMasterPlugin>();
    const Render result = render(*plugin);
    CHECK(result.finite);
    CHECK(result.peak > 0.001f);
}

TEST_CASE("Overlay Master is deterministic", "[overlay-master]") {
    auto a = std::make_unique<OverlayMasterPlugin>();
    auto b = std::make_unique<OverlayMasterPlugin>();
    CHECK(render(*a).hash == render(*b).hash);
}

TEST_CASE("Overlay Master stays finite at parameter extremes", "[overlay-master]") {
    for (const bool useMax : {true, false}) {
        auto plugin = std::make_unique<OverlayMasterPlugin>();
        for (int i = 0; i < opk::plugins::kNumParams; ++i) {
            const auto& info = plugin->params().info(i);
            plugin->paramChanged(i, useMax ? info.max : info.min);
        }
        const Render result = render(*plugin, 4);
        CHECK(result.finite);
    }
}

TEST_CASE("Overlay Master maximizer respects the ceiling", "[overlay-master]") {
    auto plugin = std::make_unique<OverlayMasterPlugin>();
    set(*plugin, opk::plugins::kMaxOn, 1.0f);
    set(*plugin, opk::plugins::kMaxThresh, -12.0f);
    set(*plugin, opk::plugins::kMaxCeiling, -3.0f);
    set(*plugin, opk::plugins::kMaxIspSafe, 1.0f);
    const Render result = render(*plugin, 8, 0.95f);
    CHECK(result.finite);
    const float ceiling = std::pow(10.0f, -3.0f / 20.0f);
    CHECK(result.peak <= ceiling + 5.0e-3f);
}

TEST_CASE("Overlay Master linear-phase EQ path is finite", "[overlay-master]") {
    auto plugin = std::make_unique<OverlayMasterPlugin>();
    set(*plugin, opk::plugins::kEqOn, 1.0f);
    set(*plugin, opk::plugins::kEqMode, 1.0f); // Linear Phase
    const Render result = render(*plugin, 8);
    CHECK(result.finite);
    CHECK(result.peak > 0.0f);
}

TEST_CASE("Overlay Master Supa Level parameter ids map to the enum", "[overlay-master][supa]") {
    auto plugin = std::make_unique<OverlayMasterPlugin>();
    const auto id = [&plugin](int index) {
        return std::string(plugin->params().info(index).id);
    };
    CHECK(id(opk::plugins::kSlRecover) == "sl_recover");
    CHECK(id(opk::plugins::kSlTame) == "sl_tame");
    CHECK(id(opk::plugins::kSlListen) == "sl_listen");
    CHECK(id(opk::plugins::kSlOn) == "sl_on");
}

TEST_CASE("Overlay Master Supa Level adds latency and changes the render", "[overlay-master][supa]") {
    auto plugin = std::make_unique<OverlayMasterPlugin>();
    plugin->prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    const int base = plugin->latencySamples();
    set(*plugin, opk::plugins::kSlOn, 1.0f);
    CHECK(plugin->latencySamples() > base);
    set(*plugin, opk::plugins::kSlRecover, 0.8f);
    set(*plugin, opk::plugins::kSlTame, 0.6f);
    const Render result = render(*plugin, 16);
    CHECK(result.finite);
    CHECK(result.peak > 0.0f);

    auto reference = std::make_unique<OverlayMasterPlugin>();
    CHECK(render(*reference, 16).hash != result.hash);
}

TEST_CASE("Overlay Master state round-trips", "[overlay-master]") {
    auto plugin = std::make_unique<OverlayMasterPlugin>();
    const float saved = plugin->paramValue(opk::plugins::kEq1Freq);

    std::array<std::byte, 8192> bytes{};
    opk::StateWriter writer(std::span<std::byte>(bytes.data(), bytes.size()));
    plugin->saveState(writer);
    REQUIRE(writer.finalize());

    set(*plugin, opk::plugins::kEq1Freq, saved + 100.0f);
    REQUIRE(plugin->paramValue(opk::plugins::kEq1Freq) ==
            Catch::Approx(saved + 100.0f));

    opk::StateReader reader(
        std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(plugin->loadState(reader));
    CHECK(plugin->paramValue(opk::plugins::kEq1Freq) == Catch::Approx(saved));
}

} // namespace
