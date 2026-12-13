#include "GrooveEngine.h"

namespace beathouse
{

namespace
{
/** SplitMix64 PRNG - fast, small state, good enough for pattern jitter. */
uint64_t nextRandom (uint64_t& state) noexcept
{
    state += 0x9E3779B97F4A7C15ULL;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

/** Base velocity per role, from the Pad table (docs/drums/PERCUSSION-MAPPING.md). */
int baseVelocity (int padIndex) noexcept
{
    const Pad& pad = Pads::get (padIndex);
    if (pad.role == "kick")    return 110;
    if (pad.role == "snare")   return 100;
    if (pad.role == "ghost")   return 60;
    if (pad.role == "clap")    return 90;
    if (pad.role == "cym")     return 75;
    if (pad.role == "toms")    return 95;
    if (pad.role == "hat c" || pad.role == "hat o" || pad.role == "hat p" || pad.role == "hat alt")
        return 80;
    return 70; // perc, hat c, etc.
}
}

uint64_t GrooveEngine::prng (uint64_t& state) noexcept
{
    return nextRandom (state);
}

void GrooveEngine::prepare (const Options& newOptions) noexcept
{
    options.velocityLayers = newOptions.velocityLayers < 1 ? 1
                           : newOptions.velocityLayers > kMaxVelocityLayers ? kMaxVelocityLayers
                           : newOptions.velocityLayers;
    options.roundRobin = newOptions.roundRobin < 1 ? 1
                       : newOptions.roundRobin > kMaxRoundRobin ? kMaxRoundRobin
                       : newOptions.roundRobin;
    options.microTimingMs = newOptions.microTimingMs;
}

int GrooveEngine::velocityFor (int padIndex, int step, uint64_t seed) const noexcept
{
    uint64_t state = seed ^ 0xD1B54A32D192ED03ULL ^ static_cast<uint64_t> (step) * 0x9E3779B97F4A7C15ULL;
    const uint64_t mix = nextRandom (state);
    // Velocity layers: 1-3 discrete, ±10% jitter around the role base.
    const int layer = static_cast<int> (mix % static_cast<uint64_t> (options.velocityLayers));
    int velocity = baseVelocity (padIndex) - 10 + layer * 5;
    const int jitter = static_cast<int> ((mix >> 8) % 21) - 10; // -10..+10
    velocity += jitter;
    if (velocity < 1) velocity = 1;
    if (velocity > 127) velocity = 127;
    return velocity;
}

int GrooveEngine::roundRobinFor (int padIndex, int step, uint64_t seed) const noexcept
{
    uint64_t state = seed ^ 0x85EBCA6B ^ static_cast<uint64_t> (step) * 0xC2B2AE3D27D4EB4FULL;
    const uint64_t mix = nextRandom (state);
    return static_cast<int> (mix % static_cast<uint64_t> (options.roundRobin));
}

double GrooveEngine::timingOffsetMs (int step, uint64_t seed) const noexcept
{
    if (options.microTimingMs <= 0.0)
        return 0.0;
    uint64_t state = seed ^ 0x27D4EB2F165667C5ULL ^ static_cast<uint64_t> (step) * 0x9E3779B97F4A7C15ULL;
    const uint64_t mix = nextRandom (state);
    const double unit = (static_cast<double> (mix % 20001) - 10000.0) / 10000.0; // -1..+1
    return unit * options.microTimingMs;
}

} // namespace beathouse
