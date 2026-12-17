#pragma once

#include "selfsynth/generator/generator.hpp"
#include "selfsynth/harness/harness.hpp"
#include "selfsynth/music/progression.hpp"
#include "selfsynth/taste/taste.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace selfsynth::session {

/// Replaces one chord and repairs the whole progression through the harness.
/// `nullopt` when the index is out of range or the result cannot be repaired.
[[nodiscard]] auto set_chord(const music::Progression &progression, std::size_t event_index,
                             const music::Chord &chord,
                             const harness::Harness &harness) -> std::optional<music::Progression>;

struct RegenerateOptions {
    /// Every choice for the regenerated bar derives from this seed.
    std::uint64_t seed{0};
    taste::TasteBias taste{};
};

/// Regenerates a single chord, conditioned on the chords before it, and repairs
/// the whole progression. Pinned event indices are never touched.
[[nodiscard]] auto
regenerate_bar(const music::Progression &progression, std::size_t event_index,
               const generator::Generator &generator, const harness::Harness &harness,
               const RegenerateOptions &options,
               std::span<const std::size_t> pinned) -> std::optional<music::Progression>;

/// "More like this": regenerates a full progression conditioned on the current
/// one's token history, so the result leans toward its harmonic vocabulary.
[[nodiscard]] auto more_like_this(const music::Progression &progression,
                                  const generator::Generator &generator, std::uint64_t seed,
                                  const taste::TasteBias &taste) -> generator::GenerationResult;

} // namespace selfsynth::session
