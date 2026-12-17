#include "selfsynth/engine/engine.hpp"
#include "selfsynth/engine/ladder.hpp"
#include "selfsynth/engine/oscillator.hpp"
#include "selfsynth/engine/pack.hpp"

#include "support/wav.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

using namespace selfsynth::engine;
using selfsynth::test_support::goertzel_power;

namespace {

constexpr double sample_rate = selfsynth::engine::default_sample_rate;

} // namespace

TEST_CASE("Ladder filter attenuates far frequencies like a four-pole", "[engine][ladder]") {
    LadderFilter filter;
    filter.prepare(sample_rate);
    filter.set_cutoff(400.0);
    filter.set_resonance(0.2);

    Oscillator oscillator;
    oscillator.prepare(sample_rate);
    oscillator.set_waveform(Waveform::sine);
    oscillator.set_frequency(5000.0);

    double energy = 0.0;
    for (int index = 0; index < sample_rate / 2; ++index) {
        const auto value = filter.process(oscillator.next());
        energy += static_cast<double>(value) * value;
    }
    const auto rms = std::sqrt(energy / (sample_rate / 2));
    // A 24 dB/oct ladder at 12.6x the cutoff must land far below the SVF's
    // 12 dB/oct bound (< 0.1 in the engine suite).
    REQUIRE(rms < 0.02);
}

TEST_CASE("Ladder 12 dB mode is gentler than 24 dB", "[engine][ladder]") {
    Oscillator oscillator;
    oscillator.prepare(sample_rate);
    oscillator.set_waveform(Waveform::sine);
    oscillator.set_frequency(2000.0);

    auto measure = [&](LadderMode mode) {
        LadderFilter filter;
        filter.prepare(sample_rate);
        filter.set_cutoff(1000.0);
        filter.set_resonance(0.1);
        filter.set_mode(mode);
        double energy = 0.0;
        int count = 0;
        for (int index = 0; index < sample_rate / 2; ++index) {
            if (index < sample_rate / 10) {
                (void)filter.process(oscillator.next());
                continue; // settle transient
            }
            const auto value = filter.process(oscillator.next());
            energy += static_cast<double>(value) * value;
            ++count;
        }
        return std::sqrt(energy / count);
    };

    REQUIRE(measure(LadderMode::twenty_four_db) < measure(LadderMode::twelve_db));
}

TEST_CASE("Ladder resonance lifts the cutoff-frequency tone", "[engine][ladder]") {
    Oscillator oscillator;
    oscillator.prepare(sample_rate);
    oscillator.set_waveform(Waveform::sine);
    oscillator.set_frequency(1000.0);

    auto measure = [&](double resonance) {
        LadderFilter filter;
        filter.prepare(sample_rate);
        filter.set_cutoff(1000.0);
        filter.set_resonance(resonance);
        double peak = 0.0;
        for (int index = 0; index < sample_rate / 4; ++index) {
            const auto value = filter.process(oscillator.next());
            peak = std::max(peak, std::abs(static_cast<double>(value)));
        }
        return peak;
    };

    REQUIRE(measure(0.90) > measure(0.05) * 1.5);
}

TEST_CASE("Ladder drive adds harmonics past unity", "[engine][ladder]") {
    Oscillator oscillator;
    oscillator.prepare(sample_rate);
    oscillator.set_waveform(Waveform::sine);
    oscillator.set_frequency(220.0);

    auto third_harmonic = [&](double drive) {
        LadderFilter filter;
        filter.prepare(sample_rate);
        filter.set_cutoff(6000.0);
        filter.set_resonance(0.05);
        filter.set_drive(drive);
        std::vector<float> rendered;
        rendered.reserve(static_cast<std::size_t>(sample_rate / 4));
        for (int index = 0; index < sample_rate / 4; ++index) {
            rendered.push_back(filter.process(oscillator.next()));
        }
        // Skip the attack transient by measuring on the second half.
        const auto tail = std::span{rendered}.subspan(rendered.size() / 2);
        double third = 0.0;
        double fundamental = 0.0;
        for (const auto frequency : {220.0, 660.0}) {
            const auto power =
                selfsynth::test_support::goertzel_power(tail, frequency, sample_rate);
            if (frequency == 220.0) {
                fundamental = power;
            } else {
                third = power;
            }
        }
        return third / fundamental;
    };

    REQUIRE(third_harmonic(3.0) > third_harmonic(1.0) * 2.0);
}

TEST_CASE("Ladder filter survives fast sweeps and hot resonance", "[engine][ladder]") {
    LadderFilter filter;
    filter.prepare(sample_rate);
    filter.set_cutoff(120.0);
    filter.set_resonance(0.95);

    Oscillator oscillator;
    oscillator.prepare(sample_rate);
    oscillator.set_waveform(Waveform::saw);
    oscillator.set_frequency(300.0);

    for (int index = 0; index < sample_rate; ++index) {
        const auto t = static_cast<double>(index) / sample_rate;
        // Full sweep every half second, both directions.
        const auto swept =
            120.0 + 7880.0 * 0.5 * (1.0 - std::cos(2.0 * 3.14159265358979323846 * t * 2.0));
        filter.set_cutoff_target(swept);
        const auto value = filter.process(oscillator.next());
        REQUIRE(std::isfinite(value));
        REQUIRE(std::abs(value) < 16.0F);
    }
}

TEST_CASE("A tone defaults to the state-variable filter", "[engine][ladder]") {
    const PartTone defaults{};
    REQUIRE(defaults.filter_model == FilterModel::state_variable);

    // Every catalogue sound ships on the factory filter: packs never opt in.
    for (const auto part : all_parts) {
        for (const auto &sound : part_sounds(part)) {
            REQUIRE(sound.tone.filter_model == FilterModel::state_variable);
        }
    }
    for (const auto &sound : extended_sound_catalog) {
        REQUIRE(sound.tone.filter_model == FilterModel::state_variable);
    }
}

TEST_CASE("Engine renders a ladder-modelled tone differently and stays bounded",
          "[engine][ladder]") {
    auto render = [](FilterModel model) {
        Engine engine{EngineConfig{static_cast<double>(sample_rate), 8, 77}};
        const auto tone = patch_detail::ladder_tone(default_sound(PartId::pad).tone);
        auto patched = tone;
        patched.filter_model = model;
        engine.set_part_tone(PartId::pad, patched);
        engine.note_on(60, 0.8F, PartId::pad);

        std::vector<float> left(256);
        std::vector<float> right(256);
        std::vector<float> mono;
        mono.reserve(256 * 64);
        for (int block = 0; block < 64; ++block) {
            engine.render(left.data(), right.data(), 256);
            for (const auto value : left) {
                REQUIRE(std::isfinite(value));
                REQUIRE(std::abs(value) <= 16.0F);
                mono.push_back(value);
            }
        }
        return mono;
    };

    const auto variable = render(FilterModel::state_variable);
    const auto ladder = render(FilterModel::ladder);
    REQUIRE(variable.size() == ladder.size());

    double difference = 0.0;
    for (std::size_t index = 0; index < variable.size(); ++index) {
        difference += std::abs(static_cast<double>(variable[index]) - ladder[index]);
    }
    REQUIRE(difference / static_cast<double>(variable.size()) > 1.0e-4);
}

TEST_CASE("Ladder filter settles to silence on silence", "[engine][ladder]") {
    LadderFilter filter;
    filter.prepare(sample_rate);
    filter.set_cutoff(800.0);
    filter.set_resonance(0.7);
    filter.set_drive(2.0);

    for (int index = 0; index < 64; ++index) {
        (void)filter.process(1.0F);
    }
    filter.reset();
    for (int index = 0; index < 256; ++index) {
        REQUIRE(filter.process(0.0F) == 0.0F);
    }
}
