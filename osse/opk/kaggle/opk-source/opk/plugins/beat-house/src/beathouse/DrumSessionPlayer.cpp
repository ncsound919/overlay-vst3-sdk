#include "DrumSessionPlayer.h"

#include "GrooveEngine.h"
#include "Pads.h"

#include <algorithm>
#include <map>

namespace beathouse
{

namespace
{

/** SplitMix64 PRNG - deterministic for a fixed seed. */
uint64_t nextRandom (uint64_t& state) noexcept
{
    state += 0x9E3779B97F4A7C15ULL;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

double frand (uint64_t& state) noexcept
{
    return static_cast<double> (nextRandom (state) >> 11) * (1.0 / 9007199254740992.0);
}

/** Root note of a key string like "F# minor" -> 6 (F#/Gb). */
int rootNote (const std::string& key) noexcept
{
    if (key.empty()) return 0;
    int root = 0;
    switch (key[0])
    {
        case 'C': root = 0;  break;
        case 'D': root = 2;  break;
        case 'E': root = 4;  break;
        case 'F': root = 5;  break;
        case 'G': root = 7;  break;
        case 'A': root = 9;  break;
        case 'B': root = 11; break;
        default:  root = 0;  break;
    }
    for (size_t i = 1; i < key.size(); ++i)
    {
        if (key[i] == '#') ++root;
        if (key[i] == 'b') --root;
    }
    return root < 0 ? root + 12 : (root > 11 ? root - 12 : root);
}

/** Natural minor / major scale degrees from the key string. */
std::vector<int> scaleForMode (const std::string& key, bool minor)
{
    const int root = rootNote (key);
    if (minor)
        return { root + 0,  root + 2,  root + 3,  root + 5,
                 root + 7,  root + 8,  root + 10 }; // A minor: A B C D E F G
    return { root + 0,  root + 2,  root + 4,  root + 5,
             root + 7,  root + 9,  root + 11 };     // C major: C D E F G A B
}

struct RoleLimits
{
    int kick = 8;   // max hits per bar
    int snare = 6;  // max hits per bar (ghosts counted, vetoes after ghost)
    int perc = 12;  // shaker/clave/tamb/cym
    int hats = 32;
};

constexpr int kBaseStepsPerBar = 16;

} // namespace

uint64_t DrumSessionPlayer::prng (uint64_t& state) noexcept
{
    return nextRandom (state);
}

std::vector<int> DrumSessionPlayer::scaleForKey (const std::string& key)
{
    const std::string lower = [&key] {
        std::string s = key;
        std::transform (s.begin(), s.end(), s.begin(),
                        [] (unsigned char c) { return static_cast<char> (::tolower (c)); });
        return s;
    }();

    const bool minor = lower.find ("minor") != std::string::npos
                    || lower.find ("min")   != std::string::npos;
    const bool major = lower.find ("major") != std::string::npos;

    std::vector<int> scale = scaleForMode (key, minor && !major);

    // Normalize to 0-11 pitch classes and drop duplicates (octave wrap).
    for (int& degree : scale)
        degree = ((degree % 12) + 12) % 12;
    std::sort (scale.begin(), scale.end());
    scale.erase (std::unique (scale.begin(), scale.end()), scale.end());
    return scale;
}

StepSequencer DrumSessionPlayer::generate (const Options& options) const
{
    StepSequencer pattern;
    const int bars = options.bars > 0 ? options.bars : 4;
    const int totalSteps = kBaseStepsPerBar * bars;

    const std::vector<int> scale = scaleForKey (options.key);
    if (scale.empty()) return pattern;

    const int density = options.density < 0 ? 0 : (options.density > 2 ? 2 : options.density);
    const double probScale = 0.45 + 0.20 * static_cast<double> (density); // 0.45..0.85
    const uint64_t seed = options.seed == 0 ? 1 : options.seed;

    uint64_t rng = seed;

    // Velocity bases from the pad map (docs/drums/PERCUSSION-MAPPING.md).
    const int kickPad   = Pads::get (0).index; // 808 Kick
    const int snarePad  = Pads::get (3).index; // Trap Snare
    const int ghostPad  = Pads::get (5).index; // Ghost Snare
    const int clapPad   = Pads::get (6).index; // Clap
    const int shakerPad = Pads::findByRole ("perc") ? Pads::findByRole ("perc")->index : 7;

    RoleLimits limits;
    std::map<std::string, int> roleCounts; // pileup veto: count per role per bar

    auto tryAdd = [&] (int padIndex, int step, int velocity) {
        if (padIndex < 0 || step < 0 || step >= totalSteps)
            return;
        if (velocity < 1 || velocity > 127)
            return; // safety veto
        const std::string role = Pads::get (padIndex).role;
        if (roleCounts[role] >= limits.kick && role == "kick") return;
        if (roleCounts[role] >= limits.snare && role == "snare") return;
        if (roleCounts[role] >= limits.perc && role == "perc") return;
        if (roleCounts[role] >= limits.hats && role == "hat c") return;
        ++roleCounts[role];
        Hit hit;
        hit.padIndex = padIndex;
        hit.step = step;
        hit.velocity = velocity;
        hit.timeOffsetMs = 0.0;
        pattern.addHit (hit);
    };

    int countedBar = -1;

    for (int step = 0; step < totalSteps; ++step)
    {
        const int bar = step / kBaseStepsPerBar;
        const bool barStart = (step % kBaseStepsPerBar) == 0;

        // Role limits are per bar, so the pileup counters restart each bar.
        if (bar != countedBar)
        {
            roleCounts.clear();
            countedBar = bar;
        }
        const bool isSnareSlot = (step % 4 == 0); // beats 2 and 4 within the bar

        // Kick: downbeat every bar + offbeat accents (triggers on even steps).
        if (barStart || (step % 8 == 4))
        {
            const double p = (barStart ? 0.85 : 0.35) * probScale;
            if (frand (rng) < p)
                tryAdd (kickPad, step, static_cast<int> (frand (rng) * 25 + 95));
        }

        // Snare: beats 2 and 4 (step % 4 == 0 within bar, i.e. steps 4 and 12).
        if (isSnareSlot)
        {
            if (frand (rng) < 0.75 * probScale)
                tryAdd (snarePad, step, static_cast<int> (frand (rng) * 30 + 85));
            // Ghost snare layer on the offbeat between beats.
            if (frand (rng) < 0.30 * probScale)
                tryAdd (ghostPad, step + (step % 8 == 0 ? -1 : 1), static_cast<int> (frand (rng) * 15 + 35));
        }

        // Hats: 8th notes, some open on beats 2 and 4.
        if ((step % 2) == 0)
        {
            if (frand (rng) < 0.80 * probScale)
                tryAdd (Pads::get (9).index, step, static_cast<int> (frand (rng) * 25 + 60)); // Hat Closed
            if (isSnareSlot && frand (rng) < 0.25 * probScale)
                tryAdd (Pads::get (10).index, step, static_cast<int> (frand (rng) * 20 + 70)); // Hat Open
        }

        // Perc: scale-degree picks on 16ths (theory-aware accents).
        if ((step % 4) == 2)
        {
            if (frand (rng) < 0.45 * probScale)
            {
                const int degree = static_cast<int> (scale[(nextRandom (rng) % static_cast<uint64_t> (scale.size()))]);
                tryAdd (shakerPad, step, static_cast<int> (frand (rng) * 30 + 60) + degree % 7);
            }
        }

        // Fill: last bar, perc hits on toms/cyms (v1).
        if (bar == bars - 1 && frand (rng) < 0.15 * probScale)
        {
            const int fillPads[3] = { Pads::get (6).index,  // Clap
                                      Pads::get (21).index, // Toms Low
                                      Pads::get (23).index }; // Toms High
            const int pick = static_cast<int> (nextRandom (rng) % 3u);
            tryAdd (fillPads[pick], step, static_cast<int> (frand (rng) * 40 + 100));
        }
    }

    // Clap layer on snare beats (optional groove texture).
    if (bars >= 1 && frand (rng) < 0.30 * probScale)
        tryAdd (clapPad, 8, static_cast<int> (frand (rng) * 30 + 70));

    return pattern;
}

} // namespace beathouse
