#include "selfsynth/engine/character.hpp"

#include "support/wav.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <span>
#include <vector>

using selfsynth::engine::TapeSaturation;
using selfsynth::test_support::goertzel_power;

namespace {

constexpr double sample_rate = selfsynth::engine::default_sample_rate;
constexpr double pi = 3.14159265358979323846;

auto sine(double frequency, int index, double amplitude = 0.5) -> float {
    return static_cast<float>(
        amplitude * std::sin(2.0 * pi * frequency * static_cast<double>(index) / sample_rate));
}

auto rms(std::span<const float> samples) -> double {
    double energy = 0.0;
    for (const auto value : samples) {
        energy += static_cast<double>(value) * value;
    }
    return std::sqrt(energy / static_cast<double>(samples.size()));
}

} // namespace

TEST_CASE("Tape stage at factory settings renders the single-rate path exactly", "[engine][tape]") {
    TapeSaturation tape;
    tape.prepare(sample_rate);
    tape.set_drive(1.4);
    tape.set_mix(0.2);
    REQUIRE(tape.hot_drive() > 1.4);
    REQUIRE_FALSE(tape.oversampling());
    // The style tilt's nominal drive is 1.75; it must stay on the legacy path so
    // the engine's default character is unchanged.
    tape.set_drive(1.75);
    REQUIRE_FALSE(tape.oversampling());
    tape.set_drive(1.4);
    REQUIRE_FALSE(tape.oversampling());

    for (int index = 0; index < 512; ++index) {
        const auto input = sine(220.0, index, 0.4);
        // The pre-oversampling stage, term for term: dry/wet blend around a
        // single-rate tanh at the same drive.
        const auto expected = static_cast<float>(static_cast<double>(input) * (1.0 - 0.2) +
                                                 std::tanh(static_cast<double>(input) * 1.4) * 0.2);
        REQUIRE(tape.process(input) == expected);
    }
}

TEST_CASE("Tape oversampling engages when the drive gets hot", "[engine][tape]") {
    TapeSaturation tape;
    tape.prepare(sample_rate);
    tape.set_drive(1.4);
    REQUIRE_FALSE(tape.oversampling());
    tape.set_drive(2.1);
    REQUIRE(tape.oversampling());
    tape.set_drive(2.4);
    REQUIRE(tape.oversampling());
    tape.set_drive(1.2);
    REQUIRE_FALSE(tape.oversampling());
    // The escape hatch pins it on regardless of drive.
    tape.force_oversampling(true);
    REQUIRE(tape.oversampling());
}

TEST_CASE("Oversampled drive keeps the folded harmonic out of the band", "[engine][tape]") {
    constexpr double tone_hz = 7000.0;
    constexpr double drive = 4.0;
    constexpr int frames = 16384;

    std::vector<float> reference;
    std::vector<float> oversampled;
    reference.reserve(frames);
    oversampled.reserve(frames);

    TapeSaturation tape;
    tape.prepare(sample_rate);
    tape.set_drive(drive);
    tape.set_mix(1.0);
    tape.force_oversampling(true);

    for (int index = 0; index < frames; ++index) {
        const auto input = sine(tone_hz, index);
        reference.push_back(static_cast<float>(std::tanh(static_cast<double>(input) * drive)));
        oversampled.push_back(tape.process(input));
    }

    const auto tail = static_cast<std::size_t>(frames) - 8192;
    const auto reference_tail = std::span{reference}.subspan(tail);
    const auto oversampled_tail = std::span{oversampled}.subspan(tail);

    // The fifth harmonic of 7 kHz lands at 35 kHz and folds to 13 kHz at 48 kHz.
    const auto folded_reference = goertzel_power(reference_tail, 13000.0, sample_rate);
    const auto folded_oversampled = goertzel_power(oversampled_tail, 13000.0, sample_rate);
    INFO("folded power: single-rate " << folded_reference << ", oversampled "
                                      << folded_oversampled);
    REQUIRE(folded_reference > 0.0);
    REQUIRE(folded_oversampled < folded_reference * 0.1);

    // The fundamental is not traded away for the alias: the passband survives.
    const auto fundamental_reference = goertzel_power(reference_tail, tone_hz, sample_rate);
    const auto fundamental_oversampled = goertzel_power(oversampled_tail, tone_hz, sample_rate);
    REQUIRE(fundamental_oversampled > fundamental_reference * 0.7);
}

TEST_CASE("Oversampled drive stays gain-exact and phase-aligned", "[engine][tape]") {
    // A 10 kHz probe: a 16-sample slip between the stage's dry and wet paths
    // would nearly halve the summed amplitude at this frequency, so a flat RMS
    // proves the latency compensation as well as the passband gain.
    constexpr double tone_hz = 10000.0;
    constexpr double amplitude = 0.01;
    constexpr int frames = 8192;

    TapeSaturation tape;
    tape.prepare(sample_rate);
    tape.set_drive(1.0);
    tape.set_mix(0.5);
    tape.force_oversampling(true);

    std::vector<float> rendered;
    rendered.reserve(frames);
    for (int index = 0; index < frames; ++index) {
        rendered.push_back(tape.process(sine(tone_hz, index, amplitude)));
    }

    const auto tail = std::span{rendered}.subspan(4096);
    const auto expected = amplitude / std::sqrt(2.0);
    const auto measured = rms(tail);
    REQUIRE(measured > expected * 0.95);
    REQUIRE(measured < expected * 1.05);
}

TEST_CASE("Oversampled drive stays bounded on a hot sustained tone", "[engine][tape]") {
    TapeSaturation tape;
    tape.prepare(sample_rate);
    tape.set_drive(12.0);
    tape.set_mix(1.0);
    tape.set_wow_flutter(6.0);
    tape.force_oversampling(true);

    for (int index = 0; index < static_cast<int>(selfsynth::engine::default_sample_rate); ++index) {
        const auto value = tape.process(sine(110.0, index, 0.9));
        REQUIRE(std::isfinite(value));
        REQUIRE(std::abs(value) <= 1.5F);
    }
}
