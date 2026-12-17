// Host-free tests for the Overlay Lo-Fi OPK port: deterministic render,
// finite/audible output, neutral passthrough, parameter extremes, the real MP3
// codec path and state round-trip.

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
    const int latency = plugin.latencySamples();
    plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, {});

    // The always-in-path preamp reports a constant latency and the bypass ring
    // aligns the dry path to it, so the neutral chain is the dry signal delayed
    // by exactly that many samples.
    for (int i = 0; i < kBlockSize; ++i) {
        const int dryIndex = i - latency;
        if (dryIndex < 0) {
            CHECK(left[static_cast<std::size_t>(i)] == 0.0f);
            CHECK(right[static_cast<std::size_t>(i)] == 0.0f);
        } else {
            CHECK(left[static_cast<std::size_t>(i)] ==
                  Catch::Approx(dryLeft[static_cast<std::size_t>(dryIndex)]).margin(1.0e-6f));
            CHECK(right[static_cast<std::size_t>(i)] ==
                  Catch::Approx(dryRight[static_cast<std::size_t>(dryIndex)]).margin(1.0e-6f));
        }
    }
}

TEST_CASE("Overlay Lo-Fi preamp parameter ids map to the enum", "[overlay-lo-fi][preamp]") {
    OverlayLoFiPlugin plugin;
    const auto id = [&plugin](int index) {
        return std::string(plugin.params().info(index).id);
    };
    CHECK(id(opk::plugins::kPreOn) == "pre_on");
    CHECK(id(opk::plugins::kPreModel) == "pre_model");
    CHECK(id(opk::plugins::kPreGain) == "pre_gain");
    CHECK(id(opk::plugins::kPreToneLoF) == "pre_tone_lo_f");
    CHECK(id(opk::plugins::kPreEqMidF) == "pre_eq_mid_f");
    CHECK(id(opk::plugins::kPreEqHiG) == "pre_eq_hi_g");
}

TEST_CASE("Lo-Fi preamp model latency matches the reported latency", "[overlay-lo-fi][preamp]") {
    constexpr int n = 4096;
    for (int model = 0; model < 10; ++model) {
        vocalprep::Preamp pre;
        pre.prepare(kSampleRate, n);
        pre.setModel(static_cast<vocalprep::PreModel>(model));
        pre.setPreGainDb(0.0);
        pre.setChar(0.0);
        pre.setHarmonics(0.0, 0.0);
        pre.setTransformer(0.0);
        pre.setHysteresis(0.0);
        pre.setAutoGain(false);
        pre.setOutputDb(0.0);
        pre.reset();

        std::vector<float> buffer(static_cast<std::size_t>(n), 0.0f);
        buffer[0] = 0.1f;
        pre.process(buffer.data(), n);

        int peak = 0;
        float maxValue = 0.0f;
        for (int i = 0; i < n; ++i) {
            if (std::fabs(buffer[static_cast<std::size_t>(i)]) > maxValue) {
                maxValue = std::fabs(buffer[static_cast<std::size_t>(i)]);
                peak = i;
            }
        }
        INFO("model " << model << " reported " << pre.latencyInSamples() << " measured "
                      << peak);
        CHECK(std::abs(peak - pre.latencyInSamples()) <= 2);
    }
}

TEST_CASE("Overlay Lo-Fi preamp stage renders finite audible audio", "[overlay-lo-fi]") {
    OverlayLoFiPlugin plugin;
    set(plugin, opk::plugins::kPreOn, 1.0f);
    set(plugin, opk::plugins::kPreModel, 1.0f); // Warm
    set(plugin, opk::plugins::kPreGain, 12.0f);
    set(plugin, opk::plugins::kPreChar, 80.0f);
    const Render result = render(plugin, 8);
    CHECK(result.finite);
    CHECK(result.peak > 0.001f);

    // The stage is really in the path: the same input through the bypass
    // renders differently.
    OverlayLoFiPlugin bypass;
    set(bypass, opk::plugins::kPreOn, 0.0f);
    CHECK(render(bypass, 8).hash != result.hash);
}

TEST_CASE("Overlay Lo-Fi preamp bypass stays finite with constant latency",
          "[overlay-lo-fi]") {
    OverlayLoFiPlugin off;
    set(off, opk::plugins::kPreOn, 0.0f);
    off.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    const int latencyOff = off.latencySamples();
    CHECK(latencyOff >= 1);

    OverlayLoFiPlugin on;
    set(on, opk::plugins::kPreOn, 1.0f);
    on.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    CHECK(on.latencySamples() == latencyOff);

    const Render result = render(off, 8);
    CHECK(result.finite);
    CHECK(off.latencySamples() == latencyOff);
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
