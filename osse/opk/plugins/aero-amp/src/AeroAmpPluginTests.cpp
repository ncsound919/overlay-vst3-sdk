// Host-free tests for the Aero Amp OPK port.
//
// Ported from the original JUCE suite (tests/AeroAmpTests.cpp): bypass is
// bit-transparent, NaN/Inf input never poisons the output, steady-state
// process() does not allocate, and parameter state round-trips. Extended with
// deterministic render hashes, extreme parameter values, DSP response checks
// and a full state round-trip over every parameter.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "AeroAmpPlugin.h"

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;
constexpr float kPi = 3.14159265358979323846f;

using AeroAmpPlugin = opk::plugins::AeroAmpPlugin;
using opk::AudioBlock;
using opk::ProcessContext;

opk::PrepareContext prepareContext() {
    return opk::PrepareContext{kSampleRate, kBlockSize};
}

ProcessContext processContext() {
    ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlockSize;
    return context;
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

void fillInput(std::vector<float>& left, std::vector<float>& right, int block) {
    for (int i = 0; i < kBlockSize; ++i) {
        const float t = static_cast<float>((block * kBlockSize + i) / kSampleRate);
        left[static_cast<std::size_t>(i)] = 0.25f * std::sin(2.0f * kPi * 220.0f * t);
        right[static_cast<std::size_t>(i)] = 0.25f * std::sin(2.0f * kPi * 330.0f * t);
    }
}

Render render(AeroAmpPlugin& plugin, int blocks = 8) {
    plugin.prepare(prepareContext());
    const ProcessContext context = processContext();
    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    Render result;

    for (int block = 0; block < blocks; ++block) {
        fillInput(left, right, block);
        float* channels[2] = {left.data(), right.data()};
        plugin.process(context, AudioBlock{channels, 2, kBlockSize}, {});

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

float responseAt(const opk::ResponseCurve& curve, float frequency) {
    int best = 0;
    for (int i = 1; i < curve.pointCount(); ++i) {
        if (std::fabs(curve.frequency(i) - frequency) <
            std::fabs(curve.frequency(best) - frequency)) {
            best = i;
        }
    }
    return curve.gainDb(best);
}

std::atomic<bool> gCountAllocs{false};
std::atomic<long long> gAllocCount{0};

} // namespace

// Replace the global allocator so one test can prove process() is allocation
// free. Counting is opt-in through an atomic, so Catch2 and the fixtures are
// unaffected.
void* operator new(std::size_t size) {
    if (gCountAllocs.load(std::memory_order_relaxed)) {
        gAllocCount.fetch_add(1, std::memory_order_relaxed);
    }
    void* pointer = std::malloc(size ? size : 1);
    if (pointer == nullptr) throw std::bad_alloc();
    return pointer;
}
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
void* operator new[](std::size_t size) { return operator new(size); }
void operator delete[](void* pointer) noexcept { std::free(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { std::free(pointer); }

TEST_CASE("aero amp registers the full parameter set", "[aero][params]") {
    AeroAmpPlugin plugin;
    CHECK(plugin.info().name == "Aero Amp");
    CHECK(plugin.info().isInstrument == false);
    CHECK(plugin.params().size() == AeroAmpPlugin::kNumParams);
    CHECK(AeroAmpPlugin::kNumParams == 15);

    const char* expected[] = {"gain",    "bass",     "mid",      "treble", "presence",
                              "master",  "sag",      "model",    "cab",    "ts_enable",
                              "ts_drive", "ts_tone", "ts_level", "mix",    "bypass"};
    for (int i = 0; i < AeroAmpPlugin::kNumParams; ++i) {
        INFO("parameter " << i);
        CHECK(plugin.params().info(i).id == expected[i]);
    }

    // Ranges/defaults copied from the JUCE layout.
    const auto& gain = plugin.params().info(AeroAmpPlugin::kGain);
    CHECK(gain.min == 0.0f);
    CHECK(gain.max == 100.0f);
    CHECK(gain.defaultValue == 50.0f);
    const auto& master = plugin.params().info(AeroAmpPlugin::kMaster);
    CHECK(master.min == -24.0f);
    CHECK(master.max == 12.0f);
    CHECK(master.defaultValue == 0.0f);
    const auto& model = plugin.params().info(AeroAmpPlugin::kModel);
    CHECK(model.min == 0.0f);
    CHECK(model.max == 8.0f);
    CHECK(model.defaultValue == 0.0f);
    const auto& cab = plugin.params().info(AeroAmpPlugin::kCab);
    CHECK(cab.max == 5.0f);
    CHECK(plugin.params().info(AeroAmpPlugin::kSag).defaultValue == 35.0f);
    CHECK(plugin.params().info(AeroAmpPlugin::kMix).defaultValue == 100.0f);
    CHECK(plugin.params().info(AeroAmpPlugin::kTsDrive).defaultValue == 40.0f);
    CHECK(plugin.params().info(AeroAmpPlugin::kTsTone).defaultValue == 50.0f);
    CHECK(plugin.params().info(AeroAmpPlugin::kTsLevel).defaultValue == 70.0f);
}

TEST_CASE("aero amp render is deterministic", "[aero][determinism]") {
    AeroAmpPlugin a;
    AeroAmpPlugin b;
    CHECK(render(a).hash == render(b).hash);

    // The same instance re-prepared renders identically: reset clears all state.
    AeroAmpPlugin c;
    const auto first = render(c);
    const auto second = render(c);
    CHECK(first.hash == second.hash);
}

TEST_CASE("aero amp render is finite and audible", "[aero][render]") {
    AeroAmpPlugin plugin;
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 1.0e-4f);
    CHECK(result.peak <= 1.0f);
}

TEST_CASE("bypass leaves the buffer bit-identical", "[aero][bypass]") {
    AeroAmpPlugin plugin;
    plugin.prepare(prepareContext());
    plugin.paramChanged(AeroAmpPlugin::kBypass, 1.0f);

    std::array<float, kBlockSize> left{};
    std::array<float, kBlockSize> right{};
    for (int i = 0; i < kBlockSize; ++i) {
        left[static_cast<std::size_t>(i)] = 0.3f * std::sin(0.1f * static_cast<float>(i));
        right[static_cast<std::size_t>(i)] = 0.3f * std::cos(0.1f * static_cast<float>(i));
    }
    const auto leftBefore = left;
    const auto rightBefore = right;

    float* channels[2] = {left.data(), right.data()};
    plugin.process(processContext(), AudioBlock{channels, 2, kBlockSize}, {});

    CHECK(left == leftBefore);
    CHECK(right == rightBefore);
}

TEST_CASE("NaN and Inf input never poison the output", "[aero][robustness]") {
    AeroAmpPlugin plugin;
    plugin.prepare(prepareContext());

    std::array<float, kBlockSize> left{};
    std::array<float, kBlockSize> right{};
    for (int i = 0; i < kBlockSize; ++i) {
        left[static_cast<std::size_t>(i)] =
            (i == 10) ? std::numeric_limits<float>::quiet_NaN()
                      : 0.1f * std::sin(0.05f * static_cast<float>(i));
        right[static_cast<std::size_t>(i)] =
            (i == 11) ? std::numeric_limits<float>::infinity()
                      : 0.1f * std::sin(0.05f * static_cast<float>(i));
    }

    float* channels[2] = {left.data(), right.data()};
    plugin.process(processContext(), AudioBlock{channels, 2, kBlockSize}, {});

    bool finite = true;
    for (int i = 0; i < kBlockSize; ++i) {
        finite = finite && std::isfinite(left[static_cast<std::size_t>(i)]) &&
                 std::isfinite(right[static_cast<std::size_t>(i)]);
    }
    CHECK(finite);
    for (int i = 0; i < plugin.meters().size(); ++i) {
        CHECK(std::isfinite(plugin.meters().value(i)));
    }
}

TEST_CASE("extreme parameter values stay finite and bounded", "[aero][extremes]") {
    AeroAmpPlugin meta;
    for (int p = 0; p < AeroAmpPlugin::kNumParams; ++p) {
        const auto& info = meta.params().info(p);
        for (const float value : {info.min, info.max}) {
            AeroAmpPlugin plugin;
            plugin.paramChanged(p, value);
            const Render result = render(plugin, 2);
            INFO("parameter " << p << " = " << value);
            CHECK(result.finite);
            CHECK(result.peak <= 1.0f);
        }
    }
}

TEST_CASE("model, cab and tone controls change the render", "[aero][dsp]") {
    const auto renderWith = [](int param, float value) {
        AeroAmpPlugin plugin;
        plugin.paramChanged(param, value);
        return render(plugin).hash;
    };
    const std::uint64_t baseline = renderWith(AeroAmpPlugin::kGain, 50.0f);

    CHECK(renderWith(AeroAmpPlugin::kCab, 4.0f) != baseline);
    CHECK(renderWith(AeroAmpPlugin::kBass, 100.0f) != baseline);
    CHECK(renderWith(AeroAmpPlugin::kMid, 0.0f) != baseline);
    CHECK(renderWith(AeroAmpPlugin::kTreble, 100.0f) != baseline);
    CHECK(renderWith(AeroAmpPlugin::kGain, 100.0f) != baseline);
    CHECK(renderWith(AeroAmpPlugin::kSag, 100.0f) != baseline);
    CHECK(renderWith(AeroAmpPlugin::kMaster, -24.0f) != baseline);

    // The model only changes the tone-stack corner frequencies, so it is
    // audible once a band has non-zero gain.
    AeroAmpPlugin modelA;
    modelA.paramChanged(AeroAmpPlugin::kBass, 100.0f);
    AeroAmpPlugin modelB;
    modelB.paramChanged(AeroAmpPlugin::kBass, 100.0f);
    modelB.paramChanged(AeroAmpPlugin::kModel, 8.0f);
    CHECK(render(modelA).hash != render(modelB).hash);

    AeroAmpPlugin ts;
    ts.paramChanged(AeroAmpPlugin::kTsEnable, 1.0f);
    ts.paramChanged(AeroAmpPlugin::kTsDrive, 100.0f);
    CHECK(render(ts).hash != baseline);
}

TEST_CASE("mono buffers process without touching a second channel", "[aero][mono]") {
    AeroAmpPlugin plugin;
    plugin.prepare(prepareContext());

    std::array<float, kBlockSize> mono{};
    for (int i = 0; i < kBlockSize; ++i) {
        mono[static_cast<std::size_t>(i)] = 0.2f * std::sin(0.03f * static_cast<float>(i));
    }
    float* channels[1] = {mono.data()};
    plugin.process(processContext(), AudioBlock{channels, 1, kBlockSize}, {});

    bool finite = true;
    for (const float sample : mono) finite = finite && std::isfinite(sample);
    CHECK(finite);
}

TEST_CASE("process is allocation-free in steady state", "[aero][rt]") {
    AeroAmpPlugin plugin;
    plugin.prepare(prepareContext());

    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    fillInput(left, right, 0);
    float* channels[2] = {left.data(), right.data()};
    const AudioBlock block{channels, 2, kBlockSize};
    const ProcessContext context = processContext();

    for (int warm = 0; warm < 20; ++warm) plugin.process(context, block, {});

    gAllocCount.store(0, std::memory_order_relaxed);
    gCountAllocs.store(true, std::memory_order_relaxed);
    for (int blockIndex = 0; blockIndex < 400; ++blockIndex) plugin.process(context, block, {});
    gCountAllocs.store(false, std::memory_order_relaxed);

    CHECK(gAllocCount.load(std::memory_order_relaxed) == 0);
}

TEST_CASE("state round-trips every parameter", "[aero][state]") {
    AeroAmpPlugin source;
    for (int i = 0; i < AeroAmpPlugin::kNumParams; ++i) {
        const auto& info = source.params().info(i);
        source.paramChanged(i, info.min + (info.max - info.min) * 0.617f);
    }

    std::array<std::byte, 8192> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    AeroAmpPlugin destination;
    REQUIRE(destination.loadState(reader));

    for (int i = 0; i < AeroAmpPlugin::kNumParams; ++i) {
        INFO("parameter " << destination.params().info(i).id);
        CHECK(destination.paramValue(i) ==
              Catch::Approx(source.paramValue(i)).margin(1.0e-4));
    }
}

TEST_CASE("a truncated state chunk is rejected", "[aero][state]") {
    AeroAmpPlugin source;
    source.paramChanged(AeroAmpPlugin::kGain, 75.0f);

    std::array<std::byte, 8192> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    // A reader whose payload claims more parameter entries than were written.
    std::array<std::byte, 64> truncated{};
    std::memcpy(truncated.data(), buffer.data(), truncated.size());
    opk::StateReader reader(std::span<const std::byte>(truncated.data(), truncated.size()));
    CHECK_FALSE(reader.ok());
}

TEST_CASE("response curve tracks the tone stack", "[aero][response]") {
    AeroAmpPlugin plugin;
    plugin.paramChanged(AeroAmpPlugin::kCab, 5.0f); // cab bypass: pure tone stack
    (void)render(plugin, 12);

    auto* curve = plugin.response();
    REQUIRE(curve != nullptr);
    REQUIRE(curve->pointCount() > 0);
    bool finite = true;
    for (int i = 0; i < curve->pointCount(); ++i) finite = finite && std::isfinite(curve->gainDb(i));
    CHECK(finite);

    // Flat tone stack is 0 dB.
    CHECK(responseAt(*curve, 1000.0f) == Catch::Approx(0.0f).margin(0.2f));

    plugin.paramChanged(AeroAmpPlugin::kBass, 100.0f);
    (void)render(plugin, 12);
    CHECK(responseAt(*curve, 56.0f) > responseAt(*curve, 1000.0f) + 6.0f);
}
