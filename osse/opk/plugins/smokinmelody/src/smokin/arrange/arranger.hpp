#pragma once

#include "smokin/harmony/strain.hpp"
#include "smokin/midi/midi.hpp"
#include "smokin/music/performance.hpp"
#include "smokin/music/progression.hpp"

#include <array>
#include <cstdint>

namespace smokin::arrange {

struct ArrangeOptions {
    int bars = 0; // 0 = the progression's own length
    std::uint64_t seed = 1;
    /// Off by default: Overlay Melody ships chords, bass and accents only.
    bool drums = false;
    // Chord-voicing register (Under the Hood settings).
    int registerLow = 48;
    int registerHigh = 84;
    int maxSpan = 24;
    // -1 = the strain's own drum bank, else a Strain index.
    int drumStrain = -1;
    // Voicing spacing family and groove humanization.
    music::VoicingStyle voicing = music::VoicingStyle::close;
    bool humanize = true;
    // Per-part play style (index within the part's block), -1 = seeded pick.
    std::array<int, music::instrumentPartCount> playerStyles{-1, -1, -1, -1, -1, -1, -1, -1};
};

/// Renders a progression into MIDI tracks:
///   1. Progression (ch 1) - voiced chords,
///   2. Bass        (ch 2) - strain bassline,
///   3. Accents     (ch 3) - stabs / plucks / horn hits,
///   4. Rhythm      (ch 4) - melodic guitar/keys comping,
///   5. Vocals      (ch 5) - Take-6-style closes on chord tones,
///   6. Drums       (ch 10) - GM drums, only when `options.drums` is set.
[[nodiscard]] auto arrangeSection(const music::Progression &progression,
                                  const harmony::Groove &groove,
                                  harmony::BassStyle bassStyle,
                                  harmony::AccentStyle accentStyle, harmony::Strain strain,
                                  const ArrangeOptions &options) -> midi::Song;

} // namespace smokin::arrange
