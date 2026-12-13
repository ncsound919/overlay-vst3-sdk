#pragma once

#include "selfsynth/music/chord.hpp"
#include "selfsynth/music/key.hpp"
#include "selfsynth/music/pitch.hpp"
#include "selfsynth/music/progression.hpp"
#include "selfsynth/music/voicing.hpp"

#include <optional>
#include <string>
#include <vector>

namespace selfsynth::music {

/// Close-position voicing: every chord tone stacked upward from `lowest`.
[[nodiscard]] auto chord_to_notes(const Chord &chord, int lowest_midi) -> std::optional<Voicing>;

/// Enumerates all close-position voicings (inversions and octaves) of `chord`
/// inside [`lowest_midi`, `highest_midi`] whose span is at most `max_span`.
/// Slash chords keep the slash note in the bass (including non-chord-tone
/// slash basses such as `F/G`).
[[nodiscard]] auto voicing_candidates(const Chord &chord, int lowest_midi, int highest_midi,
                                      int max_span = 24) -> std::vector<Voicing>;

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

/// Semitone interval of the chord's fifth (6 for diminished, 8 for augmented,
/// 7 otherwise). Useful for basslines and power chords.
[[nodiscard]] auto chord_fifth_interval(ChordQuality quality) noexcept -> int;

/// Diatonic triad quality built on scale `degree` (1-7) in `key`.
[[nodiscard]] auto degree_triad(const Key &key, int degree) noexcept -> ChordQuality;

/// Diatonic seventh-chord quality built on scale `degree` (1-7) in `key`.
[[nodiscard]] auto degree_seventh(const Key &key, int degree) noexcept -> ChordQuality;

/// Diatonic chord on scale `degree` (1-7) in `key`. Returns `nullopt` if out of range.
[[nodiscard]] auto diatonic_chord(const Key &key, int degree,
                                  bool seventh = true) -> std::optional<Chord>;

/// True when every tone of `chord` (and its slash bass, if any) belongs to `key`.
[[nodiscard]] auto chord_is_diatonic(const Key &key, const Chord &chord) noexcept -> bool;

/// Idiomatic borrowed (modal-interchange) chords for `key`.
[[nodiscard]] auto borrowed_chords(const Key &key) -> std::vector<Chord>;

/// Distinct non-diatonic roots used by `borrowed_chords(key)`.
[[nodiscard]] auto modal_interchange_roots(const Key &key) -> std::vector<PitchClass>;

enum class SuggestionCategory : std::uint8_t {
    diatonic = 0,
    borrowed,
    secondary_dominant,
};

struct ChordSuggestion {
    Chord chord;
    std::string roman;
    SuggestionCategory category{SuggestionCategory::diatonic};
    int voice_leading_distance{0};
    int score{0};

    friend auto operator==(const ChordSuggestion &,
                           const ChordSuggestion &) noexcept -> bool = default;
};

/// Deterministic chord-suggestion engine: ranks diatonic, modal-interchange, and
/// secondary-dominant candidates by harmonic function from the previous chord
/// and voice-leading distance.
[[nodiscard]] auto suggest_next_chords(const Key &key, const Progression *so_far = nullptr,
                                       const Voicing *previous_voicing = nullptr,
                                       bool include_borrowed = true,
                                       std::size_t max_results = 8) -> std::vector<ChordSuggestion>;

/// Roman-numeral label for a chord in a key, e.g. "IVmaj7", "ii7", "V7/vi" is
/// out of scope for the base analyser. Chromatic roots are prefixed with "?".
[[nodiscard]] auto roman_numeral(const Chord &chord, const Key &key) -> std::string;

/// Transposes a progression by an interval, preserving chord quality.
[[nodiscard]] auto transpose(const Progression &progression,
                             Interval interval) -> std::optional<Progression>;

/// Root-motion interval (in semitones, 0-11) between consecutive chords.
[[nodiscard]] auto root_motion(const Chord &from, const Chord &to) noexcept -> int;

} // namespace selfsynth::music
