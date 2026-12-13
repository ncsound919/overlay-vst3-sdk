#pragma once

namespace beathouse
{

/** Single percussion hit: pad, 16th-note step, velocity, timing offset. */
struct Hit
{
    int padIndex = -1;          // 0-based Percussion pad
    int step = 0;               // 16th-note step index within the loop
    int velocity = 100;         // 0-127
    double timeOffsetMs = 0.0;  // microtiming offset (humanize)
};

} // namespace beathouse
