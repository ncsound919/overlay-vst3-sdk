#pragma once

#include "MuteGroup.h"
#include "Pads.h"

#include <array>
#include <vector>

namespace beathouse
{

/** MPC-style pad bank: 24 pads that trigger assigned sample chops.

    Hitting a pad triggers its assigned slices round-robin. Wiring a
    MuteGroup gives classic choke behavior (crash/hats releasing).
*/
class MpcPadBank final
{
public:
    static constexpr int kPads = Pads::kCount;

    MpcPadBank() { groupIds_.fill (-1); }

    /** Assign a pad a slice range [sliceStart, sliceStart + sliceCount). */
    void assignSlices (int padIndex, int sliceStart, int sliceCount, int groupId = -1);
    void assignGroup (int padIndex, int groupId);

    int sliceStart (int padIndex) const noexcept;
    int sliceCount (int padIndex) const noexcept;
    int groupId (int padIndex) const noexcept;

    /** Trigger a pad: returns the slice indices to play (round robin). */
    std::vector<int> trigger (int padIndex);

    /** Trigger result including pads released by choke groups. */
    struct TriggerResult
    {
        std::vector<int> slices;   // chop slices to play
        std::vector<int> released; // pads released (choked) by this trigger
    };

    TriggerResult triggerWithChoke (int padIndex);

private:
    std::array<int, kPads> sliceStarts_ = {};
    std::array<int, kPads> sliceCounts_ = {};
    std::array<int, kPads> groupIds_ = {};
    std::array<int, kPads> rrCounters_ = {};
    MuteGroup muteGroup_;
};

} // namespace beathouse
