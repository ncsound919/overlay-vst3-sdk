#pragma once

#include <array>
#include <atomic>
#include <cstddef>

namespace opk {

// Fixed-capacity single-producer / single-consumer ring. Wait-free on both
// sides and allocation-free: the producer (UI or host thread) pushes, the
// consumer (audio thread) pops.
template <typename T, std::size_t Capacity>
class SpscQueue {
    static_assert(Capacity >= 2, "SpscQueue needs at least two slots");

  public:
    bool push(const T& value) noexcept
    {
        const std::size_t write = writeIndex_.load(std::memory_order_relaxed);
        const std::size_t next = (write + 1) % Capacity;
        if (next == readIndex_.load(std::memory_order_acquire)) return false; // full
        buffer_[write] = value;
        writeIndex_.store(next, std::memory_order_release);
        return true;
    }

    bool pop(T& out) noexcept
    {
        const std::size_t read = readIndex_.load(std::memory_order_relaxed);
        if (read == writeIndex_.load(std::memory_order_acquire)) return false; // empty
        out = buffer_[read];
        readIndex_.store((read + 1) % Capacity, std::memory_order_release);
        return true;
    }

    int pop(T* out, int max) noexcept
    {
        int count = 0;
        while (count < max && pop(out[count])) ++count;
        return count;
    }

    bool empty() const noexcept
    {
        return readIndex_.load(std::memory_order_acquire)
               == writeIndex_.load(std::memory_order_acquire);
    }

  private:
    std::array<T, Capacity> buffer_ {};
    std::atomic<std::size_t> writeIndex_ { 0 };
    std::atomic<std::size_t> readIndex_ { 0 };
};

} // namespace opk
