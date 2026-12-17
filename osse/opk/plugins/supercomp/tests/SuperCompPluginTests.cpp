// Host-free tests for the SuperComp OPK plugin wrapper: parameter registry,
// processing, metering, model switching and finiteness.

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "SuperCompPlugin.h"

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;
constexpr float kPi = 3.14159265358979323846f;

struct Render {
    float peak = 0.0f;
    float gr = 0.0f;
    bool finite = true;
};

Render render(opk::plugins::SuperCompPlugin& plugin, int blocks = 12) {
    Render result{};
    std::vector<float> left(kBlockSize), right(kBlockSize);
    std::array<float*, 2> channels{left.data(), right.data()};
    opk::AudioBlock audio{channels.data(), 2, kBlockSize};
    const opk::ProcessContext context{kSampleRate, kBlockSize, 0, opk::ProcessMode::Realtime};

    for (int block = 0; block < blocks; ++block) {
        for (int i = 0; i < kBlockSize; ++i) {
            const float phase = 2.0f * kPi * 1000.0f *
                                static_cast<float>(block * kBlockSize + i) /
                                static_cast<float>(kSampleRate);
            left[static_cast<std::size_t>(i)] = 0.5f * std::sin(phase);
            right[static_cast<std::size_t>(i)] = 0.5f * std::sin(phase);
        }
        plugin.process(context, audio, {});
        for (int i = 0; i < kBlockSize; ++i) {
            const float l = left[static_cast<std::size_t>(i)];
            const float r = right[static_cast<std::size_t>(i)];
            result.finite = result.finite && std::isfinite(l) && std::isfinite(r);
            result.peak = std::max(result.peak, std::max(std::abs(l), std::abs(r)));
        }
    }
    result.gr = plugin.meters().value(plugin.meters().find("gr"));
    return result;
}

} // namespace

TEST_CASE("SuperComp OPK plugin processes audio and reports gain reduction") {
    opk::plugins::SuperCompPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});

    plugin.paramChanged(opk::plugins::SuperCompPlugin::kThresholdDb, -40.0f);
    plugin.paramChanged(opk::plugins::SuperCompPlugin::kRatio, 8.0f);
    plugin.paramChanged(opk::plugins::SuperCompPlugin::kAttackMs, 1.0f);
    plugin.paramChanged(opk::plugins::SuperCompPlugin::kReleaseMs, 100.0f);

    const Render out = render(plugin);
    REQUIRE(out.finite);
    REQUIRE(out.peak > 0.0f);
    REQUIRE(out.gr > 0.1f);
}

TEST_CASE("SuperComp OPK plugin survives a model switch while processing") {
    opk::plugins::SuperCompPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    plugin.paramChanged(opk::plugins::SuperCompPlugin::kThresholdDb, -36.0f);

    for (int model = 0; model < 10; ++model) {
        plugin.paramChanged(opk::plugins::SuperCompPlugin::kModel, static_cast<float>(model));
        const Render out = render(plugin, 4);
        CAPTURE(model);
        REQUIRE(out.finite);
        REQUIRE(out.peak > 0.0f);
        REQUIRE(out.gr >= 0.0f);
    }
}

TEST_CASE("SuperComp OPK plugin keeps latency constant and impulse-aligned") {
    opk::plugins::SuperCompPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    const int reported = plugin.latencySamples();
    REQUIRE(reported > 0);

    const opk::ProcessContext context{kSampleRate, kBlockSize, 0, opk::ProcessMode::Realtime};
    std::vector<float> left(kBlockSize), right(kBlockSize);
    std::array<float*, 2> channels{left.data(), right.data()};
    opk::AudioBlock block{channels.data(), 2, kBlockSize};

    for (int model = 0; model < 10; ++model) {
        for (int os = 0; os < 3; ++os) {
            plugin.paramChanged(opk::plugins::SuperCompPlugin::kModel, static_cast<float>(model));
            plugin.paramChanged(opk::plugins::SuperCompPlugin::kOversampling, static_cast<float>(os));
            plugin.paramChanged(opk::plugins::SuperCompPlugin::kBypass, 1.0f);
            REQUIRE(plugin.latencySamples() == reported);

            // Let the click-safe switch settle on silence.
            for (int b = 0; b < 4; ++b) {
                std::fill(left.begin(), left.end(), 0.0f);
                std::fill(right.begin(), right.end(), 0.0f);
                plugin.process(context, block, {});
            }

            // Bypass is a pure delay: the impulse must land at the reported latency.
            std::vector<float> captured;
            for (int b = 0; b < 4; ++b) {
                std::fill(left.begin(), left.end(), 0.0f);
                std::fill(right.begin(), right.end(), 0.0f);
                if (b == 0) {
                    left[0] = 0.5f;
                    right[0] = 0.5f;
                }
                plugin.process(context, block, {});
                captured.insert(captured.end(), left.begin(), left.end());
            }
            int peakIndex = 0;
            float peak = 0.0f;
            for (int i = 0; i < static_cast<int>(captured.size()); ++i) {
                if (std::abs(captured[static_cast<std::size_t>(i)]) > peak) {
                    peak = std::abs(captured[static_cast<std::size_t>(i)]);
                    peakIndex = i;
                }
            }
            CAPTURE(model);
            CAPTURE(os);
            CAPTURE(peakIndex);
            CAPTURE(reported);
            REQUIRE(peak > 0.3f);
            REQUIRE(peakIndex == reported);
        }
    }
}

TEST_CASE("SuperComp OPK plugin handles a mono sidechain bus with stereo audio") {
    // Regression: the DSP copies one sidechain channel per audio channel, so a
    // mono sidechain bus must be replicated instead of reading a null pointer.
    opk::plugins::SuperCompPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    plugin.paramChanged(opk::plugins::SuperCompPlugin::kScSource, 1.0f);

    std::vector<float> left(kBlockSize), right(kBlockSize), sidechain(kBlockSize);
    for (int i = 0; i < kBlockSize; ++i) {
        const float phase = 2.0f * kPi * 1000.0f * static_cast<float>(i) / static_cast<float>(kSampleRate);
        left[static_cast<std::size_t>(i)] = 0.3f * std::sin(phase);
        right[static_cast<std::size_t>(i)] = 0.3f * std::sin(phase);
        sidechain[static_cast<std::size_t>(i)] = 0.7f * std::sin(phase * 0.2f);
    }
    std::array<float*, 2> mainChannels{left.data(), right.data()};
    std::array<float*, 1> sidechainChannels{sidechain.data()};
    const std::array<opk::AudioBlock, 2> inputs{
        opk::AudioBlock{mainChannels.data(), 2, kBlockSize},
        opk::AudioBlock{sidechainChannels.data(), 1, kBlockSize}};
    const std::array<opk::AudioBlock, 1> outputs{
        opk::AudioBlock{mainChannels.data(), 2, kBlockSize}};
    const opk::AudioBuses buses{inputs, outputs};
    const opk::ProcessContext context{kSampleRate, kBlockSize, 0, opk::ProcessMode::Realtime};

    plugin.processBuses(context, buses, {});
    for (int i = 0; i < kBlockSize; ++i) {
        REQUIRE(std::isfinite(left[static_cast<std::size_t>(i)]));
        REQUIRE(std::isfinite(right[static_cast<std::size_t>(i)]));
    }
}

TEST_CASE("SuperComp OPK plugin bypass stays finite and silent-safe") {
    opk::plugins::SuperCompPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    plugin.paramChanged(opk::plugins::SuperCompPlugin::kBypass, 1.0f);
    const Render out = render(plugin, 4);
    REQUIRE(out.finite);
    REQUIRE(out.peak > 0.0f);
}
