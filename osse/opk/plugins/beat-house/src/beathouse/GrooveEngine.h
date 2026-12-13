#pragma once

#include "Hit.h"
#include "Pads.h"

#include <cstdint>

namespace beathouse
{

/** Deterministic groove engine: velocity layers, round robin and microtiming.

    All randomness comes from a seeded PRNG (SplitMix64), so a given seed and
    call sequence always yields the same hits - deterministic replay is a
    SessionPlayer hard veto (docs/session-musicians/SESSION-PLAYER-SPEC.md).

    RT-safe core logic: no allocation, no locking, no I/O.
*/
class GrooveEngine final
{
public:
    static constexpr int kMaxVelocityLayers = 3; // percussion.json: 1-3
    static constexpr int kMaxRoundRobin = 8;     // percussion.json: 1-8

    struct Options
    {
        int velocityLayers = 1; // 1-3
        int roundRobin = 1;     // 1-8
        double microTimingMs = 0.0; // ± ms offset applied to hit timing
    };

    void prepare (const Options& newOptions) noexcept;

    /** Velocity (0-127) for a pad/step with layered, jittered character. */
    int velocityFor (int padIndex, int step, uint64_t seed) const noexcept;

    /** Round-robin sample pick index for a pad/step (0..layers-1). */
    int roundRobinFor (int padIndex, int step, uint64_t seed) const noexcept;

    /** Microtiming offset in ms for a hit. */
    double timingOffsetMs (int step, uint64_t seed) const noexcept;

    int velocityLayers() const noexcept { return options.velocityLayers; }
    int roundRobin() const noexcept { return options.roundRobin; }

private:
    static uint64_t prng (uint64_t& state) noexcept;

    Options options;
};

} // namespace beathouse
