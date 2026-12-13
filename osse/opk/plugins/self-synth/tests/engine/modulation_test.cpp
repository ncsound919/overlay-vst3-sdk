#include "selfsynth/engine/modulation.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <vector>

using namespace selfsynth::engine;
using Approx = Catch::Approx;

namespace {

constexpr double sample_rate = selfsynth::engine::default_sample_rate;

auto take(Lfo &lfo, int count) -> std::vector<float> {
    std::vector<float> out;
    out.reserve(static_cast<std::size_t>(count));
    for (int index = 0; index < count; ++index) {
        out.push_back(lfo.next());
    }
    return out;
}

auto take(Drift &drift, int count) -> std::vector<float> {
    std::vector<float> out;
    out.reserve(static_cast<std::size_t>(count));
    for (int index = 0; index < count; ++index) {
        out.push_back(drift.next());
    }
    return out;
}

} // namespace

TEST_CASE("Sine LFO spans the full bipolar range", "[engine][modulation]") {
    Lfo lfo;
    lfo.prepare(sample_rate);
    lfo.set_rate(1.0);
    lfo.set_shape(LfoShape::sine);
    lfo.reset(0.0);

    REQUIRE(lfo.next() == 0.0F);

    float peak = 0.0F;
    float trough = 0.0F;
    for (int index = 1; index < static_cast<int>(sample_rate); ++index) {
        const auto value = lfo.next();
        REQUIRE(value >= -1.0F);
        REQUIRE(value <= 1.0F);
        peak = std::max(peak, value);
        trough = std::min(trough, value);
    }
    REQUIRE(peak > 0.999F);
    REQUIRE(trough < -0.999F);
}

TEST_CASE("Triangle LFO follows its exact phase law", "[engine][modulation]") {
    Lfo lfo;
    lfo.prepare(sample_rate);
    lfo.set_rate(1.0);
    lfo.set_shape(LfoShape::triangle);
    lfo.reset(0.0);

    // phase 0 -> 1 - 4*|0 - 0.5| = -1.
    REQUIRE(lfo.next() == -1.0F);

    // A quarter period later the phase is 0.25 -> exactly 0.
    for (int index = 1; index < 12000; ++index) {
        (void)lfo.next();
    }
    REQUIRE(lfo.next() == Approx(0.0F).margin(1.0e-6));
}

TEST_CASE("LFO rate clamps to its 40 Hz ceiling", "[engine][modulation]") {
    Lfo lfo;
    lfo.prepare(sample_rate);
    lfo.set_rate(1000.0);
    lfo.set_shape(LfoShape::sine);
    lfo.reset(0.0);

    int crossings = 0;
    auto previous = lfo.next();
    for (int index = 1; index < static_cast<int>(sample_rate); ++index) {
        const auto current = lfo.next();
        if (previous <= 0.0F && current > 0.0F) {
            ++crossings;
        }
        previous = current;
    }
    REQUIRE(crossings >= 38);
    REQUIRE(crossings <= 42);
}

TEST_CASE("Sample-and-hold LFO is seeded and bounded", "[engine][modulation]") {
    auto play = [](std::uint64_t seed) {
        Lfo lfo;
        lfo.prepare(sample_rate);
        lfo.set_rate(5.0);
        lfo.set_shape(LfoShape::sample_and_hold);
        lfo.set_seed(seed);
        lfo.reset(0.0);
        // A 5 Hz hold refreshes every 9600 samples: run past two refreshes.
        return take(lfo, 20000);
    };

    const auto first = play(42);
    const auto second = play(42);
    REQUIRE(first == second);

    float peak = first[0];
    float trough = first[0];
    for (const auto value : first) {
        REQUIRE(value >= -1.0F);
        REQUIRE(value <= 1.0F);
        peak = std::max(peak, value);
        trough = std::min(trough, value);
    }
    REQUIRE(peak - trough > 0.5F);
    int distinct = 0;
    for (const auto value : first) {
        if (value != 0.0F) {
            ++distinct;
        }
    }
    REQUIRE(distinct > 0);
    REQUIRE(play(43) != first);
}

TEST_CASE("Drift is seeded, depth-limited and repeatable", "[engine][modulation]") {
    auto play = [](std::uint64_t seed, double depth) {
        Drift drift;
        drift.prepare(sample_rate, seed);
        drift.set_depth(depth);
        return take(drift, 2000);
    };

    const auto first = play(9, 1.0);
    REQUIRE(play(9, 1.0) == first);
    REQUIRE(play(10, 1.0) != first);

    for (const auto value : first) {
        REQUIRE(std::isfinite(value));
        REQUIRE(std::abs(value) <= 1.0);
    }

    const auto shallow = play(9, 0.25);
    for (const auto value : shallow) {
        REQUIRE(std::abs(value) <= 0.25);
    }

    const auto muted = play(9, 0.0);
    for (const auto value : muted) {
        REQUIRE(value == 0.0F);
    }
}
