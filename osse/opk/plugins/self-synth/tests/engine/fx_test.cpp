#include "selfsynth/engine/engine.hpp"
#include "selfsynth/engine/fx/biquad.hpp"
#include "selfsynth/engine/fx/delay.hpp"
#include "selfsynth/engine/fx/dynamics.hpp"
#include "selfsynth/engine/master_strip.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

using namespace selfsynth;
using namespace selfsynth::engine;

namespace {

constexpr double sample_rate = selfsynth::engine::default_sample_rate;
constexpr double pi = 3.14159265358979323846;

auto sine(double hz, std::size_t index) -> double {
    return std::sin(2.0 * pi * hz * static_cast<double>(index) / sample_rate);
}

auto rms(const std::vector<double> &samples, std::size_t from) -> double {
    if (from >= samples.size()) {
        return 0.0;
    }
    double energy = 0.0;
    for (auto index = from; index < samples.size(); ++index) {
        energy += samples[index] * samples[index];
    }
    return std::sqrt(energy / static_cast<double>(samples.size() - from));
}

} // namespace

TEST_CASE("A flat strip EQ is an exact passthrough", "[engine][fx][biquad]") {
    fx::Biquad low;
    fx::Biquad mid;
    fx::Biquad high;
    low.set_low_shelf(sample_rate, fx::strip_low_hz, 0.0);
    mid.set_peaking(sample_rate, fx::strip_mid_hz, fx::strip_mid_q, 0.0);
    high.set_high_shelf(sample_rate, fx::strip_high_hz, 0.0);

    for (std::size_t index = 0; index < 2048; ++index) {
        const double input = 0.4 * sine(220.0, index) + 0.1 * sine(5000.0, index);
        const double output = high.process(mid.process(low.process(input)));
        REQUIRE(output == Catch::Approx(input).margin(1.0e-12));
    }
}

TEST_CASE("Shelves boost and peaking cuts where they are tuned", "[engine][fx][biquad]") {
    std::vector<double> low_input;
    std::vector<double> low_output;
    fx::Biquad low;
    low.set_low_shelf(sample_rate, 120.0, 9.0);
    for (std::size_t index = 0; index < 8192; ++index) {
        const double input = sine(60.0, index);
        low_input.push_back(input);
        low_output.push_back(low.process(input));
    }
    REQUIRE(rms(low_output, 2048) > rms(low_input, 2048) * 1.8);

    std::vector<double> mid_output;
    fx::Biquad mid;
    mid.set_peaking(sample_rate, 1100.0, 1.0, -12.0);
    for (std::size_t index = 0; index < 8192; ++index) {
        mid_output.push_back(mid.process(sine(1100.0, index)));
    }
    REQUIRE(rms(mid_output, 2048) < 0.5);
}

TEST_CASE("The compressor attenuates loud material and leaves quiet material alone",
          "[engine][fx][compressor]") {
    fx::Compressor compressor;
    compressor.prepare(sample_rate);
    fx::CompressorParams params;
    params.threshold_db = -20.0;
    params.ratio = 4.0;
    params.attack_ms = 1.0;
    params.release_ms = 50.0;
    params.knee_db = 0.0;
    compressor.set_params(params);

    double left = 0.5;
    double right = 0.5;
    for (int index = 0; index < static_cast<int>(selfsynth::engine::default_sample_rate); ++index) {
        left = 0.5;
        right = 0.5;
        compressor.process(left, right);
    }
    // -6 dBFS is 14 dB over the threshold at 4:1, so the reduction is
    // 14 * (1 - 1/4) = 10.5 dB, not 14/4.
    REQUIRE(left == Catch::Approx(0.5 * std::pow(10.0, -10.5 / 20.0)).margin(0.01));
    REQUIRE(compressor.gain_reduction_db() > 9.0);

    compressor.reset();
    for (int index = 0; index < static_cast<int>(selfsynth::engine::default_sample_rate); ++index) {
        left = 0.01;
        right = 0.01;
        compressor.process(left, right);
    }
    REQUIRE(left == Catch::Approx(0.01).margin(0.001));
}

TEST_CASE("The limiter holds the ceiling and does nothing while disabled",
          "[engine][fx][limiter]") {
    fx::Limiter limiter;
    limiter.prepare(sample_rate);
    fx::LimiterParams params;
    params.ceiling_db = -6.0;
    limiter.set_params(params);

    double left = 1.0;
    double right = -1.0;
    for (int index = 0; index < 9600; ++index) {
        left = 1.0;
        right = -1.0;
        limiter.process(left, right);
    }
    const double ceiling = std::pow(10.0, -6.0 / 20.0);
    REQUIRE(std::abs(left) <= ceiling + 1.0e-9);
    REQUIRE(std::abs(right) <= ceiling + 1.0e-9);
    REQUIRE(limiter.gain_reduction_db() > 0.5);

    // Bypass is the strip's decision: a bypassed strip passes a hot signal.
    fx::MasterStrip bypassed;
    bypassed.prepare(sample_rate);
    left = 1.0;
    right = 1.0;
    bypassed.process(left, right);
    REQUIRE(left == Catch::Approx(1.0));
    REQUIRE(bypassed.limiter_gain_reduction_db() == Catch::Approx(0.0));
}

TEST_CASE("The delay repeats at its time and feeds back", "[engine][fx][delay]") {
    fx::Delay delay;
    delay.prepare(sample_rate);
    fx::DelayParams params;
    params.time_ms = 10.0;
    params.feedback = 0.5;
    params.mix = 1.0;
    params.tone_hz = 16000.0;
    params.enabled = true;
    delay.set_params(params);

    const auto delay_samples = static_cast<std::size_t>(0.010 * sample_rate);
    std::vector<double> wet;
    for (std::size_t index = 0; index < delay_samples * 3; ++index) {
        const double input = index == 0 ? 1.0 : 0.0;
        double left = 0.0;
        double right = 0.0;
        delay.process_send(input, input, left, right);
        wet.push_back(left);
    }

    REQUIRE(wet[delay_samples - 1] < 1.0e-6);
    REQUIRE(wet[delay_samples] > 0.5);
    REQUIRE(wet[delay_samples * 2] > 0.2);
    REQUIRE(wet[delay_samples * 2] < wet[delay_samples]);

    params.enabled = false;
    delay.set_params(params);
    double left = 0.0;
    double right = 0.0;
    delay.process_send(1.0, 1.0, left, right);
    REQUIRE(left == Catch::Approx(0.0));
}

TEST_CASE("The master strip is transparent at its defaults", "[engine][fx][strip]") {
    fx::MasterStrip strip;
    strip.prepare(sample_rate);

    std::vector<double> input;
    for (std::size_t index = 0; index < 4096; ++index) {
        input.push_back(0.3 * sine(330.0, index) + 0.05 * sine(7000.0, index));
    }

    for (std::size_t index = 0; index < input.size(); ++index) {
        double left = input[index];
        double right = input[index] * 0.5;
        strip.process(left, right);
        REQUIRE(left == Catch::Approx(input[index]).margin(1.0e-12));
        REQUIRE(right == Catch::Approx(input[index] * 0.5).margin(1.0e-12));
    }
    REQUIRE(strip.gain_reduction_db() == Catch::Approx(0.0));
}

TEST_CASE("The master strip limiter catches a hot mix", "[engine][fx][strip]") {
    fx::MasterStrip strip;
    strip.prepare(sample_rate);
    fx::MasterStripParams params;
    params.limiter_enabled = true;
    params.limiter.ceiling_db = -6.0;
    strip.set_params(params);

    double peak = 0.0;
    for (int index = 0; index < 9600; ++index) {
        double left = 0.9;
        double right = 0.9;
        strip.process(left, right);
        peak = std::max(peak, std::abs(left));
    }
    REQUIRE(peak <= std::pow(10.0, -6.0 / 20.0) + 1.0e-9);
    REQUIRE(strip.limiter_gain_reduction_db() > 0.5);

    // Switching the EQ off leaves the signal alone even at a boost setting.
    fx::MasterStrip eq;
    eq.prepare(sample_rate);
    fx::MasterStripParams boosted;
    boosted.low_db = 12.0;
    boosted.eq_enabled = false;
    eq.set_params(boosted);
    double left = 0.25;
    double right = 0.25;
    eq.process(left, right);
    REQUIRE(left == Catch::Approx(0.25));
}

TEST_CASE("Engine sends clamp and the delay bus stays bypassed by default", "[engine][fx][mixer]") {
    Engine engine{EngineConfig{48000.0, 8, 909}};
    engine.set_part_delay_send(PartId::pad, 4.0F);
    REQUIRE(engine.part_state(PartId::pad).delay_send == Catch::Approx(1.0));

    engine.set_part_delay_send(PartId::pad, -1.0F);
    REQUIRE(engine.part_state(PartId::pad).delay_send == Catch::Approx(0.0));

    REQUIRE_FALSE(engine.delay_strip().enabled);
    REQUIRE(engine.master_strip().eq_enabled);
    REQUIRE(engine.master_strip().low_db == Catch::Approx(0.0));
    REQUIRE_FALSE(engine.master_strip().comp_enabled);
    REQUIRE_FALSE(engine.master_strip().limiter_enabled);
    REQUIRE_FALSE(engine.master_strip().limiter.ceiling_db > 0.0);
}
