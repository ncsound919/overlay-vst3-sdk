#include "selfsynth/engine/engine.hpp"
#include "selfsynth/engine/pack.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <string_view>

using namespace selfsynth;
using namespace selfsynth::engine;

namespace {

constexpr int sample_rate = static_cast<int>(selfsynth::engine::default_sample_rate);

auto part_slot(PartId part) -> std::size_t {
    return static_cast<std::size_t>(static_cast<int>(part));
}

} // namespace

TEST_CASE("Patch catalogue is complete and internally consistent", "[engine][pack]") {
    const auto patches = all_patches();
    REQUIRE(patches.size() == all_patch_catalog.size());
    REQUIRE(patches.size() == 96);

    for (std::size_t index = 0; index < patches.size(); ++index) {
        const auto &patch = patches[index];

        REQUIRE_FALSE(patch.id.empty());
        REQUIRE_FALSE(patch.name.empty());
        REQUIRE_FALSE(patch.bank.empty());
        REQUIRE_FALSE(patch.key.empty());
        REQUIRE(patch.bpm >= 60);
        REQUIRE(patch.bpm <= 180);
        REQUIRE(patch.master_gain > 0.0);
        REQUIRE(patch.master_gain <= 2.0);
        REQUIRE(patch_index(patch.id) == static_cast<int>(index));

        // Ids are how the bridge addresses a patch: they must be unique.
        for (std::size_t other = 0; other < patches.size(); ++other) {
            if (other != index) {
                REQUIRE(patches[other].id != patch.id);
            }
        }

        for (const auto part : all_parts) {
            const auto &setup = patch.parts[part_slot(part)];
            REQUIRE(find_sound(part, setup.sound_id) != nullptr);
            REQUIRE(setup.gain >= 0.0);
            REQUIRE(setup.gain <= 1.5);
            REQUIRE(setup.pan >= -1.0);
            REQUIRE(setup.pan <= 1.0);
            REQUIRE(setup.delay_send >= 0.0);
            REQUIRE(setup.delay_send <= 1.0);
        }

        // The strip travels with the patch, so its values must all be reachable
        // through the engine's own ranges.
        REQUIRE(std::abs(patch.strip.low_db) <= 12.0);
        REQUIRE(std::abs(patch.strip.mid_db) <= 12.0);
        REQUIRE(std::abs(patch.strip.high_db) <= 12.0);
        REQUIRE(patch.strip.comp.ratio >= 1.0);
        REQUIRE(patch.strip.comp.ratio <= 20.0);
        REQUIRE(patch.strip.comp.threshold_db <= 0.0);
        REQUIRE(patch.strip.comp.threshold_db >= -40.0);
        REQUIRE(patch.strip.limiter.ceiling_db <= 0.0);
        REQUIRE(patch.strip.limiter.ceiling_db >= -12.0);
        REQUIRE(patch.delay.time_ms >= 20.0);
        REQUIRE(patch.delay.time_ms <= fx::Delay::max_time_ms);
        REQUIRE(patch.delay.feedback >= 0.0);
        REQUIRE(patch.delay.feedback <= 0.9);

        // Overlays travel with the patch and must obey the engine's trims.
        for (const auto part : all_parts) {
            for (const auto &layer : patch.parts[part_slot(part)].layers) {
                if (layer.sound_id.empty()) {
                    continue;
                }
                REQUIRE(find_sound(part, layer.sound_id) != nullptr);
                REQUIRE(layer.gain >= 0.0);
                REQUIRE(layer.gain <= 2.0);
                REQUIRE(layer.pan >= -1.0);
                REQUIRE(layer.pan <= 1.0);
                REQUIRE(layer.transpose >= -48);
                REQUIRE(layer.transpose <= 48);
                REQUIRE(std::abs(layer.detune_cents) <= 100.0);
            }
        }

        if (patch.fx.enabled) {
            REQUIRE(patch.fx.chorus_mix >= 0.0);
            REQUIRE(patch.fx.chorus_mix <= 1.0);
            REQUIRE(patch.fx.chorus_rate >= 0.01);
            REQUIRE(patch.fx.chorus_rate <= 8.0);
            REQUIRE(patch.fx.tape_mix >= 0.0);
            REQUIRE(patch.fx.tape_mix <= 1.0);
            REQUIRE(patch.fx.tape_drive >= 0.1);
            REQUIRE(patch.fx.tape_drive <= 20.0);
            REQUIRE(patch.fx.crusher_bits >= 2);
            REQUIRE(patch.fx.crusher_bits <= 16);
            REQUIRE(patch.fx.crusher_hold >= 1);
            REQUIRE(patch.fx.crusher_hold <= 512);
            REQUIRE(patch.fx.hiss >= 0.0);
            REQUIRE(patch.fx.hiss <= 0.1);
            REQUIRE(patch.fx.hum >= 0.0);
            REQUIRE(patch.fx.hum <= 0.1);
            REQUIRE(patch.fx.reverb_mix >= 0.0);
            REQUIRE(patch.fx.reverb_mix <= 1.0);
            REQUIRE(patch.fx.reverb_size >= 0.0);
            REQUIRE(patch.fx.reverb_size <= 1.0);
            REQUIRE(patch.fx.reverb_damping >= 0.0);
            REQUIRE(patch.fx.reverb_damping <= 1.0);
        }

        // Every part slot must name a sound that belongs to that part, not just
        // any sound in the catalogue.
        for (const auto part : all_parts) {
            const auto *sound = find_sound(part, patch.parts[part_slot(part)].sound_id);
            REQUIRE(sound != nullptr);
            REQUIRE(sound_index(part, sound->id) >= 0);
        }
    }

    REQUIRE(find_patch("chrome_sunset") != nullptr);
    REQUIRE(find_patch("not_a_patch") == nullptr);
    REQUIRE(patch_index("not_a_patch") == -1);
    REQUIRE(default_patch().id == std::string_view{"velvet_skyline"});
}

TEST_CASE("Pack descriptor reports the shipped pack", "[engine][pack]") {
    const auto packs = all_packs();
    REQUIRE(packs.size() == 16);

    const auto pack = synth_80s_pack();
    REQUIRE(pack.id == std::string_view{"synth-80s"});
    REQUIRE(pack.name == std::string_view{"Synth 80s"});
    REQUIRE_FALSE(pack.version.empty());
    REQUIRE_FALSE(pack.license.empty());
    REQUIRE(pack.patches.size() == 6);

    const auto yacht = yacht_rock_80s_pack();
    REQUIRE(yacht.id == std::string_view{"yacht-rock-80s"});
    REQUIRE(yacht.name == std::string_view{"Yacht Rock 80s"});
    REQUIRE(yacht.patches.size() == 6);

    const auto neo = neo_soul_pack();
    REQUIRE(neo.id == std::string_view{"neo-soul"});
    REQUIRE(neo.name == std::string_view{"Neo Soul"});
    REQUIRE(neo.patches.size() == 6);

    const auto s70s = synth_70s_pack();
    REQUIRE(s70s.id == std::string_view{"synth-70s"});
    REQUIRE(s70s.name == std::string_view{"Synth 70s"});
    REQUIRE(s70s.patches.size() == 6);

    const auto cine = cinematic_pack();
    REQUIRE(cine.id == std::string_view{"cinematic"});
    REQUIRE(cine.name == std::string_view{"Cinematic"});
    REQUIRE(cine.patches.size() == 6);

    const auto vib = vibes_pack();
    REQUIRE(vib.id == std::string_view{"vibes"});
    REQUIRE(vib.name == std::string_view{"Vibes"});
    REQUIRE(vib.patches.size() == 6);

    const auto hse = house_pack();
    REQUIRE(hse.id == std::string_view{"house"});
    REQUIRE(hse.name == std::string_view{"House"});
    REQUIRE(hse.patches.size() == 6);

    const auto s90s = synth_90s_pack();
    REQUIRE(s90s.id == std::string_view{"synth-90s"});
    REQUIRE(s90s.name == std::string_view{"Synth 90s"});
    REQUIRE(s90s.patches.size() == 6);

    REQUIRE(find_pack("synth-80s") != nullptr);
    REQUIRE(find_pack("yacht-rock-80s") != nullptr);
    REQUIRE(find_pack("neo-soul") != nullptr);
    REQUIRE(find_pack("synth-70s") != nullptr);
    REQUIRE(find_pack("cinematic") != nullptr);
    REQUIRE(find_pack("vibes") != nullptr);
    REQUIRE(find_pack("house") != nullptr);
    REQUIRE(find_pack("synth-90s") != nullptr);

    const auto digi = digi_pack();
    REQUIRE(digi.id == std::string_view{"digi"});
    REQUIRE(digi.name == std::string_view{"Digi"});
    REQUIRE(digi.patches.size() == 6);

    const auto edm = edm_pack();
    REQUIRE(edm.id == std::string_view{"edm"});
    REQUIRE(edm.patches.size() == 6);

    const auto gospel = gospel_pack();
    REQUIRE(gospel.id == std::string_view{"gospel"});
    REQUIRE(gospel.patches.size() == 6);

    const auto latin = latin_pack();
    REQUIRE(latin.id == std::string_view{"latin"});
    REQUIRE(latin.patches.size() == 6);

    const auto mystery = mystery_pack();
    REQUIRE(mystery.id == std::string_view{"mystery"});
    REQUIRE(mystery.patches.size() == 6);

    const auto rnb = rnb_pack();
    REQUIRE(rnb.id == std::string_view{"rnb"});
    REQUIRE(rnb.patches.size() == 6);

    const auto trap = trap_pack();
    REQUIRE(trap.id == std::string_view{"trap"});
    REQUIRE(trap.patches.size() == 6);

    const auto tv = tv_themes_pack();
    REQUIRE(tv.id == std::string_view{"tv-themes"});
    REQUIRE(tv.patches.size() == 6);

    REQUIRE(find_pack("digi") != nullptr);
    REQUIRE(find_pack("edm") != nullptr);
    REQUIRE(find_pack("gospel") != nullptr);
    REQUIRE(find_pack("latin") != nullptr);
    REQUIRE(find_pack("mystery") != nullptr);
    REQUIRE(find_pack("rnb") != nullptr);
    REQUIRE(find_pack("trap") != nullptr);
    REQUIRE(find_pack("tv-themes") != nullptr);
    REQUIRE(find_pack("unknown-pack") == nullptr);
}

TEST_CASE("Applying a patch installs its sounds, levels and tilt", "[engine][pack]") {
    Engine engine{EngineConfig{sample_rate, 12, 101}};

    const auto *patch = find_patch("late_checkout");
    REQUIRE(patch != nullptr);
    engine.apply_patch(*patch);

    REQUIRE(engine.active_patch_id() == std::string_view{"late_checkout"});
    REQUIRE(engine.style_tilt().brightness == Catch::Approx(patch->tilt.brightness));
    REQUIRE(engine.style_tilt().width == Catch::Approx(patch->tilt.width));
    REQUIRE(engine.style_tilt().character == Catch::Approx(patch->tilt.character));

    for (const auto part : all_parts) {
        const auto &setup = patch->parts[part_slot(part)];
        const auto state = engine.part_state(part);
        REQUIRE(state.sound_id == setup.sound_id);
        REQUIRE(state.sound_label == find_sound(part, setup.sound_id)->label);
        REQUIRE(state.gain == Catch::Approx(setup.gain));
        REQUIRE(state.pan == Catch::Approx(setup.pan));
        REQUIRE(state.delay_send == Catch::Approx(setup.delay_send));
        REQUIRE_FALSE(state.muted);
        REQUIRE_FALSE(state.solo);
    }

    // The strip and the delay return travel with the patch too.
    REQUIRE(engine.master_strip() == patch->strip);
    REQUIRE(engine.delay_strip() == patch->delay);
}

TEST_CASE("Applying a patch clears mute and solo", "[engine][pack]") {
    Engine engine{EngineConfig{sample_rate, 8, 102}};
    engine.set_part_muted(PartId::pad, true);
    engine.set_part_solo(PartId::bass, true);
    REQUIRE(engine.any_solo());

    engine.apply_patch(default_patch());

    for (const auto part : all_parts) {
        const auto state = engine.part_state(part);
        REQUIRE_FALSE(state.muted);
        REQUIRE_FALSE(state.solo);
    }
    REQUIRE_FALSE(engine.any_solo());
}

TEST_CASE("The default patch is the factory state", "[engine][pack]") {
    Engine engine{EngineConfig{sample_rate, 8, 103}};

    for (const auto part : all_parts) {
        const auto before = engine.part_state(part);
        engine.apply_patch(default_patch());
        const auto after = engine.part_state(part);

        REQUIRE(before.sound_id == after.sound_id);
        REQUIRE(before.gain == Catch::Approx(after.gain));
        REQUIRE(before.pan == Catch::Approx(after.pan));
        REQUIRE(before.delay_send == Catch::Approx(after.delay_send));
    }

    // The factory patch must leave the strip transparent and the delay bypassed,
    // or "apply the default patch" would silently change the sound.
    REQUIRE(engine.master_strip() == fx::MasterStripParams{});
    REQUIRE(engine.delay_strip() == fx::DelayParams{});
    REQUIRE_FALSE(engine.master_strip().comp_enabled);
    REQUIRE_FALSE(engine.master_strip().limiter_enabled);
    REQUIRE_FALSE(engine.delay_strip().enabled);
}

TEST_CASE("Loading a patch replaces the previous strip and delay", "[engine][pack]") {
    Engine engine{EngineConfig{sample_rate, 8, 105}};

    const auto *first = find_patch("chrome_sunset");
    const auto *second = find_patch("late_checkout");
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);

    engine.apply_patch(*first);
    REQUIRE(engine.delay_strip().enabled);
    REQUIRE(engine.master_strip().high_db == Catch::Approx(first->strip.high_db));

    engine.apply_patch(*second);
    REQUIRE(engine.master_strip() == second->strip);
    REQUIRE(engine.delay_strip() == second->delay);
    REQUIRE_FALSE(engine.delay_strip().enabled);
    REQUIRE(engine.delay_strip().time_ms == Catch::Approx(fx::DelayParams{}.time_ms));
}

TEST_CASE("Patches are audibly distinct in at least their sound choices", "[engine][pack]") {
    const auto patches = all_patches();

    for (std::size_t left = 0; left < patches.size(); ++left) {
        for (std::size_t right = left + 1; right < patches.size(); ++right) {
            bool differs = false;
            for (const auto part : all_parts) {
                if (patches[left].parts[part_slot(part)].sound_id !=
                    patches[right].parts[part_slot(part)].sound_id) {
                    differs = true;
                    break;
                }
            }
            REQUIRE(differs);
        }
    }
}

void verify_pack_toolbox(std::span<const Patch> patches, std::string_view pack_name) {
    std::array<bool, 8> kinds{};
    int layering_patches = 0;
    int overlay_count = 0;
    int engaged_racks = 0;
    bool chorus_used = false;
    bool tape_used = false;
    bool crusher_used = false;
    bool noise_used = false;
    bool reverb_used = false;
    bool delay_used = false;
    bool strip_used = false;
    bool overlay_gain_trim = false;
    bool overlay_pan = false;
    bool overlay_transpose = false;
    bool overlay_detune = false;

    for (const auto &patch : patches) {
        bool layered = false;
        for (const auto part : all_parts) {
            const auto &setup = patch.parts[part_slot(part)];
            if (const auto *sound = find_sound(part, setup.sound_id); sound != nullptr) {
                kinds[static_cast<std::size_t>(sound->tone.kind)] = true;
            }
            for (const auto &layer : setup.layers) {
                if (layer.sound_id.empty()) {
                    continue;
                }
                layered = true;
                ++overlay_count;
                overlay_gain_trim = overlay_gain_trim || layer.gain != 1.0;
                overlay_pan = overlay_pan || layer.pan != 0.0;
                overlay_transpose = overlay_transpose || layer.transpose != 0;
                overlay_detune = overlay_detune || layer.detune_cents != 0.0;
                if (const auto *sound = find_sound(part, layer.sound_id); sound != nullptr) {
                    kinds[static_cast<std::size_t>(sound->tone.kind)] = true;
                }
            }
        }
        if (layered) {
            ++layering_patches;
        }
        if (patch.fx.enabled) {
            ++engaged_racks;
            chorus_used = chorus_used || patch.fx.chorus_mix > 0.0;
            tape_used = tape_used || patch.fx.tape_mix > 0.0;
            crusher_used = crusher_used || patch.fx.crusher;
            noise_used = noise_used || patch.fx.hiss > 0.0 || patch.fx.hum > 0.0;
            reverb_used = reverb_used || patch.fx.reverb_mix > 0.0;
        }
        delay_used = delay_used || patch.delay.enabled;
        strip_used = strip_used || patch.strip.comp_enabled || patch.strip.limiter_enabled ||
                     patch.strip.low_db != 0.0 || patch.strip.mid_db != 0.0 ||
                     patch.strip.high_db != 0.0;
    }

    INFO("Testing pack: " << pack_name);
    REQUIRE(layering_patches >= 5);
    REQUIRE(overlay_count >= 18);
    REQUIRE(engaged_racks >= 5);
    REQUIRE(chorus_used);
    REQUIRE(tape_used);
    REQUIRE(crusher_used);
    REQUIRE(noise_used);
    REQUIRE(reverb_used);
    REQUIRE(delay_used);
    REQUIRE(strip_used);
    REQUIRE(overlay_gain_trim);
    REQUIRE(overlay_pan);
    REQUIRE(overlay_transpose);
    REQUIRE(overlay_detune);

    for (const auto kind : {VoiceKind::analog, VoiceKind::fm, VoiceKind::chip, VoiceKind::pluck,
                            VoiceKind::dx6, VoiceKind::wavetable, VoiceKind::bowed}) {
        INFO("voice kind " << static_cast<int>(kind) << " missing from pack " << pack_name);
        REQUIRE(kinds[static_cast<std::size_t>(kind)]);
    }
}

TEST_CASE("The shipped packs exercise the whole synth toolbox", "[engine][pack][layers]") {
    verify_pack_toolbox(synth_80s_pack().patches, "Synth 80s");
    verify_pack_toolbox(yacht_rock_80s_pack().patches, "Yacht Rock 80s");
    verify_pack_toolbox(neo_soul_pack().patches, "Neo Soul");
    verify_pack_toolbox(synth_70s_pack().patches, "Synth 70s");
    verify_pack_toolbox(cinematic_pack().patches, "Cinematic");
    verify_pack_toolbox(vibes_pack().patches, "Vibes");
    verify_pack_toolbox(house_pack().patches, "House");
    verify_pack_toolbox(synth_90s_pack().patches, "Synth 90s");
    verify_pack_toolbox(digi_pack().patches, "Digi");
    verify_pack_toolbox(edm_pack().patches, "EDM");
    verify_pack_toolbox(gospel_pack().patches, "Gospel");
    verify_pack_toolbox(latin_pack().patches, "Latin");
    verify_pack_toolbox(mystery_pack().patches, "Mystery");
    verify_pack_toolbox(rnb_pack().patches, "R&B");
    verify_pack_toolbox(trap_pack().patches, "Trap");
    verify_pack_toolbox(tv_themes_pack().patches, "TV Themes");
}

TEST_CASE("Loading a layered patch installs its stack", "[engine][pack][layers]") {
    Engine engine{EngineConfig{sample_rate, 24, 106}};

    const auto *patch = find_patch("chrome_sunset");
    REQUIRE(patch != nullptr);
    engine.apply_patch(*patch);

    const auto pad = engine.part_layers(PartId::pad);
    REQUIRE(pad.count == 3);
    REQUIRE(pad.layers[0].enabled);
    REQUIRE(pad.layers[0].sound_id == std::string_view{"pad_glass"});
    REQUIRE(pad.layers[1].sound_id == std::string_view{"pad_wavetable"});
    REQUIRE(pad.layers[2].sound_id == std::string_view{"strings_bowed"});
    REQUIRE(pad.layers[1].transpose == 0);
    REQUIRE(pad.layers[2].transpose == 12);
    REQUIRE(engine.part_state(PartId::pad).layer_count == 3);

    // The rack comes with it.
    const auto fx = engine.fx();
    REQUIRE(fx.enabled);
    REQUIRE(fx.reverb_mix == Catch::Approx(patch->fx.reverb_mix));
    REQUIRE(fx.chorus_mix == Catch::Approx(patch->fx.chorus_mix));
}
TEST_CASE("An unknown patch id leaves engine state untouched", "[engine][pack]") {
    Engine engine{EngineConfig{sample_rate, 8, 104}};
    const auto before = engine.part_state(PartId::keys);

    const auto *patch = find_patch("unknown_patch");
    REQUIRE(patch == nullptr);

    const auto after = engine.part_state(PartId::keys);
    REQUIRE(before.sound_id == after.sound_id);
    REQUIRE(before.gain == Catch::Approx(after.gain));
    REQUIRE(engine.active_patch_id() == std::string_view{"velvet_skyline"});
}
