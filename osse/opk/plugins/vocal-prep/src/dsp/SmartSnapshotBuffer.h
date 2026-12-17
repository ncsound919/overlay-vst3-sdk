#pragma once

#include <atomic>
#include <cstdint>
#include <type_traits>

#include "SmartEngine.h"

namespace vocalprep
{

// Single-producer / single-consumer triple buffer for the analyzer snapshot.
//
// One writer (the audio thread) publishes, one reader (the processor timer)
// fetches the newest complete snapshot. Three slots mean the writer never
// touches the slot the reader is reading and vice versa; ownership moves only
// through one atomic exchange, so neither side ever waits, allocates or locks.
// A seqlock was rejected because its plain-field copy would race under the
// C++ memory model unless every field were atomic.
class SmartSnapshotBuffer
{
public:
    SmartSnapshotBuffer () noexcept = default;

    // Writer only. Wait-free: one fixed-size copy plus one exchange.
    void publish (const SmartSnapshot& snapshot) noexcept
    {
        slots_[writeIndex_] = snapshot;
        slots_[writeIndex_].serial = ++serial_;

        const std::uint32_t previous =
            shared_.exchange (writeIndex_ | kNewData, std::memory_order_acq_rel);
        writeIndex_ = previous & kIndexMask;
    }

    // Reader only. Returns false when nothing new was published since the last
    // fetch.
    bool fetch (SmartSnapshot& snapshot) noexcept
    {
        const std::uint32_t state = shared_.load (std::memory_order_acquire);
        if ((state & kNewData) == 0)
            return false;

        const std::uint32_t previous =
            shared_.exchange (readIndex_, std::memory_order_acq_rel);
        readIndex_ = previous & kIndexMask;
        snapshot = slots_[readIndex_];
        return true;
    }

private:
    static constexpr std::uint32_t kIndexMask = 0x3u; // three slots
    static constexpr std::uint32_t kNewData   = 0x4u;
    static constexpr int           kNumSlots  = 3;

    static_assert (std::is_trivially_copyable<SmartSnapshot>::value,
                   "the triple buffer copies the snapshot as raw POD");

    SmartSnapshot slots_[kNumSlots] {};
    std::atomic<std::uint32_t> shared_ { 2u }; // third slot, no new data yet
    std::uint32_t writeIndex_ = 0;             // writer only
    std::uint32_t readIndex_ = 1;              // reader only
    std::uint32_t serial_ = 0;                 // writer only
};

} // namespace vocalprep
