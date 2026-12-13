#pragma once

#include "Hit.h"
#include "StepSequencer.h"

#include <cstdint>
#include <string>
#include <vector>

namespace beathouse
{

/** Drum session player v1 - rule-based, theory-aware generation.

    Generates a StepSequencer pattern (drum piano roll) from a genre/key/bpm
    context. Hard vetoes per docs/session-musicians/SESSION-PLAYER-SPEC.md:
    - theory/key respect: perc hits pick from the parsed scale (theory-aware)
    - density caps: velocity pileups per role per bar are limited
    - safety: velocities are capped, ghost roles stay soft
    - determinism: same seed always produces the same pattern (SplitMix64)
    - no named-artist references anywhere (anonymity principle)
*/
class DrumSessionPlayer final
{
public:
    struct Options
    {
        std::string genre = "trap";    // e.g. trap, boom_bap, house, pop, rnb, lofi
        std::string key = "F# minor";
        double bpm = 140.0;
        int bars = 4;
        int density = 1;               // 0 light, 1 normal, 2 heavy
        uint64_t seed = 0x5EED1234;
    };

    StepSequencer generate (const Options& options) const;

    /** Scale degrees (midi pitch-class offsets) for a key string like "A minor". */
    static std::vector<int> scaleForKey (const std::string& key);

private:
    static uint64_t prng (uint64_t& state) noexcept;
};

} // namespace beathouse
