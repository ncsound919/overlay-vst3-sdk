#include "selfsynth/engine/drumkit.hpp"

#include <algorithm>

namespace selfsynth::engine {
namespace {

/// Three kits, described by how they behave rather than what they were sampled
/// from. Studio is a tight acoustic set, Machine is an 80s drum machine (long
/// clap, short hat, deep kick), Tape is the same set through a worn machine.
inline constexpr std::array<DrumKitSpec, 3> catalog{{
    {"drums_studio",
     "Studio Kit",
     {{{.pitch_hz = 122.0, .decay_s = 0.34, .noise_mix = 0.06, .cutoff_hz = 5200.0},
       {.pitch_hz = 186.0, .decay_s = 0.19, .noise_mix = 0.62, .cutoff_hz = 6800.0, .pan = 0.06},
       {.pitch_hz = 8000.0, .decay_s = 0.048, .noise_mix = 1.0, .cutoff_hz = 9000.0, .pan = 0.28},
       {.pitch_hz = 1200.0,
        .decay_s = 0.13,
        .noise_mix = 0.9,
        .cutoff_hz = 7600.0,
        .pan = -0.26}}}},
    {"drums_machine",
     "Machine Kit",
     {{{.pitch_hz = 58.0, .decay_s = 0.62, .noise_mix = 0.03, .cutoff_hz = 2600.0, .drive = 1.15},
       {.pitch_hz = 210.0, .decay_s = 0.14, .noise_mix = 0.72, .cutoff_hz = 8200.0, .pan = 0.06},
       {.pitch_hz = 9000.0, .decay_s = 0.032, .noise_mix = 1.0, .cutoff_hz = 11000.0, .pan = 0.34},
       {.pitch_hz = 1500.0,
        .decay_s = 0.22,
        .noise_mix = 0.96,
        .cutoff_hz = 9000.0,
        .pan = -0.3}}}},
    {"drums_tape",
     "Tape Kit",
     {{{.pitch_hz = 118.0, .decay_s = 0.30, .noise_mix = 0.12, .cutoff_hz = 3800.0, .drive = 1.35},
       {.pitch_hz = 178.0, .decay_s = 0.22, .noise_mix = 0.58, .cutoff_hz = 5200.0, .pan = 0.05},
       {.pitch_hz = 7600.0, .decay_s = 0.055, .noise_mix = 1.0, .cutoff_hz = 7200.0, .pan = 0.24},
       {.pitch_hz = 1100.0,
        .decay_s = 0.16,
        .noise_mix = 0.86,
        .cutoff_hz = 5800.0,
        .pan = -0.22}}}},
}};

} // namespace

auto drum_kit_catalog() noexcept -> std::span<const DrumKitSpec> {
    return catalog;
}

auto find_drum_kit(std::string_view id) noexcept -> const DrumKitSpec * {
    for (const auto &kit : catalog) {
        if (kit.id == id) {
            return &kit;
        }
    }
    return nullptr;
}

auto drum_kit_index(std::string_view id) noexcept -> int {
    for (std::size_t index = 0; index < catalog.size(); ++index) {
        if (catalog[index].id == id) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

auto default_drum_kit() noexcept -> const DrumKitSpec & {
    return catalog.front();
}

} // namespace selfsynth::engine
