#include "selfsynth/engine/drumkit.hpp"
#include "selfsynth/engine/engine.hpp"
#include "selfsynth/engine/pack.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

using namespace selfsynth;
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

TEST_CASE("The instrument catalogue covers seven parts with three sounds each", "[engine][parts]") {
    REQUIRE(part_count == 7);
    REQUIRE(all_parts.size() == 7);
    REQUIRE(parse_part("guitar") == PartId::guitar);
    REQUIRE(parse_part("strings") == PartId::strings);

    for (const auto part : all_parts) {
        const auto sounds = part_sounds(part);
        REQUIRE(sounds.size() == 3);
        for (const auto &sound : sounds) {
            REQUIRE_FALSE(sound.id.empty());
            REQUIRE(find_sound(part, sound.id) != nullptr);
            REQUIRE(sound_index(part, sound.id) >= 0);
        }
    }
}

TEST_CASE("A plucked guitar voice rings and then decays", "[engine][parts][pluck]") {
    Engine engine{EngineConfig{static_cast<double>(sample_rate), 16, 4242}};
    engine.set_noise(0.0, 0.0);
    engine.set_reverb_mix(0.0);
    engine.set_part_sound(PartId::guitar, "guitar_nylon");
    engine.set_part_gain(PartId::guitar, 1.0F);

    engine.note_on(64, 1.0F, PartId::guitar);
    const auto body = render(engine, 0.30);
    REQUIRE(rms(body, 0) > 1.0e-4);

    // The delay line decays by itself; nothing else is playing.
    engine.note_off(64, PartId::guitar);
    const auto tail = render(engine, 1.2);
    REQUIRE(rms(tail, tail.size() / 2) < rms(body, 0));
    REQUIRE(engine.active_voices() <= 1);
}

TEST_CASE("Swapping a guitar sound changes only the guitar channel", "[engine][parts]") {
    Engine engine{EngineConfig{static_cast<double>(sample_rate), 16, 4243}};
    engine.set_part_sound(PartId::guitar, "guitar_funk");
    REQUIRE(engine.part_sound_id(PartId::guitar) == std::string_view{"guitar_funk"});
    REQUIRE(engine.part_sound_id(PartId::strings) == std::string_view{"strings_ensemble"});
    REQUIRE(engine.part_sound_id(PartId::lead) == std::string_view{"lead_chip"});
}

TEST_CASE("Drum kits load as whole one-shot sets", "[engine][drums][kit]") {
    const auto kits = drum_kit_catalog();
    REQUIRE(kits.size() == 3);
    REQUIRE(find_drum_kit("drums_machine") != nullptr);
    REQUIRE(find_drum_kit("not_a_kit") == nullptr);

    // Every kit addresses a real drum sound id and defines all four voices.
    for (const auto &kit : kits) {
        REQUIRE(find_sound(PartId::drums, kit.id) != nullptr);
        REQUIRE(kit.shots.size() == 4);
        for (const auto &shot : kit.shots) {
            REQUIRE(shot.decay_s > 0.0);
            REQUIRE(shot.pitch_hz > 0.0);
            REQUIRE(shot.cutoff_hz > 0.0);
        }
    }

    const auto &studio = *find_drum_kit("drums_studio");
    const auto &machine = *find_drum_kit("drums_machine");
    // Machine kit: deeper kick, longer clap — the differences are audible.
    REQUIRE(machine.shots[0].pitch_hz < studio.shots[0].pitch_hz);
    REQUIRE(machine.shots[3].decay_s > studio.shots[3].decay_s);

    Engine engine{EngineConfig{static_cast<double>(sample_rate), 8, 91}};
    engine.set_noise(0.0, 0.0);
    engine.set_part_sound(PartId::drums, "drums_machine");

    engine.trigger(DrumType::kick, 1.0F);
    const auto kick = render(engine, 0.4);
    REQUIRE(rms(kick, 0) > 1.0e-4);

    // Loading a kit never half-applies: the sound id and the kit id agree.
    REQUIRE(engine.part_sound_id(PartId::drums) == std::string_view{"drums_machine"});
}

TEST_CASE("A drum kit change is installed by the audio thread", "[engine][drums][kit][threading]") {
    Engine engine{EngineConfig{static_cast<double>(sample_rate), 8, 95}};
    REQUIRE(engine.drum_kit_id() == std::string_view{"drums_studio"});

    // The setter only publishes a request: it must not rewrite voice filters
    // while the audio thread is reading them.
    engine.set_part_sound(PartId::drums, "drums_machine");
    REQUIRE(engine.drum_kit_id() == std::string_view{"drums_studio"});

    // The next render (or trigger) services the request on the audio thread.
    (void)render(engine, 0.01);
    REQUIRE(engine.drum_kit_id() == std::string_view{"drums_machine"});
}

TEST_CASE("A loaded one-shot replaces one drum voice", "[engine][drums][sample]") {
    Engine engine{EngineConfig{static_cast<double>(sample_rate), 8, 93}};
    engine.set_noise(0.0, 0.0);
    engine.set_reverb_mix(0.0);

    const std::vector<float> click(4800, 0.5F);
    engine.load_drum_sample(DrumType::kick, click, static_cast<double>(sample_rate));
    REQUIRE(engine.drum_sample_frames(DrumType::kick) == 4800);
    REQUIRE(engine.drum_sample_frames(DrumType::snare) == 0);

    engine.trigger(DrumType::kick, 1.0F);
    const auto left = render(engine, 0.25);
    REQUIRE(rms(left, 0) > 1.0e-3);

    // A silent one-shot proves the sample replaces the synth voice instead of
    // layering on top of it: if the modelled kick still ran, this would sound.
    const std::vector<float> silence(4800, 0.0F);
    engine.load_drum_sample(DrumType::kick, silence, static_cast<double>(sample_rate));
    REQUIRE(engine.drum_sample_frames(DrumType::kick) == 4800);
    // Clear the previous kick's tail so this measures the silent one-shot alone.
    engine.reset();
    engine.trigger(DrumType::kick, 1.0F);
    const auto muted = render(engine, 0.25);
    REQUIRE(rms(muted, 0) < 1.0e-6);

    const std::vector<float> empty;
    engine.load_drum_sample(DrumType::snare, empty, static_cast<double>(sample_rate));
    REQUIRE(engine.drum_sample_frames(DrumType::snare) == 0);
}

TEST_CASE("Dexed and Helm engine models re-voice the synth", "[engine][engines]") {
    const auto render_model = [](SynthEngine model, std::vector<float> &out) {
        Engine engine{EngineConfig{static_cast<double>(sample_rate), 8, 4242}};
        engine.set_noise(0.0, 0.0);
        engine.set_reverb_mix(0.0);
        engine.set_engine(model);
        REQUIRE(engine.engine_mode() == model);
        engine.set_part_sound(PartId::keys, "keys_electric");
        engine.note_on(60, 1.0F, PartId::keys);
        out = render(engine, 0.20);
    };

    std::vector<float> native;
    std::vector<float> dexed;
    std::vector<float> helm;
    render_model(SynthEngine::native, native);
    render_model(SynthEngine::dexed, dexed);
    render_model(SynthEngine::helm, helm);

    REQUIRE(rms(native, 0) > 1.0e-4);
    REQUIRE(rms(dexed, 0) > 1.0e-4);
    REQUIRE(rms(helm, 0) > 1.0e-4);

    // The models must actually change the waveform, not just the label.
    double dexed_delta = 0.0;
    double helm_delta = 0.0;
    for (std::size_t index = 0; index < native.size(); ++index) {
        dexed_delta += std::abs(dexed[index] - native[index]);
        helm_delta += std::abs(helm[index] - native[index]);
    }
    REQUIRE(dexed_delta > 1.0);
    REQUIRE(helm_delta > 1.0);
}

TEST_CASE("Packs name every part, including guitar and strings", "[engine][pack][parts]") {
    Engine engine{EngineConfig{static_cast<double>(sample_rate), 8, 92}};
    engine.apply_patch(default_patch());

    REQUIRE(engine.part_sound_id(PartId::guitar) == std::string_view{"guitar_nylon"});
    REQUIRE(engine.part_sound_id(PartId::strings) == std::string_view{"strings_ensemble"});
    REQUIRE(engine.part_state(PartId::drums).delay_send == Catch::Approx(0.0));
    REQUIRE(engine.part_state(PartId::guitar).gain == Catch::Approx(0.52));
    REQUIRE(engine.part_state(PartId::strings).pan == Catch::Approx(0.32));
}
