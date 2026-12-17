#include "selfsynth/engine/engine.hpp"
#include "selfsynth/engine/fx/flanger.hpp"
#include "selfsynth/engine/fx/phaser.hpp"
#include "selfsynth/engine/fx/stereo_width.hpp"
#include "selfsynth/engine/pack.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <span>
#include <vector>

using namespace selfsynth::engine;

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

TEST_CASE("Flanger at mix zero is a hard bypass", "[engine][flanger]") {
    fx::Flanger flanger;
    flanger.prepare(sample_rate);
    fx::FlangerParams params{};
    params.mix = 0.0;
    flanger.set_params(params);

    for (int index = 0; index < 512; ++index) {
        const auto input = sine(440.0, index);
        Sample left = input;
        Sample right = input * 0.5F;
        flanger.process_stereo(left, right, left, right);
        REQUIRE(left == input);
        REQUIRE(right == input * 0.5F);
    }
}

TEST_CASE("Flanger combs the mix and stays bounded with feedback", "[engine][flanger]") {
    fx::Flanger flanger;
    flanger.prepare(sample_rate);
    fx::FlangerParams params{};
    params.mix = 0.6;
    params.rate_hz = 0.4;
    params.depth = 0.8;
    params.feedback = 0.85;
    flanger.set_params(params);

    std::vector<float> dry;
    std::vector<float> wet;
    bool differs = false;
    for (int index = 0; index < 24000; ++index) {
        const auto input = sine(500.0, index);
        Sample left = input;
        Sample right = input;
        flanger.process_stereo(left, right, left, right);
        REQUIRE(std::isfinite(left));
        REQUIRE(std::abs(left) <= 16.0F);
        differs = differs || left != input;
        dry.push_back(input);
        wet.push_back(left);
    }

    REQUIRE(differs);
    // A comb removes energy from part of the band, so the wet mix must not read
    // as a straight gain of the dry signal.
    REQUIRE(std::abs(rms(wet) - rms(dry)) > 0.005);
}

TEST_CASE("Phaser at mix zero is a hard bypass", "[engine][phaser]") {
    fx::Phaser phaser;
    phaser.prepare(sample_rate);
    fx::PhaserParams params{};
    params.mix = 0.0;
    phaser.set_params(params);

    for (int index = 0; index < 512; ++index) {
        const auto input = sine(440.0, index);
        Sample left = input;
        Sample right = -input;
        phaser.process_stereo(left, right, left, right);
        REQUIRE(left == input);
        REQUIRE(right == -input);
    }
}

TEST_CASE("Phaser at full mix is an all-pass chain", "[engine][phaser]") {
    for (const auto frequency : {220.0, 1000.0, 4000.0}) {
        INFO("frequency: " << frequency);
        fx::Phaser phaser;
        phaser.prepare(sample_rate);
        fx::PhaserParams params{};
        params.mix = 1.0;
        params.feedback = 0.0;
        params.depth = 0.5;
        phaser.set_params(params);

        std::vector<float> dry;
        std::vector<float> wet;
        dry.reserve(24000);
        wet.reserve(24000);
        for (int index = 0; index < 24000; ++index) {
            const auto input = sine(frequency, index);
            Sample left = input;
            Sample right = input;
            phaser.process_stereo(left, right, left, right);
            dry.push_back(input);
            wet.push_back(left);
        }

        const auto dry_rms = rms(std::span{dry}.subspan(12000));
        const auto wet_rms = rms(std::span{wet}.subspan(12000));
        REQUIRE(wet_rms > dry_rms * 0.97);
        REQUIRE(wet_rms < dry_rms * 1.03);
    }
}

TEST_CASE("Phaser notches the dry sum and the notch travels", "[engine][phaser]") {
    constexpr std::array<double, 7> probes{200.0, 300.0, 400.0, 500.0, 650.0, 800.0, 1000.0};

    auto render = [](double frequency, int frames) {
        fx::Phaser phaser;
        phaser.prepare(sample_rate);
        fx::PhaserParams params{};
        params.mix = 0.5;
        params.feedback = 0.2;
        params.rate_hz = 0.3;
        params.depth = 0.5;
        phaser.set_params(params);

        std::vector<float> rendered;
        rendered.reserve(static_cast<std::size_t>(frames));
        for (int index = 0; index < frames; ++index) {
            const auto input = sine(frequency, index);
            Sample left = input;
            Sample right = input;
            phaser.process_stereo(left, right, left, right);
            rendered.push_back(left);
        }
        return rendered;
    };

    constexpr int early_window = 4800;
    constexpr int late_window = static_cast<int>(sample_rate * 0.85);

    double notch_ratio = 1.0;
    double notch_frequency = 0.0;
    for (const auto frequency : probes) {
        const auto rendered = render(frequency, static_cast<int>(2 * selfsynth::engine::default_sample_rate));
        const auto dry_rms = 0.5 / std::sqrt(2.0);
        const auto early = rms(std::span{rendered}.subspan(4800, early_window)) / dry_rms;
        const auto late =
            rms(std::span{rendered}.subspan(static_cast<std::size_t>(late_window), early_window)) /
            dry_rms;
        REQUIRE(std::isfinite(early));
        REQUIRE(std::isfinite(late));
        if (early < notch_ratio) {
            notch_ratio = early;
            notch_frequency = frequency;
        }
    }

    // Somewhere in the sweep band the dry sum cancels: that is what a phaser is.
    REQUIRE(notch_frequency > 0.0);
    REQUIRE(notch_ratio < 0.75);

    // The same frequency is no longer the notch once the LFO has travelled.
    const auto moved = render(notch_frequency, 96000);
    const auto dry_rms = 0.5 / std::sqrt(2.0);
    const auto late =
        rms(std::span{moved}.subspan(static_cast<std::size_t>(late_window), early_window)) /
        dry_rms;
    REQUIRE(late > notch_ratio * 1.25);
}

TEST_CASE("Stereo width at unity is a hard bypass", "[engine][stereo_width]") {
    fx::StereoWidth stage;
    stage.prepare(sample_rate);
    fx::StereoWidthParams params{};
    stage.set_params(params);
    REQUIRE_FALSE(fx::StereoWidth::engaged(params.width));

    for (int index = 0; index < 512; ++index) {
        const auto input = sine(440.0, index);
        Sample left = input;
        Sample right = -0.25F * input;
        stage.process_stereo(left, right);
        REQUIRE(left == input);
        REQUIRE(right == -0.25F * input);
    }
}

TEST_CASE("Stereo width collapses to mono and widens the sides", "[engine][stereo_width]") {
    // Width 0: both channels become the mid signal.
    {
        fx::StereoWidth stage;
        stage.prepare(sample_rate);
        fx::StereoWidthParams params{};
        params.width = 0.0;
        stage.set_params(params);

        for (int index = 0; index < 4096; ++index) {
            Sample left = sine(2000.0, index, 0.5);
            Sample right = sine(700.0, index, 0.2);
            stage.process_stereo(left, right);
            REQUIRE(std::abs(left - right) < 1.0e-6F);
        }
    }

    // Width 2 on an antiphase treble tone doubles the side energy.
    {
        fx::StereoWidth stage;
        stage.prepare(sample_rate);
        fx::StereoWidthParams params{};
        params.width = 2.0;
        stage.set_params(params);

        std::vector<float> input;
        std::vector<float> output;
        for (int index = 0; index < 8192; ++index) {
            const auto value = sine(2000.0, index, 0.25);
            Sample left = value;
            Sample right = -value;
            stage.process_stereo(left, right);
            input.push_back(value);
            output.push_back(left);
        }
        const auto dry = rms(std::span{input});
        const auto wet = rms(std::span{output});
        REQUIRE(wet > dry * 1.6);
    }
}

TEST_CASE("Stereo width keeps the bass centred", "[engine][stereo_width]") {
    fx::StereoWidth stage;
    stage.prepare(sample_rate);
    fx::StereoWidthParams params{};
    params.width = 2.0;
    params.bass_mono_hz = 120.0;
    stage.set_params(params);

    // Fully antiphase 60 Hz: without the guard, width 2 would double a signal
    // that has no business being in the side channel.
    std::vector<float> output;
    for (int index = 0; index < 24000; ++index) {
        const auto value = sine(60.0, index, 0.25);
        Sample left = value;
        Sample right = -value;
        stage.process_stereo(left, right);
        output.push_back(left);
    }
    const auto guard_kept = rms(std::span{output}.subspan(12000));
    REQUIRE(guard_kept < 0.25 / std::sqrt(2.0) * 0.2);
}

TEST_CASE("The factory rack leaves the new modules bypassed", "[engine][rack]") {
    const EngineFx defaults{};
    REQUIRE(defaults.flanger_mix == 0.0);
    REQUIRE(defaults.phaser_mix == 0.0);
    REQUIRE(defaults.width == 1.0);
    REQUIRE(EngineFx{} == defaults);
}

TEST_CASE("A patch rack reaches the engine with every module", "[engine][rack]") {
    Engine engine{EngineConfig{48000, 16, 5}};

    const auto params = patch_detail::rack(
        0.40, 0.30, 0.30, 1.60, false, 10, 2, 0.0004, 0.0, 0.30, 0.60, 0.30,
        fx::FlangerParams{.mix = 0.35, .rate_hz = 0.50, .depth = 0.70, .feedback = 0.30},
        fx::PhaserParams{.mix = 0.45, .rate_hz = 0.60, .depth = 0.55, .feedback = 0.25}, 1.40);

    engine.set_fx(params);
    const auto live = engine.fx();
    REQUIRE(live.enabled);
    REQUIRE(live.flanger_mix == Catch::Approx(0.35));
    REQUIRE(live.flanger_rate == Catch::Approx(0.50));
    REQUIRE(live.flanger_depth == Catch::Approx(0.70));
    REQUIRE(live.flanger_feedback == Catch::Approx(0.30));
    REQUIRE(live.phaser_mix == Catch::Approx(0.45));
    REQUIRE(live.phaser_rate == Catch::Approx(0.60));
    REQUIRE(live.phaser_depth == Catch::Approx(0.55));
    REQUIRE(live.phaser_feedback == Catch::Approx(0.25));
    REQUIRE(live.width == Catch::Approx(1.40));

    // The old twelve-argument form still means "no flanger, no phaser, unity
    // width", so every patch written before the modules existed keeps its sound.
    const auto legacy =
        patch_detail::rack(0.40, 0.30, 0.30, 1.60, false, 10, 2, 0.0004, 0.0, 0.30, 0.60, 0.30);
    REQUIRE(legacy.flanger_mix == 0.0);
    REQUIRE(legacy.phaser_mix == 0.0);
    REQUIRE(legacy.width == 1.0);
}

TEST_CASE("Engaging the rack modules changes the render but keeps it bounded", "[engine][rack]") {
    auto render = [](const EngineFx &rack) {
        Engine engine{EngineConfig{48000, 16, 21}};
        engine.set_style_tilt(StyleTilt{0.5, 0.5, 0.5});
        engine.set_fx(rack);
        engine.note_on(60, 0.8F, PartId::keys);
        engine.note_on(67, 0.8F, PartId::keys);

        std::vector<float> left(256);
        std::vector<float> right(256);
        std::vector<float> mono;
        for (int block = 0; block < 96; ++block) {
            engine.render(left.data(), right.data(), 256);
            for (std::size_t frame = 0; frame < left.size(); ++frame) {
                REQUIRE(std::isfinite(left[frame]));
                REQUIRE(std::isfinite(right[frame]));
                REQUIRE(std::abs(left[frame]) <= 16.0F);
                REQUIRE(std::abs(right[frame]) <= 16.0F);
                mono.push_back(left[frame]);
            }
        }
        return mono;
    };

    EngineFx rack{};
    rack.enabled = true;
    rack.flanger_mix = 0.5;
    rack.phaser_mix = 0.5;
    rack.width = 1.5;

    const auto bypassed = render(EngineFx{});
    const auto engaged = render(rack);
    REQUIRE(bypassed.size() == engaged.size());

    double difference = 0.0;
    for (std::size_t index = 0; index < bypassed.size(); ++index) {
        difference += std::abs(static_cast<double>(bypassed[index]) - engaged[index]);
    }
    REQUIRE(difference / static_cast<double>(bypassed.size()) > 1.0e-4);
}

TEST_CASE("Engine reports per-part and master RMS beside the peaks", "[engine][metering]") {
    Engine engine{EngineConfig{48000, 8, 11}};
    std::vector<float> left(128);
    std::vector<float> right(128);

    // The noise floor is on by default, so "silent" is quiet, not zero.
    engine.render(left.data(), right.data(), 128);
    REQUIRE(engine.master_rms() < 0.01F);

    engine.note_on(45, 0.9F, PartId::bass);
    for (int block = 0; block < 40; ++block) {
        engine.render(left.data(), right.data(), 128);
    }

    REQUIRE(engine.part_rms(PartId::bass) > 0.0F);
    REQUIRE(engine.part_rms(PartId::bass) <= engine.part_peak(PartId::bass));
    REQUIRE(engine.part_rms(PartId::lead) == 0.0F);

    REQUIRE(engine.master_rms() > 0.0F);
    REQUIRE(engine.master_rms() <= engine.master_peak());

    engine.all_notes_off();
    for (int block = 0; block < 600; ++block) {
        engine.render(left.data(), right.data(), 128);
    }
    REQUIRE(engine.master_rms() < 0.01F);
    REQUIRE(engine.part_rms(PartId::bass) < 0.01F);
}
