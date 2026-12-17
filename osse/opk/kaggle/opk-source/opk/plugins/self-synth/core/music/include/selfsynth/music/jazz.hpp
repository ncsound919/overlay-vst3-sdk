#pragma once

#include "selfsynth/music/chord.hpp"
#include "selfsynth/music/key.hpp"
#include "selfsynth/music/progression.hpp"
#include "selfsynth/music/voicing.hpp"

#include <optional>

namespace selfsynth::music::jazz {

/// True for the dominant-family qualities a tritone substitution applies to.
[[nodiscard]] auto is_dominant_family(ChordQuality quality) noexcept -> bool;

/// Replaces a dominant chord with the dominant a tritone away. The two chords
/// share the same guide tones (third and seventh), so the substitution keeps the
/// resolution while changing the bass motion. Slash basses are dropped.
[[nodiscard]] auto tritone_substitute(const Chord &chord) -> std::optional<Chord>;

/// Applies `tritone_substitute` to every dominant chord in the progression and
/// leaves the remaining chords untouched.
[[nodiscard]] auto tritone_substitute(const Progression &progression) -> Progression;

/// The dominant seventh a perfect fifth above a diatonic scale degree, e.g. the
/// V7/ii of C major is A7. `degree` is 1-7; out-of-range returns `nullopt`.
[[nodiscard]] auto secondary_dominant(const Key &key, int degree) -> std::optional<Chord>;

/// Third and seventh of a chord, stacked above `lowest_midi`. These are the two
/// voices that define the harmony; returns `nullopt` when the quality has no
/// seventh (triads, sus chords, sixths).
[[nodiscard]] auto guide_tones(const Chord &chord, int lowest_midi = 60) -> std::optional<Voicing>;

/// Shape of a ii-V-I cadence. `minor` selects the minor-key qualities
/// (iiø7 - V7 - i(maj7)); the bar counts let callers stretch the tonic.
struct TwoFiveOneOptions {
    bool minor{false};
    int ii_bars{1};
    int v_bars{1};
    int i_bars{2};
};

/// ii-V-I in the key. Defaults to four bars: ii (1), V (1), I (2).
[[nodiscard]] auto two_five_one(const Key &key, TwoFiveOneOptions options = {}) -> Progression;

/// Backdoor cadence: ivm7 - bVII7 - Imaj7. The bVII7 is a tritone away from the
/// regular V7 and resolves down a whole step into the tonic.
[[nodiscard]] auto backdoor_two_five(const Key &key) -> Progression;

/// Twelve-bar jazz blues with a quick change and a ii-V-I turnaround:
/// I7 IV7 I7 I7 | IV7 IV7 I7 VI7 | ii7 V7 I7 VI7.
[[nodiscard]] auto twelve_bar_blues(const Key &key) -> Progression;

/// First eight bars of rhythm changes: I vi ii V repeated.
[[nodiscard]] auto rhythm_changes_a(const Key &key) -> Progression;

/// Bridge of rhythm changes: a chain of secondary dominants
/// (III7 VI7 II7 V7) repeated.
[[nodiscard]] auto rhythm_changes_b(const Key &key) -> Progression;

/// The full 32-bar AABA rhythm-changes form.
[[nodiscard]] auto rhythm_changes(const Key &key) -> Progression;

} // namespace selfsynth::music::jazz
