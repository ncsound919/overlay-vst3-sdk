#include "selfsynth/engine/wavetable.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>

using namespace selfsynth::engine;
using Approx = Catch::Approx;

namespace {

auto mean_of(const double *table) -> double {
    double sum = 0.0;
    for (std::size_t index = 0; index < wavetable_size; ++index) {
        sum += table[index];
    }
    return sum / static_cast<double>(wavetable_size);
}

auto max_abs_of(const double *table) -> double {
    double peak = 0.0;
    for (std::size_t index = 0; index < wavetable_size; ++index) {
        peak = std::max(peak, std::abs(table[index]));
    }
    return peak;
}

} // namespace

TEST_CASE("Wavetable bank is finite, bounded and DC-free", "[engine][wavetable]") {
    const auto bank = build_wavetables();

    for (const auto *table : {bank.saw.data(), bank.square.data(), bank.organ.data()}) {
        for (std::size_t index = 0; index < wavetable_size; ++index) {
            REQUIRE(std::isfinite(table[index]));
        }
        // Full-period sine sums carry no DC; anything else is a build bug.
        REQUIRE(std::abs(mean_of(table)) < 1.0e-9);
    }

    // 32 harmonics, scaled: generous bounds that still catch a bad scaler.
    REQUIRE(max_abs_of(bank.saw.data()) <= 2.5);
    REQUIRE(max_abs_of(bank.square.data()) <= 2.0);
    REQUIRE(max_abs_of(bank.organ.data()) <= 2.0);
    REQUIRE(max_abs_of(bank.saw.data()) > 0.5);

    // The three tables must actually differ from each other.
    double saw_square = 0.0;
    double saw_organ = 0.0;
    for (std::size_t index = 0; index < wavetable_size; ++index) {
        saw_square = std::max(saw_square, std::abs(bank.saw[index] - bank.square[index]));
        saw_organ = std::max(saw_organ, std::abs(bank.saw[index] - bank.organ[index]));
    }
    REQUIRE(saw_square > 0.1);
    REQUIRE(saw_organ > 0.1);
}

TEST_CASE("Wavetable oscillator stays silent without a table", "[engine][wavetable]") {
    WavetableOscillator osc;
    osc.prepare(selfsynth::engine::default_sample_rate);
    osc.set_frequency(selfsynth::engine::concert_a_hz);
    for (int index = 0; index < 64; ++index) {
        REQUIRE(osc.next() == 0.0);
    }
}

TEST_CASE("Wavetable oscillator tracks its table rate", "[engine][wavetable]") {
    const auto bank = build_wavetables();
    WavetableOscillator osc;
    osc.prepare(selfsynth::engine::default_sample_rate);
    osc.set_table(bank.saw.data());
    osc.set_frequency(selfsynth::engine::concert_a_hz);
    osc.reset(0.0);

    int crossings = 0;
    auto previous = osc.next();
    for (int index = 1; index < 48000; ++index) {
        const auto current = osc.next();
        if (previous <= 0.0 && current > 0.0) {
            ++crossings;
        }
        previous = current;
    }
    REQUIRE(crossings >= 438);
    REQUIRE(crossings <= 442);
}

TEST_CASE("Wavetable oscillator clamps ultrasonic rates", "[engine][wavetable]") {
    const auto bank = build_wavetables();
    WavetableOscillator osc;
    osc.prepare(selfsynth::engine::default_sample_rate);
    osc.set_table(bank.square.data());
    osc.set_frequency(1.0e9);
    osc.reset(0.0);
    for (int index = 0; index < 1024; ++index) {
        REQUIRE(std::isfinite(osc.next()));
    }
}

TEST_CASE("Wavetable oscillator restarts deterministically", "[engine][wavetable]") {
    const auto bank = build_wavetables();

    auto play = [&bank](double phase) {
        WavetableOscillator osc;
        osc.prepare(selfsynth::engine::default_sample_rate);
        osc.set_table(bank.organ.data());
        osc.set_frequency(220.0);
        osc.reset(phase);
        double sum = 0.0;
        for (int index = 0; index < 256; ++index) {
            sum += osc.next();
        }
        return sum;
    };

    REQUIRE(play(0.25) == Approx(play(0.25)));
    REQUIRE(play(0.25) != Approx(play(0.75)));
}
