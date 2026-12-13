#pragma once

#include "Pads.h"

#include <vector>

namespace beathouse
{

/** Choke groups (MPC mute groups): triggering a pad releases the group's active pad.

    RT-safe core logic, no allocation in trigger paths.
*/
class MuteGroup final
{
public:
    void assign (int padIndex, int groupId);
    int groupOf (int padIndex) const noexcept;  // -1 when unassigned
    bool isActive (int padIndex) const noexcept;

    /** Trigger a pad: releases the group's active pad, marks this one active.
        Returns the pads that were released (choked). */
    std::vector<int> trigger (int padIndex);

    /** Choke a pad's group (e.g. footswitch choke) - releases the active pad. */
    void choke (int padIndex);

    void releaseAll() noexcept;

private:
    struct Entry
    {
        int padIndex;
        int groupId;
        bool active;
    };
    std::vector<Entry> entries_;
};

} // namespace beathouse
