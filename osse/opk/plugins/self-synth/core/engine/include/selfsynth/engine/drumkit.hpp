#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <string_view>

namespace selfsynth::engine {

/// One drum voice as a one-shot: a pitched body, a noise component, a decay and
/// a place in the stereo field. Kits are tables of these, never samples.
struct DrumOneShot {
    double pitch_hz{120.0};
    /// Ring time in seconds, measured to -60 dB.
    double decay_s{0.30};
    /// 0 body only, 1 noise only.
    double noise_mix{0.0};
    double cutoff_hz{6000.0};
    double pan{0.0};
    double drive{1.0};
};

/// A complete kit: four one-shots plus the id the mixer and packs address it by.
struct DrumKitSpec {
    std::string_view id;
    std::string_view label;
    std::array<DrumOneShot, 4> shots; ///< kick, snare, hat, clap
};

/// The shipped kits, addressed by the same ids as the drum part's sounds.
[[nodiscard]] auto drum_kit_catalog() noexcept -> std::span<const DrumKitSpec>;

/// Lookup by sound id (`drums_studio`, `drums_machine`, `drums_tape`).
[[nodiscard]] auto find_drum_kit(std::string_view id) noexcept -> const DrumKitSpec *;

/// Index of `id` within `drum_kit_catalog()`, or -1. Used to hand a kit across
/// the thread boundary as a plain integer instead of a pointer to a table entry.
[[nodiscard]] auto drum_kit_index(std::string_view id) noexcept -> int;

/// The kit a fresh engine starts on.
[[nodiscard]] auto default_drum_kit() noexcept -> const DrumKitSpec &;

} // namespace selfsynth::engine
