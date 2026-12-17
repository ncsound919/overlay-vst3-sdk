#include "MuteGroup.h"

#include <algorithm>

namespace beathouse
{

void MuteGroup::assign (int padIndex, int groupId)
{
    auto found = std::find_if (entries_.begin(), entries_.end(),
                                [padIndex] (const Entry& e) { return e.padIndex == padIndex; });
    if (found != entries_.end())
    {
        found->groupId = groupId;
        found->active = false;
        return;
    }
    if (padIndex < 0 || padIndex >= Pads::kCount) return;
    entries_.push_back ({ padIndex, groupId, false });
}

int MuteGroup::groupOf (int padIndex) const noexcept
{
    const auto it = std::find_if (entries_.begin(), entries_.end(),
                                  [padIndex] (const Entry& e) { return e.padIndex == padIndex; });
    return it != entries_.end() ? it->groupId : -1;
}

bool MuteGroup::isActive (int padIndex) const noexcept
{
    const auto it = std::find_if (entries_.begin(), entries_.end(),
                                  [padIndex] (const Entry& e) { return e.padIndex == padIndex; });
    return it != entries_.end() && it->active;
}

std::vector<int> MuteGroup::trigger (int padIndex)
{
    std::vector<int> released;
    if (padIndex < 0 || padIndex >= Pads::kCount) return released;

    // Deactivate any active pad in this pad's group (if assigned).
    const int groupId = groupOf (padIndex);
    if (groupId >= 0)
    {
        for (Entry& entry : entries_)
        {
            if (entry.active && entry.groupId == groupId && entry.padIndex != padIndex)
            {
                entry.active = false;
                released.push_back (entry.padIndex);
            }
        }
    }

    // Triggering a pad only activates it; other pads ring unless choke-released.
    for (Entry& entry : entries_)
        if (entry.padIndex == padIndex)
            entry.active = true;
    return released;
}

void MuteGroup::choke (int padIndex)
{
    const int groupId = groupOf (padIndex);
    if (groupId < 0) return;
    for (Entry& entry : entries_)
        if (entry.active && entry.groupId == groupId)
            entry.active = false;
}

void MuteGroup::releaseAll() noexcept
{
    for (Entry& entry : entries_)
        entry.active = false;
}

} // namespace beathouse
