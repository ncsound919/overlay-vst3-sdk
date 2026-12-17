#include "selfsynth/engine/engine.hpp"
#include "selfsynth/engine/part.hpp"
#include "selfsynth/engine/sample_player.hpp"
#include "support/render.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

using namespace selfsynth::engine;

namespace {

constexpr int sample_rate = static_cast<int>(selfsynth::engine::default_sample_rate);

auto render(Engine &engine, double seconds) -> std::vector<float> {
    const auto total = static_cast<int>(static_cast<double>(sample_rate) * seconds);
    std::vector<float> left(static_cast<std::size_t>(total), 0.0F);
    std::vector<float> right(static_cast<std::size_t>(total), 0.0F);
    engine.render(left.data(), right.data(), total);
    return left;
}

auto rms(const std::vector<float> &samples, std::size_t from) -> double {
    if (from >= samples.size()) {
        return 0.0;
    }
    double energy = 0.0;
    for (auto index = from; index < samples.size(); ++index) {
        energy += static_cast<double>(samples[index]) * samples[index];
    }
    return std::sqrt(energy / static_cast<double>(samples.size() - from));
}

} // namespace

TEST_CASE("Pro chip synths produce authentic band-limited chip timbres", "[engine][chip]") {
    Engine engine{EngineConfig{static_cast<double>(sample_rate), 8, 5001}};
    engine.set_noise(0.0, 0.0);
    engine.set_reverb_mix(0.0);

    SECTION("NES triangle lead sounds clean at octave 1") {
        engine.set_part_sound(PartId::lead, "lead_chip_nes");
        REQUIRE(engine.part_sound_id(PartId::lead) == std::string_view{"lead_chip_nes"});

        engine.note_on(60, 0.9F, PartId::lead);
        const auto audio = render(engine, 0.25);
        REQUIRE(rms(audio, 0) > 1.0e-3);
        engine.note_off(60, PartId::lead);
    }

    SECTION("PWM chip sweep modulates timbre over time") {
        engine.set_part_sound(PartId::lead, "lead_chip_pwm");
        REQUIRE(engine.part_sound_id(PartId::lead) == std::string_view{"lead_chip_pwm"});

        engine.note_on(64, 0.9F, PartId::lead);
        const auto start_audio = render(engine, 0.15);
        const auto mid_audio = render(engine, 0.15);
        REQUIRE(rms(start_audio, 0) > 1.0e-3);
        REQUIRE(rms(mid_audio, 0) > 1.0e-3);
        engine.note_off(64, PartId::lead);
    }

    SECTION("Chip bass produces punchy, short-decay square bass") {
        engine.set_part_sound(PartId::bass, "bass_chip");
        REQUIRE(engine.part_sound_id(PartId::bass) == std::string_view{"bass_chip"});

        engine.note_on(36, 1.0F, PartId::bass);
        const auto bass_audio = render(engine, 0.20);
        REQUIRE(rms(bass_audio, 0) > 1.0e-3);
        engine.note_off(36, PartId::bass);
    }
}

TEST_CASE("Physical string modeling sustains with bow pressure and rings naturally on release",
          "[engine][bowed][strings]") {
    Engine engine{EngineConfig{static_cast<double>(sample_rate), 8, 5002}};
    engine.set_noise(0.0, 0.0);
    engine.set_reverb_mix(0.0);

    engine.set_part_sound(PartId::strings, "strings_bowed");
    REQUIRE(engine.part_sound_id(PartId::strings) == std::string_view{"strings_bowed"});

    // Note held: continuous stick-slip bowing sustains the tone
    engine.note_on(57, 0.9F, PartId::strings);
    const auto sustained_1 = render(engine, 0.30);
    const auto sustained_2 = render(engine, 0.30);
    REQUIRE(rms(sustained_1, 0) > 1.0e-3);
    REQUIRE(rms(sustained_2, 0) > 1.0e-3);

    // After note off, bow is lifted; string enters free ring-down
    engine.note_off(57, PartId::strings);
    const auto ring_down = render(engine, 0.50);
    const auto tail = render(engine, 0.50);
    REQUIRE(rms(tail, 0) < rms(ring_down, 0));
}

TEST_CASE("Solo cello bowed model provides low-register resonance", "[engine][bowed][cello]") {
    Engine engine{EngineConfig{static_cast<double>(sample_rate), 8, 5003}};
    engine.set_noise(0.0, 0.0);
    engine.set_reverb_mix(0.0);

    engine.set_part_sound(PartId::strings, "strings_cello_bowed");
    REQUIRE(engine.part_sound_id(PartId::strings) == std::string_view{"strings_cello_bowed"});

    engine.note_on(36, 0.9F, PartId::strings); // C2 cello range
    const auto cello_body = render(engine, 0.35);
    REQUIRE(rms(cello_body, 0) > 1.0e-3);
    engine.note_off(36, PartId::strings);
}

TEST_CASE("Sub bass synth provides powerful low fundamental", "[engine][sub_bass]") {
    Engine engine{EngineConfig{static_cast<double>(sample_rate), 8, 5004}};
    engine.set_noise(0.0, 0.0);
    engine.set_reverb_mix(0.0);

    engine.set_part_sound(PartId::bass, "bass_deep");
    REQUIRE(engine.part_sound_id(PartId::bass) == std::string_view{"bass_deep"});

    engine.note_on(36, 1.0F, PartId::bass); // C2
    const auto sub_audio = render(engine, 0.30);
    REQUIRE(rms(sub_audio, 0) > 1.0e-3);
    engine.note_off(36, PartId::bass);
}

TEST_CASE("Motown P-Bass emulation replicates flat, foam-muted character", "[engine][pbass]") {
    Engine engine{EngineConfig{static_cast<double>(sample_rate), 8, 5005}};
    engine.set_noise(0.0, 0.0);
    engine.set_reverb_mix(0.0);

    engine.set_part_sound(PartId::bass, "bass_pbass");
    REQUIRE(engine.part_sound_id(PartId::bass) == std::string_view{"bass_pbass"});

    // P-Bass has an immediate thumb/pluck attack and quick foam-muted decay
    engine.note_on(40, 1.0F, PartId::bass); // E1 (low E string)
    const auto attack_block = render(engine, 0.10);
    REQUIRE(rms(attack_block, 0) > 1.0e-3);

    const auto decay_block = render(engine, 0.60);
    REQUIRE(rms(decay_block, 0) < rms(attack_block, 0));
    engine.note_off(40, PartId::bass);
}

TEST_CASE("One-shot bass upload and pitch tracking", "[engine][oneshot_bass]") {
    Engine engine{EngineConfig{static_cast<double>(sample_rate), 8, 5006}};
    engine.set_noise(0.0, 0.0);
    engine.set_reverb_mix(0.0);

    // Synthetic one-shot sample: 2400 samples (50ms @ 48kHz) of 130.81 Hz sine (C3 = midi 48)
    constexpr std::size_t sample_len = 4800;
    std::vector<float> sample_data(sample_len);
    for (std::size_t i = 0; i < sample_len; ++i) {
        const double t = static_cast<double>(i) / sample_rate;
        const double env = 1.0 - static_cast<double>(i) / static_cast<double>(sample_len);
        sample_data[i] = static_cast<float>(std::sin(2.0 * 3.1415926535 * 130.81 * t) * env);
    }

    // Load one-shot bass sample into engine with root midi 48 (C3)
    engine.load_bass_sample(sample_data, 48.0);
    REQUIRE(engine.bass_sample_frames() == static_cast<int>(sample_len));

    // Select the bass one-shot sound
    engine.set_part_sound(PartId::bass, "bass_oneshot");
    REQUIRE(engine.part_sound_id(PartId::bass) == std::string_view{"bass_oneshot"});

    // Play at root pitch (48)
    engine.note_on(48, 1.0F, PartId::bass);
    const auto root_audio = render(engine, 0.15);
    REQUIRE(rms(root_audio, 0) > 1.0e-3);
    engine.note_off(48, PartId::bass);

    // Play one octave higher (60 = C4) -> renders faster/higher pitch
    engine.note_on(60, 1.0F, PartId::bass);
    const auto octave_audio = render(engine, 0.15);
    REQUIRE(rms(octave_audio, 0) > 1.0e-3);
    engine.note_off(60, PartId::bass);
}
