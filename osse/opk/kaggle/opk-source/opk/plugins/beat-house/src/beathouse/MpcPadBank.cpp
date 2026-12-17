#include "MpcPadBank.h"

namespace beathouse
{

void MpcPadBank::assignSlices (int padIndex, int sliceStart, int sliceCount, int groupId)
{
    if (padIndex < 0 || padIndex >= kPads) return;
    sliceStarts_[padIndex] = sliceStart;
    sliceCounts_[padIndex] = sliceCount;
    groupIds_[padIndex] = groupId;
    muteGroup_.assign (padIndex, groupId);
}

void MpcPadBank::assignGroup (int padIndex, int groupId)
{
    if (padIndex < 0 || padIndex >= kPads) return;
    groupIds_[padIndex] = groupId;
    muteGroup_.assign (padIndex, groupId);
}

int MpcPadBank::sliceStart (int padIndex) const noexcept
{
    return padIndex >= 0 && padIndex < kPads ? sliceStarts_[padIndex] : 0;
}

int MpcPadBank::sliceCount (int padIndex) const noexcept
{
    return padIndex >= 0 && padIndex < kPads ? sliceCounts_[padIndex] : 0;
}

int MpcPadBank::groupId (int padIndex) const noexcept
{
    return padIndex >= 0 && padIndex < kPads ? groupIds_[padIndex] : -1;
}

std::vector<int> MpcPadBank::trigger (int padIndex)
{
    std::vector<int> slices;
    if (padIndex < 0 || padIndex >= kPads) return slices;

    // Track the pad as active so a later choke on its group releases it.
    muteGroup_.trigger (padIndex);

    const int count = sliceCounts_[padIndex];
    if (count > 0)
        slices.push_back (sliceStarts_[padIndex] + rrCounters_[padIndex]++ % count);
    return slices;
}

MpcPadBank::TriggerResult MpcPadBank::triggerWithChoke (int padIndex)
{
    TriggerResult result;
    if (padIndex < 0 || padIndex >= kPads) return result;

    result.released = muteGroup_.trigger (padIndex);

    const int count = sliceCounts_[padIndex];
    if (count > 0)
        result.slices.push_back (sliceStarts_[padIndex] + rrCounters_[padIndex]++ % count);
    return result;
}

} // namespace beathouse
