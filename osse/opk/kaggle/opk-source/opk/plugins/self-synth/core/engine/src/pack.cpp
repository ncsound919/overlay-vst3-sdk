#include "selfsynth/engine/pack.hpp"

namespace selfsynth::engine {

namespace {

inline constexpr std::array<PackDescriptor, 16> pack_descriptors{{
    {"synth-80s", "Synth 80s", "1.0.0", "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(patch_catalog)},
    {"yacht-rock-80s", "Yacht Rock 80s", "1.0.0",
     "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(yacht_rock_80s_patch_catalog)},
    {"neo-soul", "Neo Soul", "1.0.0", "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(neo_soul_patch_catalog)},
    {"synth-70s", "Synth 70s", "1.0.0", "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(synth_70s_patch_catalog)},
    {"cinematic", "Cinematic", "1.0.0", "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(cinematic_patch_catalog)},
    {"vibes", "Vibes", "1.0.0", "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(vibes_patch_catalog)},
    {"house", "House", "1.0.0", "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(house_patch_catalog)},
    {"synth-90s", "Synth 90s", "1.0.0", "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(synth_90s_patch_catalog)},
    {"digi", "Digi", "1.0.0", "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(digi_patch_catalog)},
    {"edm", "EDM", "1.0.0", "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(edm_patch_catalog)},
    {"gospel", "Gospel", "1.0.0", "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(gospel_patch_catalog)},
    {"latin", "Latin", "1.0.0", "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(latin_patch_catalog)},
    {"mystery", "Mystery", "1.0.0", "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(mystery_patch_catalog)},
    {"rnb", "R&B", "1.0.0", "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(rnb_patch_catalog)},
    {"trap", "Trap", "1.0.0", "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(trap_patch_catalog)},
    {"tv-themes", "TV Themes", "1.0.0", "AGPL-3.0-or-later; emulations only, no sampled audio",
     std::span<const Patch>(tv_themes_patch_catalog)},
}};

} // namespace

auto synth_80s_pack() noexcept -> PackDescriptor {
    return pack_descriptors[0];
}

auto yacht_rock_80s_pack() noexcept -> PackDescriptor {
    return pack_descriptors[1];
}

auto neo_soul_pack() noexcept -> PackDescriptor {
    return pack_descriptors[2];
}

auto synth_70s_pack() noexcept -> PackDescriptor {
    return pack_descriptors[3];
}

auto cinematic_pack() noexcept -> PackDescriptor {
    return pack_descriptors[4];
}

auto vibes_pack() noexcept -> PackDescriptor {
    return pack_descriptors[5];
}

auto house_pack() noexcept -> PackDescriptor {
    return pack_descriptors[6];
}

auto synth_90s_pack() noexcept -> PackDescriptor {
    return pack_descriptors[7];
}

auto digi_pack() noexcept -> PackDescriptor {
    return pack_descriptors[8];
}

auto edm_pack() noexcept -> PackDescriptor {
    return pack_descriptors[9];
}

auto gospel_pack() noexcept -> PackDescriptor {
    return pack_descriptors[10];
}

auto latin_pack() noexcept -> PackDescriptor {
    return pack_descriptors[11];
}

auto mystery_pack() noexcept -> PackDescriptor {
    return pack_descriptors[12];
}

auto rnb_pack() noexcept -> PackDescriptor {
    return pack_descriptors[13];
}

auto trap_pack() noexcept -> PackDescriptor {
    return pack_descriptors[14];
}

auto tv_themes_pack() noexcept -> PackDescriptor {
    return pack_descriptors[15];
}

auto all_packs() noexcept -> std::span<const PackDescriptor> {
    return std::span<const PackDescriptor>(pack_descriptors);
}

auto find_pack(std::string_view id) noexcept -> const PackDescriptor * {
    for (const auto &pack : pack_descriptors) {
        if (pack.id == id) {
            return &pack;
        }
    }
    return nullptr;
}

auto all_patches() noexcept -> std::span<const Patch> {
    return std::span<const Patch>(all_patch_catalog);
}

auto find_patch(std::string_view id) noexcept -> const Patch * {
    for (const auto &patch : all_patch_catalog) {
        if (patch.id == id) {
            return &patch;
        }
    }
    return nullptr;
}

auto patch_index(std::string_view id) noexcept -> int {
    for (std::size_t index = 0; index < all_patch_catalog.size(); ++index) {
        if (all_patch_catalog[index].id == id) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

auto default_patch() noexcept -> const Patch & {
    return all_patch_catalog.front();
}

} // namespace selfsynth::engine
