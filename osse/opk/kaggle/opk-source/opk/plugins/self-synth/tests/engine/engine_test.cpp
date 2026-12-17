#include "selfsynth/engine/character.hpp"
#include "selfsynth/engine/engine.hpp"
#include "selfsynth/engine/envelope.hpp"
#include "selfsynth/engine/filter.hpp"
#include "selfsynth/engine/oscillator.hpp"
#include "selfsynth/engine/pack.hpp"

#include "support/wav.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <vector>

using namespace selfsynth;
using namespace selfsynth::engine;
using selfsynth::test_support::goertzel_power;
using selfsynth::test_support::read_wav_mono;
using selfsynth::test_support::write_wav_mono;

namespace {

constexpr int sample_rate = static_cast<int>(selfsynth::engine::default_sample_rate);
constexpr int block_size = 128;

struct StereoRender {
    std::vector<float> left;
    std::vector<float> right;
};

auto render_reference() -> StereoRender {
    Engine engine{EngineConfig{sample_rate, 8, 1234}};
    engine.set_master_gain(0.8F);
    engine.set_chorus_mix(0.25);
    engine.set_tape_mix(0.2);
    engine.set_tape_drive(1.4);
    engine.note_on(60, 0.8F);
    engine.note_on(64, 0.8F);
    engine.note_on(67, 0.8F);

    constexpr int total_frames = sample_rate * 3 / 2;
    StereoRender render;
    render.left.resize(total_frames);
    render.right.resize(total_frames);

    for (int offset = 0; offset < total_frames; offset += block_size) {
        const auto frames = std::min(block_size, total_frames - offset);
        if (offset == 0) {
            engine.trigger(DrumType::kick, 0.9F);
        }
        if (offset == sample_rate / 4) {
            engine.trigger(DrumType::snare, 0.7F);
        }
        if (offset == sample_rate / 2) {
            engine.trigger(DrumType::hat, 0.5F);
        }
        if (offset == sample_rate) {
            engine.all_notes_off();
        }
        engine.render(render.left.data() + offset, render.right.data() + offset, frames);
    }
    return render;
}

auto wav_path() -> std::filesystem::path {
    return std::filesystem::path{SELF_SYNTH_GOLDEN_DIR} / "engine_reference.wav";
}

} // namespace

TEST_CASE("Oscillator tracks its requested frequency", "[engine][oscillator]") {
    Oscillator oscillator;
    oscillator.prepare(sample_rate);
    oscillator.set_waveform(Waveform::sine);
    oscillator.set_frequency(440.0);

    int crossings = 0;
    auto previous = oscillator.next();
    for (int index = 1; index < sample_rate; ++index) {
        const auto current = oscillator.next();
        if (previous <= 0.0F && current > 0.0F) {
            ++crossings;
        }
        previous = current;
    }
    REQUIRE(crossings >= 438);
    REQUIRE(crossings <= 442);
}

TEST_CASE("Band-limited oscillator stays bounded", "[engine][oscillator]") {
    Oscillator oscillator;
    oscillator.prepare(sample_rate);
    oscillator.set_frequency(2000.0);
    for (const auto waveform :
         {Waveform::saw, Waveform::square, Waveform::triangle, Waveform::pulse}) {
        oscillator.set_waveform(waveform);
        for (int index = 0; index < 4096; ++index) {
            const auto value = oscillator.next();
            REQUIRE(std::abs(value) < 1.5F);
            REQUIRE(std::isfinite(value));
        }
    }
}

TEST_CASE("Low-pass filter attenuates high frequencies", "[engine][filter]") {
    StateVariableFilter filter;
    filter.prepare(sample_rate);
    filter.set_mode(FilterMode::lowpass);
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
    REQUIRE(rms < 0.1);
}

TEST_CASE("Envelope reaches sustain and releases to idle", "[engine][envelope]") {
    AdsrEnvelope envelope;
    envelope.prepare(sample_rate);
    envelope.set_attack(0.001);
    envelope.set_decay(0.01);
    envelope.set_sustain(0.5);
    envelope.set_release(0.01);

    envelope.note_on();
    for (int index = 0; index < sample_rate / 10; ++index) {
        (void)envelope.next();
    }
    REQUIRE(envelope.stage() == EnvelopeStage::sustain);
    REQUIRE(envelope.level() == Catch::Approx(0.5).margin(0.01));

    envelope.note_off();
    for (int index = 0; index < sample_rate / 2 && envelope.active(); ++index) {
        (void)envelope.next();
    }
    REQUIRE_FALSE(envelope.active());
    REQUIRE(envelope.level() == 0.0);
}

TEST_CASE("Bit crusher quantises to the requested depth", "[engine][character]") {
    BitCrusher crusher;
    crusher.prepare(sample_rate);
    crusher.set_bits(4);
    crusher.set_hold(1);

    const auto low = crusher.process(-0.99F);
    const auto high = crusher.process(0.99F);
    REQUIRE(low < high);
    for (int index = 0; index < 128; ++index) {
        const auto value = crusher.process(static_cast<float>(index) / 128.0F);
        REQUIRE(std::abs(value - std::round(value * 7.5F) / 7.5F) < 1.0e-5F);
    }
}

TEST_CASE("Drum kit renders finite, decaying audio", "[engine][drums]") {
    DrumKit kit;
    kit.prepare(sample_rate, 42);
    kit.trigger(DrumType::kick, 1.0F);
    kit.trigger(DrumType::snare, 1.0F);
    kit.trigger(DrumType::hat, 1.0F);
    kit.trigger(DrumType::clap, 1.0F);

    std::vector<float> left(sample_rate, 0.0F);
    std::vector<float> right(sample_rate, 0.0F);
    kit.render(left.data(), right.data(), sample_rate);

    for (const auto value : left) {
        REQUIRE(std::isfinite(value));
        REQUIRE(std::abs(value) < 8.0F);
    }
    REQUIRE(std::abs(left.front()) > 0.0F);
    REQUIRE(std::abs(left.back()) < std::abs(left.front()));
}

TEST_CASE("Engine render is deterministic for a fixed seed", "[engine][determinism]") {
    const auto first = render_reference();
    const auto second = render_reference();
    REQUIRE(first.left == second.left);
    REQUIRE(first.right == second.right);
}

TEST_CASE("Engine output is finite and within bounds", "[engine][safety]") {
    const auto render = render_reference();
    for (std::size_t index = 0; index < render.left.size(); ++index) {
        REQUIRE(std::isfinite(render.left[index]));
        REQUIRE(std::isfinite(render.right[index]));
        REQUIRE(std::abs(render.left[index]) <= 16.0F);
        REQUIRE(std::abs(render.right[index]) <= 16.0F);
    }
}

TEST_CASE("Master DC blocker removes offset and keeps audio", "[engine][dc]") {
    fx::DcBlocker blocker;
    blocker.prepare(sample_rate);

    // A constant offset decays to inaudibility within two seconds.
    constexpr double input_left = 0.25;
    constexpr double input_right = -0.25;
    double left = input_left;
    double right = input_right;
    for (int index = 0; index < sample_rate * 2; ++index) {
        left = input_left;
        right = input_right;
        blocker.process(left, right);
    }
    REQUIRE(std::abs(left) < 1.0e-4);
    REQUIRE(std::abs(right) < 1.0e-4);

    // A 100 Hz tone passes with essentially unchanged level.
    blocker.reset();
    constexpr double pi = 3.14159265358979323846;
    constexpr int count = sample_rate / 2;
    constexpr int settle = sample_rate / 20;
    double energy = 0.0;
    for (int index = 0; index < count; ++index) {
        const auto value = std::sin(2.0 * pi * 100.0 * static_cast<double>(index) / sample_rate);
        double sample_left = value;
        double sample_right = value;
        blocker.process(sample_left, sample_right);
        if (index >= settle) {
            energy += sample_left * sample_left;
        }
    }
    const auto rms = std::sqrt(energy / static_cast<double>(count - settle));
    REQUIRE(rms > 0.65);
}

TEST_CASE("Master DC blocker behaves across sample rates", "[engine][dc][rates]") {
    constexpr double pi = 3.14159265358979323846;
    for (const int rate : {44100, 48000, 96000}) {
        INFO("sample rate: " << rate);
        fx::DcBlocker blocker;
        blocker.prepare(static_cast<double>(rate));

        // A 0.25 constant offset decays below 1e-3 within 1.5 seconds.
        double left = 0.25;
        double right = -0.25;
        const int settle = rate * 3 / 2;
        for (int index = 0; index < settle; ++index) {
            left = 0.25;
            right = -0.25;
            blocker.process(left, right);
        }
        REQUIRE(std::abs(left) < 1.0e-3);
        REQUIRE(std::abs(right) < 1.0e-3);

        // Reset (the engine's silence-reset contract) makes zeros exact.
        blocker.reset();
        for (int index = 0; index < 64; ++index) {
            left = 0.0;
            right = 0.0;
            blocker.process(left, right);
        }
        REQUIRE(left == 0.0);
        REQUIRE(right == 0.0);

        // A 100 Hz tone passes with essentially unchanged level.
        blocker.reset();
        const int count = rate / 2;
        const int skip = rate / 20;
        double energy = 0.0;
        for (int index = 0; index < count; ++index) {
            const auto value =
                std::sin(2.0 * pi * 100.0 * static_cast<double>(index) / static_cast<double>(rate));
            double sample_left = value;
            double sample_right = value;
            blocker.process(sample_left, sample_right);
            if (index >= skip) {
                energy += sample_left * sample_left;
            }
        }
        const auto rms = std::sqrt(energy / static_cast<double>(count - skip));
        REQUIRE(rms > 0.65);
    }
}

TEST_CASE("Engine renders comfortably faster than real time", "[engine][profile]") {
    Engine engine{EngineConfig{sample_rate, 16, 7}};
    engine.note_on(60, 0.8F);
    engine.note_on(64, 0.8F);
    engine.note_on(67, 0.8F);
    engine.note_on(72, 0.8F);

    std::vector<float> left(block_size);
    std::vector<float> right(block_size);
    const auto start = std::chrono::steady_clock::now();
    constexpr int blocks = sample_rate / block_size * 10;
    for (int index = 0; index < blocks; ++index) {
        engine.render(left.data(), right.data(), block_size);
    }
    const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start);
    std::printf("factory profile: %.1f us per 128-frame block, %.2fx real time\n",
                elapsed.count() * 1.0e6 / static_cast<double>(blocks), elapsed.count() / 10.0);

#ifdef NDEBUG
    // Optimised builds carry the real-time gate: 10 s of 4-voice audio must
    // render in under 10 s wall time. Measured ~1.4 s (Release, MSVC 19.44,
    // desktop x64, Nov 2026) — roughly 7x headroom per block on average.
    REQUIRE(elapsed.count() < 10.0);
#else
    // Debug builds disable optimisation, so wall time measures codegen, not
    // the product. Keep a completion-sanity bound so a hang or pathological
    // regression still fails the suite; real-time headroom is proven by the
    // Release run above.
    REQUIRE(elapsed.count() < 60.0);
#endif
}

TEST_CASE("Engine holds its block budget with the whole chain engaged", "[engine][profile]") {
    Engine engine{EngineConfig{sample_rate, 24, 7}};

    // Every voice on the ladder model, every rack module dialled in, and the
    // tape stage hot enough to be oversampling: the worst case the engine can be
    // asked to render, measured the same way as the factory profile above.
    for (const auto part : {PartId::pad, PartId::keys, PartId::bass, PartId::lead}) {
        engine.set_part_tone(part, patch_detail::ladder_tone(default_sound(part).tone));
    }
    engine.set_fx(patch_detail::rack(
        0.50, 0.30, 0.35, 2.50, true, 9, 2, 0.0006, 0.0, 0.35, 0.70, 0.30,
        fx::FlangerParams{.mix = 0.30, .rate_hz = 0.45, .depth = 0.40, .feedback = 0.70},
        fx::PhaserParams{.mix = 0.30, .rate_hz = 0.40, .depth = 0.50, .feedback = 0.60}, 1.40));

    engine.note_on(60, 0.8F, PartId::keys);
    engine.note_on(64, 0.8F, PartId::keys);
    engine.note_on(67, 0.8F, PartId::pad);
    engine.note_on(72, 0.8F, PartId::pad);
    engine.note_on(40, 0.9F, PartId::bass);
    engine.note_on(76, 0.7F, PartId::lead);

    std::vector<float> left(block_size);
    std::vector<float> right(block_size);
    const auto start = std::chrono::steady_clock::now();
    constexpr int blocks = sample_rate / block_size * 10;
    for (int index = 0; index < blocks; ++index) {
        engine.render(left.data(), right.data(), block_size);
    }
    const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start);
    const auto per_block_us = elapsed.count() * 1.0e6 / static_cast<double>(blocks);
    std::printf("hot chain: %.1f us per 128-frame block, %.2fx real time\n", per_block_us,
                elapsed.count() / 10.0);

#ifdef NDEBUG
    REQUIRE(elapsed.count() < 10.0);
#else
    REQUIRE(elapsed.count() < 60.0);
#endif
}

TEST_CASE("Golden audio fixture matches within tolerance", "[engine][golden]") {
    const auto render = render_reference();

    if (std::getenv("SELF_SYNTH_WRITE_GOLDEN") != nullptr) {
        write_wav_mono(wav_path(), sample_rate, render.left);
    }

    const auto golden = read_wav_mono(wav_path());
    REQUIRE(golden.sample_rate == sample_rate);
    REQUIRE(golden.samples.size() == render.left.size());

    double energy = 0.0;
    double maximum = 0.0;
    for (std::size_t index = 0; index < golden.samples.size(); ++index) {
        const double difference = std::abs(golden.samples[index] - render.left[index]);
        energy += difference * difference;
        maximum = std::max(maximum, difference);
    }
    const auto rms = std::sqrt(energy / static_cast<double>(golden.samples.size()));
    REQUIRE(maximum < 1.0e-4);
    REQUIRE(rms < 2.0e-5);

    for (const auto frequency : {261.63, 329.63, 392.0}) {
        const auto expected = goertzel_power(golden.samples, frequency, sample_rate);
        const auto actual = goertzel_power(render.left, frequency, sample_rate);
        REQUIRE(expected > 0.0);
        REQUIRE(std::abs(actual - expected) / expected < 0.02);
    }
}

namespace {

/// Doubles every sample and counts the blocks it was handed.
class DoublingChain final : public IAudioChain {
  public:
    void process(Sample *left, Sample *right, int frames) noexcept override {
        ++blocks;
        for (int frame = 0; frame < frames; ++frame) {
            left[frame] *= 2.0F;
            right[frame] *= 2.0F;
        }
    }

    int blocks{0};
};

} // namespace

TEST_CASE("Engine runs the host chain once per block on the finished mix", "[engine][chain]") {
    Engine engine{EngineConfig{sample_rate, 8, 4242}};
    engine.note_on(60, 0.9F);

    std::vector<float> scratch_left(block_size, 0.0F);
    std::vector<float> scratch_right(block_size, 0.0F);

    // Let the master gain settle so the comparison is steady state.
    for (int block = 0; block < 4; ++block) {
        engine.render(scratch_left.data(), scratch_right.data(), block_size);
    }

    std::vector<float> reference_left(block_size, 0.0F);
    std::vector<float> reference_right(block_size, 0.0F);
    engine.render(reference_left.data(), reference_right.data(), block_size);

    Engine doubled{EngineConfig{sample_rate, 8, 4242}};
    doubled.note_on(60, 0.9F);
    for (int block = 0; block < 4; ++block) {
        doubled.render(scratch_left.data(), scratch_right.data(), block_size);
    }

    DoublingChain chain;
    doubled.set_audio_chain(&chain);
    std::vector<float> chained_left(block_size, 0.0F);
    std::vector<float> chained_right(block_size, 0.0F);
    doubled.render(chained_left.data(), chained_right.data(), block_size);

    REQUIRE(chain.blocks == 1);

    float loudest = 0.0F;
    for (const auto sample : reference_left) {
        if (std::abs(sample) > loudest) {
            loudest = std::abs(sample);
        }
    }
    REQUIRE(loudest > 1.0e-4F);

    for (std::size_t frame = 0; frame < reference_left.size(); ++frame) {
        REQUIRE(chained_left[frame] == Catch::Approx(2.0F * reference_left[frame]));
        REQUIRE(chained_right[frame] == Catch::Approx(2.0F * reference_right[frame]));
    }

    // Detaching stops the chain entirely.
    doubled.set_audio_chain(nullptr);
    std::vector<float> plain_left(block_size, 0.0F);
    std::vector<float> plain_right(block_size, 0.0F);
    doubled.render(plain_left.data(), plain_right.data(), block_size);
    REQUIRE(chain.blocks == 1);
}
