#pragma once

#include "smokin/music/chord.hpp"
#include "smokin/music/key.hpp"
#include "smokin/music/pitch.hpp"
#include "smokin/music/progression.hpp"
#include "smokin/music/voicing.hpp"

#include <optional>
#include <string>
#include <vector>

namespace smokin::music {

/// Close-position voicing: every chord tone stacked upward from `lowest`.
[[nodiscard]] auto chord_to_notes(const Chord &chord, int lowest_midi) -> std::optional<Voicing>;

/// Chooses an inversion and octave placement for `chord` inside
/// [`lowest_midi`, `highest_midi`]. When `previous` is supplied, the candidate
/// with the smallest summed voice-leading distance wins; otherwise the voicing
/// closest to the centre of the register wins. Slash chords keep the slash note
/// in the bass. `max_span` bounds the distance from the lowest to highest note.
[[nodiscard]] auto voice_chord(const Chord &chord, int lowest_midi, int highest_midi,
                               const Voicing *previous = nullptr,
                               int max_span = 24) -> std::optional<Voicing>;

/// Same search as `voice_chord`, then applies a standard spacing family. If a
/// transformed candidate leaves the register or span bound, the close voicing
/// is returned instead, so this never weakens the harness contract.
[[nodiscard]] auto voice_chord_styled(const Chord &chord, int lowest_midi, int highest_midi,
                                      VoicingStyle style, const Voicing *previous = nullptr,
                                      int max_span = 24) -> std::optional<Voicing>;

/// Roman-numeral label for a chord in a key, e.g. "IVmaj7", "ii7", "V7/vi" is
/// out of scope for the base analyser. Chromatic roots are prefixed with "?".
[[nodiscard]] auto roman_numeral(const Chord &chord, const Key &key) -> std::string;

/// Transposes a progression by an interval, preserving chord quality.
[[nodiscard]] auto transpose(const Progression &progression,
                             Interval interval) -> std::optional<Progression>;

/// Root-motion interval (in semitones, 0-11) between consecutive chords.
[[nodiscard]] auto root_motion(const Chord &from, const Chord &to) noexcept -> int;

} // namespace smokin::music
