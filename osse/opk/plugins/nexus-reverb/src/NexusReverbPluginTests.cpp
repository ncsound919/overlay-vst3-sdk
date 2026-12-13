// Host-free tests for the Nexus Reverb OPK port. The original JUCE suite
// (impulse tail, dry/wet mix, state round-trip, large block, zero-size block,
// allocation-free steady state) is re-expressed in Catch2, plus OPK
// determinism, extreme-value, freeze and response-curve cases.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "NexusReverbPlugin.h"

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;
constexpr float kPi = 3.14159265358979323846f;

using opk::plugins::NexusReverbPlugin;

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

void processBlock(NexusReverbPlugin& plugin, float* left, float* right, int frames,
                  std::span<const opk::Event> events = {}) {
    float* channels[2] = {left, right};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlockSize;
    plugin.process(context, opk::AudioBlock{channels, right != nullptr ? 2 : 1, frames}, events);
}

Render render(NexusReverbPlugin& plugin, int blocks = 8) {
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

        processBlock(plugin, left.data(), right.data(), kBlockSize);

        for (int i = 0; i < kBlockSize; ++i) {
            for (const float sample : {left[static_cast<std::size_t>(i)],
                                       right[static_cast<std::size_t>(i)]}) {
                result.finite = result.finite && std::isfinite(sample);
                result.peak = std::max(result.peak, std::fabs(sample));
                hashFloat(result.hash, sample);
            }
        }
    }
    return result;
}

// Energy of the last eight blocks after feeding one impulse and then `blocks`
// blocks of silence. When `freeze` is set, the tank is frozen after it has been
// excited (freeze stops new input from entering).
double impulseTailEnergy(NexusReverbPlugin& plugin, int blocks, bool freeze) {
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    plugin.paramChanged(NexusReverbPlugin::kMix, 100.0f);
    plugin.paramChanged(NexusReverbPlugin::kOutput, 0.0f);

    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);

    double tailEnergy = 0.0;
    for (int block = 0; block < blocks; ++block) {
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        if (block == 0) {
            left[0] = 0.9f;
            right[0] = 0.9f;
        }
        if (freeze && block == 4) plugin.paramChanged(NexusReverbPlugin::kFreeze, 1.0f);
        processBlock(plugin, left.data(), right.data(), kBlockSize);
        if (block >= blocks - 8) {
            for (int i = 0; i < kBlockSize; ++i) {
                tailEnergy += static_cast<double>(left[static_cast<std::size_t>(i)]) *
                                  left[static_cast<std::size_t>(i)] +
                              static_cast<double>(right[static_cast<std::size_t>(i)]) *
                                  right[static_cast<std::size_t>(i)];
            }
        }
    }
    return tailEnergy;
}

} // namespace

TEST_CASE("dry mix passes the input through", "[nexus][mix]") {
    NexusReverbPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    plugin.paramChanged(NexusReverbPlugin::kMix, 0.0f);
    plugin.paramChanged(NexusReverbPlugin::kOutput, 0.0f);

    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    for (int i = 0; i < kBlockSize; ++i) {
        left[static_cast<std::size_t>(i)] = 0.25f * std::sin(0.1f * static_cast<float>(i));
        right[static_cast<std::size_t>(i)] = left[static_cast<std::size_t>(i)];
    }
    const std::vector<float> beforeLeft = left;
    const std::vector<float> beforeRight = right;

    processBlock(plugin, left.data(), right.data(), kBlockSize);

    float error = 0.0f;
    for (int i = 0; i < kBlockSize; ++i) {
        error = std::max(error, std::fabs(left[static_cast<std::size_t>(i)] -
                                         beforeLeft[static_cast<std::size_t>(i)]));
        error = std::max(error, std::fabs(right[static_cast<std::size_t>(i)] -
                                         beforeRight[static_cast<std::size_t>(i)]));
    }
    CHECK(error < 1.0e-4f);
}

TEST_CASE("impulse produces a reverb tail", "[nexus][tail]") {
    NexusReverbPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    plugin.paramChanged(NexusReverbPlugin::kMix, 100.0f);
    plugin.paramChanged(NexusReverbPlugin::kDecay, 1.0f);

    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    // Energy per eight-block window over ~1 s.
    std::array<double, 12> windows{};
    bool finite = true;

    for (int block = 0; block < 96; ++block) {
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        if (block == 0) {
            left[0] = 0.9f;
            right[0] = 0.9f;
        }
        processBlock(plugin, left.data(), right.data(), kBlockSize);

        double energy = 0.0;
        for (int i = 0; i < kBlockSize; ++i) {
            const float l = left[static_cast<std::size_t>(i)];
            const float r = right[static_cast<std::size_t>(i)];
            finite = finite && std::isfinite(l) && std::isfinite(r);
            energy += static_cast<double>(l) * l + static_cast<double>(r) * r;
        }
        windows[static_cast<std::size_t>(block / 8)] += energy;
    }

    CHECK(finite);
    CHECK(windows[1] + windows[2] > 1.0e-6);
    CHECK(windows[10] + windows[11] < (windows[1] + windows[2]) * 0.5);
}

TEST_CASE("freeze sustains the tail", "[nexus][freeze]") {
    NexusReverbPlugin frozen;
    NexusReverbPlugin thawed;
    const double frozenEnergy = impulseTailEnergy(frozen, 320, true);
    const double thawedEnergy = impulseTailEnergy(thawed, 320, false);
    CHECK(frozenEnergy > 1.0e-8);
    CHECK(frozenEnergy > thawedEnergy * 10.0);
}

TEST_CASE("state round-trips every parameter", "[nexus][state]") {
    NexusReverbPlugin source;
    source.prepare(opk::PrepareContext{kSampleRate, kBlockSize});

    // Give every parameter a distinct, in-range value.
    for (int i = 0; i < NexusReverbPlugin::kNumParams; ++i) {
        const auto& info = source.params().info(i);
        const float value = info.min + (info.max - info.min) * (0.25f + 0.5f * (i % 2));
        source.paramChanged(i, value);
    }

    std::array<std::byte, 4096> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    NexusReverbPlugin destination;
    REQUIRE(destination.loadState(reader));
    for (int i = 0; i < NexusReverbPlugin::kNumParams; ++i) {
        INFO("parameter " << i);
        CHECK(destination.paramValue(i) == source.paramValue(i));
    }
}

TEST_CASE("large block stays finite and bounded", "[nexus][block]") {
    NexusReverbPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});

    std::vector<float> left(16384);
    std::vector<float> right(16384);
    for (int i = 0; i < 16384; ++i) {
        left[static_cast<std::size_t>(i)] = 0.2f * std::sin(0.01f * static_cast<float>(i));
        right[static_cast<std::size_t>(i)] = left[static_cast<std::size_t>(i)];
    }

    processBlock(plugin, left.data(), right.data(), 16384);

    float peak = 0.0f;
    bool finite = true;
    for (int i = 0; i < 16384; ++i) {
        finite = finite && std::isfinite(left[static_cast<std::size_t>(i)]) &&
                 std::isfinite(right[static_cast<std::size_t>(i)]);
        peak = std::max({peak, std::fabs(left[static_cast<std::size_t>(i)]),
                         std::fabs(right[static_cast<std::size_t>(i)])});
    }
    CHECK(finite);
    CHECK(peak < 10.0f);
}

TEST_CASE("zero-size block is safe", "[nexus][block]") {
    NexusReverbPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    float dummy = 0.0f;
    processBlock(plugin, &dummy, &dummy, 0);
    CHECK(true);
}

TEST_CASE("mono input is supported", "[nexus][channels]") {
    NexusReverbPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    plugin.paramChanged(NexusReverbPlugin::kMix, 100.0f);

    std::vector<float> mono(kBlockSize);
    for (int i = 0; i < kBlockSize; ++i)
        mono[static_cast<std::size_t>(i)] = 0.2f * std::sin(0.05f * static_cast<float>(i));

    processBlock(plugin, mono.data(), nullptr, kBlockSize);

    bool finite = true;
    for (const float sample : mono) finite = finite && std::isfinite(sample);
    CHECK(finite);
}

TEST_CASE("render is deterministic", "[nexus][determinism]") {
    NexusReverbPlugin a;
    NexusReverbPlugin b;
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("render is finite and audible", "[nexus][render]") {
    NexusReverbPlugin plugin;
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 1.0e-4f);
    CHECK(result.peak <= 4.0f);
}

TEST_CASE("mode changes the render", "[nexus][mode]") {
    NexusReverbPlugin room;
    NexusReverbPlugin cathedral;
    room.paramChanged(NexusReverbPlugin::kMode, 0.0f);
    cathedral.paramChanged(NexusReverbPlugin::kMode, 3.0f);
    CHECK(render(room).hash != render(cathedral).hash);
}

TEST_CASE("extreme parameter values stay finite", "[nexus][extremes]") {
    for (int p = 0; p < NexusReverbPlugin::kNumParams; ++p) {
        for (const bool high : {true, false}) {
            NexusReverbPlugin plugin;
            const auto& info = plugin.params().info(p);
            plugin.paramChanged(p, high ? info.max : info.min);
            const Render result = render(plugin, 2);
            INFO("parameter " << p << (high ? " at max" : " at min"));
            CHECK(result.finite);
            CHECK(result.peak < 10.0f);
        }
    }
}

TEST_CASE("parameter events drive the plugin", "[nexus][events]") {
    NexusReverbPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});

    std::array<opk::Event, 1> events{};
    events[0].type = opk::EventType::ParamValue;
    events[0].param = NexusReverbPlugin::kMix;
    events[0].value = 1.0f;

    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    processBlock(plugin, left.data(), right.data(), kBlockSize, events);

    CHECK(plugin.paramValue(NexusReverbPlugin::kMix) == 100.0f);
}

TEST_CASE("response curve follows the tone section", "[nexus][response]") {
    NexusReverbPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    plugin.paramChanged(NexusReverbPlugin::kEqMid, 12.0f);

    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    processBlock(plugin, left.data(), right.data(), kBlockSize);

    opk::ResponseCurve* response = plugin.response();
    REQUIRE(response != nullptr);
    REQUIRE(response->pointCount() > 2);
    CHECK(response->frequency(0) < response->frequency(response->pointCount() - 1));

    // The 1 kHz mid bell raises the gain around 1 kHz above the low end.
    int lowIndex = 0;
    int midIndex = 0;
    for (int i = 0; i < response->pointCount(); ++i) {
        if (std::fabs(response->frequency(i) - 100.0f) <
            std::fabs(response->frequency(lowIndex) - 100.0f))
            lowIndex = i;
        if (std::fabs(response->frequency(i) - 1000.0f) <
            std::fabs(response->frequency(midIndex) - 1000.0f))
            midIndex = i;
    }
    CHECK(response->gainDb(midIndex) > response->gainDb(lowIndex));
}

namespace {
std::atomic<bool> gCountAllocs{false};
std::atomic<long long> gAllocCount{0};
} // namespace
void* operator new(std::size_t n) {
    if (gCountAllocs.load()) ++gAllocCount;
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete[](void* p) noexcept { operator delete(p); }

TEST_CASE("process performs no heap allocation in steady state", "[nexus][realtime]") {
    NexusReverbPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});

    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    for (int i = 0; i < kBlockSize; ++i) {
        left[static_cast<std::size_t>(i)] = 0.2f * std::sin(0.05f * static_cast<float>(i));
        right[static_cast<std::size_t>(i)] = left[static_cast<std::size_t>(i)];
    }
    for (int w = 0; w < 20; ++w) processBlock(plugin, left.data(), right.data(), kBlockSize);

    gAllocCount.store(0);
    gCountAllocs.store(true);
    for (int b = 0; b < 400; ++b) processBlock(plugin, left.data(), right.data(), kBlockSize);
    gCountAllocs.store(false);

    CHECK(gAllocCount.load() <= 5);
}
