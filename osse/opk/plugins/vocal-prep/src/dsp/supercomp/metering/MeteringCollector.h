#pragma once

#include "../dynamics/CompressorTypes.h"

#include <atomic>
#include <array>
#include <cstddef>

namespace supercomp::dsp {

// Single-producer (audio thread) / single-consumer (UI/message thread) lock-free FIFO.
// RT-safe push: no allocation, no locks.
template <size_t Capacity = 256>
class MeteringCollector {
    static_assert((Capacity & (Capacity - 1)) == 0, "Capacity must be power of two");

public:
    bool push(const MeteringFrame& frame) noexcept {
        const size_t write = write_.load(std::memory_order_relaxed);
        const size_t next = (write + 1) & mask_;
        if (next == read_.load(std::memory_order_acquire)) return false; // full
        buffer_[write] = frame;
        write_.store(next, std::memory_order_release);
        return true;
    }

    bool pop(MeteringFrame& out) noexcept {
        const size_t read = read_.load(std::memory_order_relaxed);
        if (read == write_.load(std::memory_order_acquire)) return false; // empty
        out = buffer_[read];
        read_.store((read + 1) & mask_, std::memory_order_release);
        return true;
    }

    bool popLatest(MeteringFrame& out) noexcept {
        bool got = false;
        MeteringFrame tmp{};
        while (pop(tmp)) { out = tmp; got = true; }
        return got;
    }

    void clear() noexcept {
        read_.store(0, std::memory_order_relaxed);
        write_.store(0, std::memory_order_relaxed);
    }

private:
    static constexpr size_t mask_ = Capacity - 1;
    std::array<MeteringFrame, Capacity> buffer_{};
    std::atomic<size_t> read_{0};
    std::atomic<size_t> write_{0};
};

} // namespace supercomp::dsp
