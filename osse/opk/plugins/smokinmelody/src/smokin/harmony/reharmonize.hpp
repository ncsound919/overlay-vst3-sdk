#pragma once

#include "smokin/music/progression.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace smokin::harmony {

/// Reharmonization flavours. The flavour picks how the same controls are
/// spent: functional stays close to the original, jazz favours dominant
/// motion, gospel passing chords, neo-soul colour and interchange, cinematic
/// chromatic mediants and pedal points.
enum class ReharmFlavor : std::uint8_t {
    functional = 0,
    jazz,
    gospel,
    neoSoul,
    cinematic,
    pop,
};

inline constexpr int reharmFlavorCount = 6;

[[nodiscard]] auto reharmFlavorName(ReharmFlavor flavor) noexcept -> std::string_view;
[[nodiscard]] auto parseReharmFlavor(std::string_view name) noexcept -> std::optional<ReharmFlavor>;

/// Controls of the reharmonization pass. Every move is a seeded coin flip, so
/// the same progression + options always produce the same result.
struct ReharmOptions {
    bool enabled = true;
    ReharmFlavor flavor = ReharmFlavor::jazz;
    /// 0..100: scales every move's probability. 0 is an exact identity.
    int intensity = 60;
    std::uint64_t seed = 1;

    bool substitutions = true;     ///< tritone substitutions and secondary dominants
    bool modalInterchange = true;  ///< borrowed iv, iiø, III7 ...
    bool extensions = true;        ///< 7ths, 9ths, 11ths, 13ths, sus
    bool passingChords = true;     ///< diminished passing chords
    bool inversions = true;        ///< slash-bass line cliche on repeated roots
    /// Hard cap on the resulting chord count; inserts stop when it is reached.
    int maxChords = 32;
};

/// Outcome of a pass: the progression plus what was actually changed.
struct ReharmResult {
    music::Progression progression;
    int substitutions{0};
    int inserts{0};
    int colourings{0};
};

/// Reharmonizes every chord of the progression while preserving its key, its
/// total length in bars and the final chord's root.
[[nodiscard]] auto reharmonize(const music::Progression &progression,
                               const ReharmOptions &options) -> ReharmResult;

} // namespace smokin::harmony
