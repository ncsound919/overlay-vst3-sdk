// Host-free tests for the KR-106 OPK port.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "Kr106Plugin.h"

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;
constexpr int kBlocks = 12;

struct Render {
    std::uint64_t hash = 1469598103934665603ull;
    bool finite = true;
    float peak = 0.0f;
    std::array<float, kBlocks> blockPeaks{};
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

Render render(opk::plugins::Kr106Plugin& plugin, bool noteOff = true) {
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
        if (block == 4 && noteOff) {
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
                result.blockEnergy[static_cast<std::size_t>(block)] +=
                    static_cast<double>(std::fabs(sample));
                hashFloat(result.hash, sample);
            }
        }
    }
    return result;
}

} // namespace

TEST_CASE("kr106 render is deterministic", "[kr106]") {
    opk::plugins::Kr106Plugin a;
    opk::plugins::Kr106Plugin b;
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("kr106 note produces finite audible output", "[kr106]") {
    opk::plugins::Kr106Plugin plugin;
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 1e-4f);
}

TEST_CASE("kr106 releases after note off", "[kr106]") {
    opk::plugins::Kr106Plugin plugin;
    plugin.paramChanged(opk::plugins::Kr106Plugin::kMaster, 0.3f);
    plugin.paramChanged(opk::plugins::Kr106Plugin::kEnvR, 0.0f);
    const Render result = render(plugin, true);
    CHECK(result.finite);
    CHECK(result.blockEnergy[11] < result.blockEnergy[3]);
}

TEST_CASE("vcf cutoff changes the render", "[kr106]") {
    opk::plugins::Kr106Plugin a;
    opk::plugins::Kr106Plugin b;
    b.paramChanged(opk::plugins::Kr106Plugin::kVcfFreq, 0.9f);
    CHECK(render(a).hash != render(b).hash);
}

TEST_CASE("extreme parameter values stay finite", "[kr106]") {
    for (int p = 0; p < opk::plugins::Kr106Plugin::kNumParams; ++p) {
        opk::plugins::Kr106Plugin plugin;
        plugin.paramChanged(p, plugin.params().info(p).max);
        const Render result = render(plugin);
        INFO("parameter " << p);
        CHECK(result.finite);
    }
}

TEST_CASE("kr106 state round-trips parameters", "[kr106][state]") {
    opk::plugins::Kr106Plugin source;
    source.paramChanged(opk::plugins::Kr106Plugin::kVcfRes, 0.7f);
    source.paramChanged(opk::plugins::Kr106Plugin::kChorus, 1.0f);

    std::array<std::byte, 512> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    opk::plugins::Kr106Plugin destination;
    REQUIRE(destination.loadState(reader));
    CHECK(destination.paramValue(opk::plugins::Kr106Plugin::kVcfRes) == Catch::Approx(0.7f));
    CHECK(destination.paramValue(opk::plugins::Kr106Plugin::kChorus) == Catch::Approx(1.0f));
}
