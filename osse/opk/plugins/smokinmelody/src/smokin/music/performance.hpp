#pragma once

#include "smokin/common/rng.hpp"
#include "smokin/midi/midi.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace smokin::music {

/// The performed parts. Each one owns a block of player styles.
enum class InstrumentPart : std::uint8_t {
    keys = 0,
    bass,
    guitar,
    strings,
    lead,
    pad,
    drums,
    vocals,
};

inline constexpr int instrumentPartCount = 8;

[[nodiscard]] auto instrumentPartName(InstrumentPart part) noexcept -> std::string_view;

/// How a part is played. These shape the rendered notes, they are not DSP:
/// timing against the grid, swing of off-beat 16ths, velocity contour,
/// articulation, ghost notes, grace ornaments, guitar strum spread and bass
/// octave answers.
struct PerformanceTraits {
    /// + sits behind the beat, - pushes ahead (beats).
    double timingOffsetBeats{0.0};
    /// 0..1: how far off-beat 16ths slide toward the triplet.
    double swingAmount{0.0};
    /// Softest velocity the player uses, as a share of the full range.
    double velocityFloor{0.55};
    /// >1 accents downbeats harder, <1 evens the dynamics out.
    double velocityCurve{1.0};
    /// Note length multiplier (staccato < 1 < legato).
    double legato{0.95};
    /// Chance of a quiet 16th echo after a hit.
    double ghostChance{0.0};
    /// Chance of a grace note a semitone below a hit.
    double ornamentChance{0.0};
    /// Roll a chord: each simultaneous note starts this many beats later.
    double strumSpreadBeats{0.0};
    /// Chance a bass note answers an octave below.
    double octaveDropChance{0.0};
};

/// One named way of playing one instrument, modelled on a real player's touch.
/// The id and name are generic (the project keeps musician personas unnamed);
/// `influence` records the tradition the traits come from.
struct PlayerStyle {
    std::string_view id;
    std::string_view name;
    std::string_view influence;
    InstrumentPart part;
    PerformanceTraits traits;
};

/// Styles are grouped by part in `InstrumentPart` order; parts own different
/// numbers of them (the catalogue is curated, not uniform).
inline constexpr int playerStyleCount = 51;

[[nodiscard]] auto playerStyle(int index) noexcept -> const PlayerStyle &;
[[nodiscard]] auto findPlayerStyle(std::string_view id) noexcept -> std::optional<int>;

/// First style index owned by a part (its block is `styleCountForPart` long).
[[nodiscard]] auto firstStyleForPart(InstrumentPart part) noexcept -> int;
[[nodiscard]] auto styleCountForPart(InstrumentPart part) noexcept -> int;

/// Rewrites one part's notes in place with the traits: legal velocities,
/// starts never before `sectionStart`, positive lengths, plus the style's
/// ghosts, ornaments, strum and octave answers. Deterministic for a given rng.
/// The result may contain overlaps; the arranger's hygiene pass trims them.
void applyPerformance(std::vector<midi::Note> &notes, InstrumentPart part,
                      const PerformanceTraits &traits, double sectionStart,
                      common::Rng &rng);

} // namespace smokin::music
