#include "ChopSlicer.h"

#include "Pads.h"

#include <algorithm>

namespace beathouse
{

std::vector<ChopSlicer::Slice> ChopSlicer::slice (const DrumClip& clip, int slicesPerBar) const
{
    std::vector<Slice> slices;
    const int slicesPerBarClamped = slicesPerBar < 1 ? 1 : slicesPerBar;
    const int stepsPerSlice = std::max (1, StepSequencer::kStepsPerBar / slicesPerBarClamped);
    int sliceIndex = 0;

    for (int bar = 0; bar < clip.bars(); ++bar)
    {
        for (int i = 0; i < slicesPerBarClamped; ++i)
        {
            Slice slice;
            slice.index = sliceIndex++;
            slice.stepStart = bar * StepSequencer::kStepsPerBar + i * stepsPerSlice;
            slice.stepLength = stepsPerSlice;
            slice.padIndex = Pads::get (3).index; // default snare pad (Chop Station target)
            slice.velocity = 100;
            slices.push_back (slice);
        }
    }
    return slices;
}

int ChopSlicer::trigger (int sliceIndex, int slicesPerBar) const noexcept
{
    const int slices = slicesPerBar < 1 ? 1 : slicesPerBar;
    const int base = lastTriggered_ >= 0 ? lastTriggered_ : sliceIndex;
    lastTriggered_ = (base + 1) % slices; // round robin to the next slice
    return lastTriggered_;
}

} // namespace beathouse
