#include "selfsynth/engine/engine.hpp"
#include "selfsynth/engine/pack.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <initializer_list>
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

auto rms(const std::vector<float> &samples) -> double {
    if (samples.empty()) {
        return 0.0;
    }
    double energy = 0.0;
    for (const auto value : samples) {
        energy += static_cast<double>(value) * value;
    }
    return std::sqrt(energy / static_cast<double>(samples.size()));
}

auto tone_of(PartId part, std::string_view id) -> PartTone {
    const auto *sound = find_sound(part, id);
    return sound != nullptr ? sound->tone : PartTone{};
}

auto stack_of(std::initializer_list<LayerSpec> specs) -> PartLayerSet {
    PartLayerSet stack{};
    int index = 0;
    for (const auto &spec : specs) {
        stack.layers[static_cast<std::size_t>(index)] = spec;
        stack.layers[static_cast<std::size_t>(index)].enabled = true;
        ++index;
    }
    stack.count = index;
    return stack;
}

} // namespace

TEST_CASE("A part can stack up to four voices and reports the stack", "[engine][layers]") {
    Engine engine{EngineConfig{sample_rate, 16, 501}};
    engine.set_noise(0.0, 0.0);

    const auto stack = stack_of({
        LayerSpec{tone_of(PartId::pad, "pad_velvet"), 1.0, 0.0, 0, 0.0},
        LayerSpec{tone_of(PartId::pad, "pad_glass"), 0.4, -0.5, 12, 4.0},
        LayerSpec{tone_of(PartId::pad, "pad_wavetable"), 0.3, 0.5, 0, -6.0},
    });
    engine.set_part_layers(PartId::pad, stack);

    REQUIRE(engine.part_layers(PartId::pad).count == 3);
    REQUIRE(engine.part_state(PartId::pad).layer_count == 3);

    engine.note_on(60, 0.8F, PartId::pad);
    REQUIRE(engine.active_voices() == 3);

    const auto audio = render(engine, 0.05);
    REQUIRE(rms(audio) > 1.0e-4);
}

TEST_CASE("A zero-gain overlay is exactly inaudible", "[engine][layers]") {
    const auto render_with = [](bool overlay) {
        Engine engine{EngineConfig{sample_rate, 16, 502}};
        engine.set_noise(0.0, 0.0);
        engine.set_reverb_mix(0.0);
        engine.set_chorus_mix(0.0);
        engine.set_tape_mix(0.0);
        auto stack = stack_of({
            LayerSpec{tone_of(PartId::pad, "pad_velvet"), 1.0, 0.0, 0, 0.0},
        });
        if (overlay) {
            stack.layers[1] = LayerSpec{tone_of(PartId::keys, "keys_bell"), 0.0, 0.0, 12, 0.0};
            stack.layers[1].enabled = true;
            stack.count = 2;
        }
        engine.set_part_layers(PartId::pad, stack);
        engine.note_on(60, 0.8F, PartId::pad);
        return render(engine, 0.2);
    };

    const auto single = render_with(false);
    const auto layered = render_with(true);
    REQUIRE(single == layered);
}

TEST_CASE("note_off matches the played note across octave and transpose",
          "[engine][layers][regression]") {
    Engine engine{EngineConfig{sample_rate, 16, 503}};
    engine.set_noise(0.0, 0.0);
    engine.set_reverb_mix(0.0);

    auto tone = tone_of(PartId::lead, "lead_brass");
    tone.octave = 1;
    tone.attack = 0.001;
    tone.decay = 0.01;
    tone.sustain = 1.0;
    tone.release = 0.002;

    PartLayerSet stack{};
    stack.layers[0] = LayerSpec{tone, 1.0, 0.0, 0, 0.0};
    stack.layers[0].enabled = true;
    stack.layers[1] = LayerSpec{tone, 0.5, 0.0, 12, 0.0};
    stack.layers[1].enabled = true;
    stack.count = 2;
    engine.set_part_layers(PartId::lead, stack);

    engine.note_on(60, 0.9F, PartId::lead);
    REQUIRE(engine.active_voices() == 2);
    (void)render(engine, 0.02);

    engine.note_off(60, PartId::lead);
    (void)render(engine, 0.05);
    // Both the octave-shifted primary and the transposed overlay must release.
    REQUIRE(engine.active_voices() == 0);
}

TEST_CASE("A single tone replaces a whole layer stack", "[engine][layers]") {
    Engine engine{EngineConfig{sample_rate, 16, 504}};
    engine.set_part_layers(
        PartId::strings,
        stack_of({LayerSpec{tone_of(PartId::strings, "strings_ensemble"), 1.0, 0.0, 0, 0.0},
                  LayerSpec{tone_of(PartId::strings, "strings_bowed"), 0.5, 0.0, 12, 0.0}}));
    REQUIRE(engine.part_state(PartId::strings).layer_count == 2);

    engine.set_part_sound(PartId::strings, "strings_cello");
    REQUIRE(engine.part_state(PartId::strings).layer_count == 1);
    REQUIRE(engine.part_sound_id(PartId::strings) == std::string_view{"strings_cello"});
}

TEST_CASE("Patches carry their layers into the engine", "[engine][layers][pack]") {
    Engine engine{EngineConfig{sample_rate, 16, 505}};

    Patch patch = default_patch();
    auto &pad = patch.parts[static_cast<std::size_t>(static_cast<int>(PartId::pad))];
    pad.layers[0] = patch_detail::overlay("pad_wavetable", 0.35, 0.4, 12, 3.0);
    pad.layers[1] = patch_detail::overlay("strings_bowed", 0.25, -0.4, 0, -4.0);

    engine.apply_patch(patch);

    const auto stack = engine.part_layers(PartId::pad);
    REQUIRE(stack.count == 3);
    REQUIRE(stack.layers[1].gain == Catch::Approx(0.35));
    REQUIRE(stack.layers[1].pan == Catch::Approx(0.4));
    REQUIRE(stack.layers[1].transpose == 12);
    REQUIRE(stack.layers[1].detune_cents == Catch::Approx(3.0));
    REQUIRE(stack.layers[2].transpose == 0);
    REQUIRE(engine.part_state(PartId::pad).layer_count == 3);
}

TEST_CASE("A bad overlay is skipped without dropping the good ones", "[engine][layers][pack]") {
    Engine engine{EngineConfig{sample_rate, 8, 506}};

    Patch patch = default_patch();
    auto &keys = patch.parts[static_cast<std::size_t>(static_cast<int>(PartId::keys))];
    keys.layers[0] = patch_detail::overlay("not_a_sound", 0.4);
    keys.layers[1] = patch_detail::overlay("keys_bell", 0.3, 0.2);

    engine.apply_patch(patch);

    const auto stack = engine.part_layers(PartId::keys);
    REQUIRE(stack.count == 2);
    REQUIRE(find_sound(PartId::keys, "keys_bell") != nullptr);
    REQUIRE(stack.layers[1].gain == Catch::Approx(0.3));
}

TEST_CASE("The global rack applies only when a patch engages it", "[engine][fx][pack]") {
    Engine engine{EngineConfig{sample_rate, 8, 507}};

    Patch patch = default_patch();
    patch.fx = patch_detail::rack(0.42, 0.6, 0.33, 2.2, true, 8, 3, 0.002, 0.001, 0.4, 0.7, 0.2);
    engine.apply_patch(patch);

    const auto fx = engine.fx();
    REQUIRE(fx.enabled);
    REQUIRE(fx.chorus_mix == Catch::Approx(0.42));
    REQUIRE(fx.chorus_rate == Catch::Approx(0.6));
    REQUIRE(fx.tape_mix == Catch::Approx(0.33));
    REQUIRE(fx.tape_drive == Catch::Approx(2.2));
    REQUIRE(fx.crusher);
    REQUIRE(fx.crusher_bits == 8);
    REQUIRE(fx.crusher_hold == 3);
    REQUIRE(fx.hiss == Catch::Approx(0.002));
    REQUIRE(fx.hum == Catch::Approx(0.001));
    REQUIRE(fx.reverb_mix == Catch::Approx(0.4));
    REQUIRE(fx.reverb_size == Catch::Approx(0.7));
    REQUIRE(fx.reverb_damping == Catch::Approx(0.2));

    // The factory patch is disabled, so it must not undo the rack the board
    // already carries. This is what lets the default patch stay a no-op.
    engine.apply_patch(default_patch());
    REQUIRE(engine.fx().reverb_mix == Catch::Approx(0.4));
    REQUIRE(engine.fx().crusher);
}

TEST_CASE("Layer trims are clamped to the engine's ranges", "[engine][layers]") {
    Engine engine{EngineConfig{sample_rate, 8, 508}};

    PartLayerSet stack{};
    stack.layers[0] = LayerSpec{tone_of(PartId::pad, "pad_air"), 99.0, -9.0, 999, 9999.0};
    stack.layers[0].enabled = true;
    stack.count = 99;
    engine.set_part_layers(PartId::pad, stack);

    const auto stored = engine.part_layers(PartId::pad);
    REQUIRE(stored.count == max_layers_per_part);
    REQUIRE(stored.layers[0].gain == Catch::Approx(2.0));
    REQUIRE(stored.layers[0].pan == Catch::Approx(-1.0));
    REQUIRE(stored.layers[0].transpose == 48);
    REQUIRE(stored.layers[0].detune_cents == Catch::Approx(100.0));
}
