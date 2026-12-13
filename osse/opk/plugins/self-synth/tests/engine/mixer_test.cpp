#include "selfsynth/engine/engine.hpp"

#include "support/wav.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

using namespace selfsynth;
using namespace selfsynth::engine;
using selfsynth::test_support::goertzel_power;

namespace {

constexpr int sample_rate = static_cast<int>(selfsynth::engine::default_sample_rate);
constexpr int block_size = 128;

struct Render {
    std::vector<float> left;
    std::vector<float> right;
};

auto render_for(Engine &engine, double seconds) -> Render {
    const auto total = static_cast<int>(static_cast<double>(sample_rate) * seconds);
    Render render;
    render.left.assign(static_cast<std::size_t>(total), 0.0F);
    render.right.assign(static_cast<std::size_t>(total), 0.0F);
    for (int offset = 0; offset < total; offset += block_size) {
        const auto frames = std::min(block_size, total - offset);
        engine.render(render.left.data() + offset, render.right.data() + offset, frames);
    }
    return render;
}

auto rms_of(const std::vector<float> &samples) -> double {
    double energy = 0.0;
    for (const auto value : samples) {
        energy += static_cast<double>(value) * value;
    }
    return std::sqrt(energy / static_cast<double>(std::max<std::size_t>(1, samples.size())));
}

auto rms_window(const std::vector<float> &samples, std::size_t from, std::size_t to) -> double {
    const auto begin = std::min(from, samples.size());
    const auto end = std::min(to, samples.size());
    if (end <= begin) {
        return 0.0;
    }
    double energy = 0.0;
    for (auto index = begin; index < end; ++index) {
        energy += static_cast<double>(samples[index]) * samples[index];
    }
    return std::sqrt(energy / static_cast<double>(end - begin));
}

auto spectrum_for(Engine &engine) -> SpectrumFrame {
    SpectrumFrame frame;
    REQUIRE(engine.analyse(frame));
    return frame;
}

auto loudest_band(const SpectrumFrame &frame) -> int {
    int best = 0;
    for (int band = 1; band < spectrum_bands; ++band) {
        if (frame.bands[static_cast<std::size_t>(band)] >
            frame.bands[static_cast<std::size_t>(best)]) {
            best = band;
        }
    }
    return best;
}

} // namespace

TEST_CASE("Part mute silences only that channel", "[engine][mixer]") {
    Engine engine{EngineConfig{sample_rate, 12, 11}};
    engine.set_noise(0.0, 0.0);
    engine.set_reverb_mix(0.0);
    engine.note_on(60, 0.9F, PartId::pad);

    const auto open = render_for(engine, 0.25);
    REQUIRE(rms_of(open.left) > 1.0e-4);

    engine.set_part_muted(PartId::pad, true);
    const auto muted = render_for(engine, 0.5);
    // Ignore the gain-smoothing ramp at the start of the muted block.
    const auto muted_tail = rms_window(muted.left, muted.left.size() / 2, muted.left.size());
    REQUIRE(muted_tail < rms_of(open.left) * 0.02);

    engine.set_part_muted(PartId::pad, false);
    const auto restored = render_for(engine, 0.25);
    REQUIRE(rms_of(restored.left) > 1.0e-4);
}

TEST_CASE("Solo silences every other part", "[engine][mixer]") {
    Engine engine{EngineConfig{sample_rate, 16, 22}};
    engine.set_noise(0.0, 0.0);
    engine.set_reverb_mix(0.0);
    engine.note_on(60, 0.9F, PartId::pad);
    engine.note_on(48, 0.9F, PartId::bass);

    // Pad fundamental at 261.63 Hz, bass octave-down sine at 130.8 Hz.
    const auto both = render_for(engine, 0.3);
    const auto pad_alone = goertzel_power(both.left, 261.63, sample_rate);
    REQUIRE(pad_alone > 0.0);

    engine.set_part_solo(PartId::bass, true);
    const auto soloed = render_for(engine, 0.3);
    const auto pad_soloed = goertzel_power(soloed.left, 261.63, sample_rate);
    const auto bass_soloed = goertzel_power(soloed.left, 130.81, sample_rate);

    REQUIRE(pad_soloed < pad_alone * 0.2);
    REQUIRE(bass_soloed > 0.0);
    REQUIRE(engine.any_solo());
}

TEST_CASE("Pan moves a part across the stereo field", "[engine][mixer]") {
    Engine engine{EngineConfig{sample_rate, 12, 33}};
    engine.set_noise(0.0, 0.0);
    engine.set_reverb_mix(0.0);
    engine.set_part_tone(PartId::lead, PartTone{.kind = VoiceKind::chip,
                                                .waveform = Waveform::sine,
                                                .octave = 0,
                                                .unison_cents = 0.0,
                                                .unison_spread = 0.0,
                                                .sub_level = 0.0,
                                                .cutoff_hz = 9000.0,
                                                .attack = 0.005,
                                                .decay = 0.3,
                                                .sustain = 0.9,
                                                .release = 0.2,
                                                .level = 1.0,
                                                .reverb_send = 0.0});
    engine.set_part_pan(PartId::lead, -1.0F);
    engine.note_on(69, 1.0F, PartId::lead);

    const auto render = render_for(engine, 0.25);
    REQUIRE(rms_of(render.left) > rms_of(render.right) * 2.0);
}

TEST_CASE("Replacing one part's sound changes only that part", "[engine][mixer][sound]") {
    Engine engine{EngineConfig{sample_rate, 12, 44}};
    engine.set_noise(0.0, 0.0);
    engine.set_reverb_mix(0.0);

    // Air Choir is a dark triangle (1.6 kHz corner); Glass Strings is a bright
    // pulse at 4.2 kHz. Summing several probes avoids landing on a pulse null.
    const auto brightness = [](const std::vector<float> &samples) {
        double total = 0.0;
        for (const auto frequency : {2000.0, 3000.0, 4000.0, 5000.0, 6000.0}) {
            total += goertzel_power(samples, frequency, sample_rate);
        }
        return total;
    };

    engine.set_part_sound(PartId::pad, "pad_air");
    engine.note_on(60, 0.9F, PartId::pad);
    const auto air = render_for(engine, 0.4);
    const auto air_high = brightness(air.left);
    REQUIRE(engine.part_sound_id(PartId::pad) == std::string_view{"pad_air"});

    engine.all_notes_off();
    (void)render_for(engine, 0.8);

    engine.set_part_sound(PartId::pad, "pad_glass");
    engine.note_on(60, 0.9F, PartId::pad);
    const auto glass = render_for(engine, 0.4);
    const auto glass_high = brightness(glass.left);

    REQUIRE(engine.part_sound_id(PartId::pad) == std::string_view{"pad_glass"});
    REQUIRE(glass_high > air_high * 1.5);

    // An unknown id is refused instead of half-applied.
    engine.set_part_sound(PartId::pad, "not_a_sound");
    REQUIRE(engine.part_sound_id(PartId::pad) == std::string_view{"pad_glass"});
}

TEST_CASE("Every part exposes a complete sound catalogue", "[engine][sound]") {
    for (const auto part : all_parts) {
        const auto sounds = part_sounds(part);
        REQUIRE(sounds.size() == static_cast<std::size_t>(sounds_per_part));
        for (const auto &sound : sounds) {
            REQUIRE_FALSE(sound.id.empty());
            REQUIRE_FALSE(sound.label.empty());
            REQUIRE(find_sound(part, sound.id) != nullptr);
            REQUIRE(sound_index(part, sound.id) >= 0);
        }
    }
    REQUIRE(parse_part("bass") == PartId::bass);
    REQUIRE(parse_part("strings") == PartId::strings);
    REQUIRE_FALSE(parse_part("horns").has_value());
}

TEST_CASE("Mixer state round-trips and clamps", "[engine][mixer]") {
    Engine engine{EngineConfig{sample_rate, 8, 55}};
    engine.set_part_gain(PartId::keys, 2.4F);
    engine.set_part_pan(PartId::keys, -3.0F);
    engine.set_part_muted(PartId::keys, true);
    engine.set_part_solo(PartId::keys, true);

    const auto state = engine.part_state(PartId::keys);
    REQUIRE(state.gain == Catch::Approx(1.5));
    REQUIRE(state.pan == Catch::Approx(-1.0));
    REQUIRE(state.muted);
    REQUIRE(state.solo);
    REQUIRE(state.sound_id == std::string_view{"keys_electric"});
}

TEST_CASE("Part meters follow the audio and fall silent afterwards", "[engine][meter]") {
    Engine engine{EngineConfig{sample_rate, 12, 66}};
    engine.set_noise(0.0, 0.0);
    engine.note_on(64, 0.9F, PartId::bass);
    (void)render_for(engine, 0.2);

    REQUIRE(engine.part_peak(PartId::bass) > 0.01F);
    REQUIRE(engine.part_peak(PartId::lead) < 0.001F);
    REQUIRE(engine.master_peak() > 0.01F);

    engine.all_notes_off();
    (void)render_for(engine, 2.0);
    REQUIRE(engine.part_peak(PartId::bass) < 0.01F);
}

TEST_CASE("Reverb adds a decaying stereo tail", "[engine][reverb]") {
    Engine engine{EngineConfig{sample_rate, 12, 77}};
    engine.set_noise(0.0, 0.0);
    engine.set_reverb_mix(0.6);
    engine.set_reverb_size(0.8);
    engine.set_part_tone(PartId::lead, PartTone{.kind = VoiceKind::chip,
                                                .waveform = Waveform::sine,
                                                .octave = 0,
                                                .unison_cents = 0.0,
                                                .unison_spread = 0.0,
                                                .sub_level = 0.0,
                                                .cutoff_hz = 9000.0,
                                                .attack = 0.002,
                                                .decay = 0.2,
                                                .sustain = 1.0,
                                                .release = 0.05,
                                                .level = 1.0,
                                                .reverb_send = 1.0});
    engine.set_part_sound(PartId::lead, "lead_chip");
    engine.note_on(72, 1.0F, PartId::lead);
    (void)render_for(engine, 0.25);
    engine.all_notes_off();

    const auto tail = render_for(engine, 2.0);
    const auto early = rms_window(tail.left, 0, 4800);
    const auto late = rms_window(tail.left, static_cast<std::size_t>(sample_rate) * 2 - 4800,
                                 static_cast<std::size_t>(sample_rate) * 2);
    REQUIRE(early > 1.0e-5);
    REQUIRE(late < early);
    REQUIRE(rms_of(tail.right) > 0.0);

    // The tail must be decorrelated: a mono reverb would fail this.
    double side_energy = 0.0;
    for (std::size_t index = 0; index < tail.left.size(); ++index) {
        const auto side = static_cast<double>(tail.left[index] - tail.right[index]);
        side_energy += side * side;
    }
    REQUIRE(side_energy > 0.0);
}

TEST_CASE("Chorus thickens the signal and stays deterministic", "[engine][chorus]") {
    auto play = [](double chorus_mix) {
        Engine engine{EngineConfig{sample_rate, 12, 77}};
        engine.set_noise(0.0, 0.0);
        engine.set_reverb_mix(0.0);
        engine.set_chorus_mix(chorus_mix);
        engine.set_part_tone(PartId::lead, PartTone{.kind = VoiceKind::chip,
                                                    .waveform = Waveform::sine,
                                                    .octave = 0,
                                                    .unison_cents = 0.0,
                                                    .unison_spread = 0.0,
                                                    .sub_level = 0.0,
                                                    .cutoff_hz = 9000.0,
                                                    .attack = 0.002,
                                                    .decay = 0.2,
                                                    .sustain = 1.0,
                                                    .release = 0.05,
                                                    .level = 1.0,
                                                    .reverb_send = 0.0});
        engine.set_part_sound(PartId::lead, "lead_chip");
        engine.note_on(72, 1.0F, PartId::lead);
        return render_for(engine, 0.5);
    };

    const auto dry = play(0.0);
    const auto wet = play(0.5);
    REQUIRE(rms_of(wet.left) > 1.0e-4);

    // The modulated delay line must audibly change the output.
    double difference = 0.0;
    for (std::size_t index = 0; index < dry.left.size(); ++index) {
        difference += std::abs(static_cast<double>(wet.left[index] - dry.left[index]));
        difference += std::abs(static_cast<double>(wet.right[index] - dry.right[index]));
    }
    REQUIRE(difference > 0.0);

    // Same seed, same settings: the chorus must null against itself.
    const auto wet_again = play(0.5);
    REQUIRE(wet_again.left == wet.left);
    REQUIRE(wet_again.right == wet.right);
}

TEST_CASE("Analysis reports the played octave and stays deterministic", "[engine][analysis]") {
    const auto play = [](int midi) {
        Engine engine{EngineConfig{sample_rate, 12, 88}};
        engine.set_noise(0.0, 0.0);
        engine.set_reverb_mix(0.0);
        engine.set_chorus_mix(0.0);
        engine.set_part_sound(PartId::bass, "bass_sub");
        engine.note_on(midi, 1.0F, PartId::bass);
        (void)render_for(engine, 0.4);
        return spectrum_for(engine);
    };

    const auto low = play(45);
    const auto high = play(57);

    REQUIRE(low.rms > 0.0F);
    REQUIRE(low.peak > 0.0F);
    REQUIRE(loudest_band(low) < spectrum_bands / 2);
    // An octave up moves the loudest band up by roughly one octave of bands.
    REQUIRE(loudest_band(high) > loudest_band(low));

    const auto again = play(45);
    REQUIRE(low.bands == again.bands);
    REQUIRE(low.wave == again.wave);
}

TEST_CASE("Analysis stays empty until a full window exists", "[engine][analysis]") {
    Engine engine{EngineConfig{sample_rate, 4, 99}};
    SpectrumFrame frame;
    REQUIRE_FALSE(engine.analyse(frame));

    (void)render_for(engine, 0.1);
    REQUIRE(engine.analyse(frame));
    REQUIRE(frame.peak >= 0.0F);
}
