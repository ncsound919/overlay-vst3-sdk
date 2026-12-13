#pragma once

#include "DrumClip.h"

#include <vector>

namespace beathouse
{

/** MPC-style chop slicer: splits a DrumClip into triggerable slices.

    Slices are laid out on the clip's 16th-note grid (slicesPerBar slices per
    bar), each mapped to a percussion pad for trigger placement.
*/
class ChopSlicer final
{
public:
    struct Slice
    {
        int index = 0;      // slice number (0-based)
        int stepStart = 0;  // grid step of the slice
        int stepLength = 0; // steps occupied by the slice
        int padIndex = 0;   // pad mapped to this slice
        int velocity = 100; // trigger velocity layer (3 levels like the percussion VST)
    };

    std::vector<Slice> slice (const DrumClip& clip, int slicesPerBar) const;

    /** Round-robin trigger pick for a slice index (MPC pad trigger behavior).
        Returns the next slice index to play. */
    int trigger (int sliceIndex, int slicesPerBar) const noexcept;

private:
    mutable int lastTriggered_ = -1;
};

} // namespace beathouse
