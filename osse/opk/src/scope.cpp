#include "opk/scope.h"

#include <algorithm>

namespace opk {

void Scope::clear() noexcept
{
    for (int i = 0; i < kCapacity; ++i) {
        left_[i].store(0.0f, std::memory_order_relaxed);
        right_[i].store(0.0f, std::memory_order_relaxed);
    }
    writeIndex_.store(0, std::memory_order_relaxed);
}

void Scope::write(float left, float right) noexcept
{
    const std::uint32_t index = writeIndex_.load(std::memory_order_relaxed);
    left_[index].store(left, std::memory_order_relaxed);
    right_[index].store(right, std::memory_order_relaxed);
    writeIndex_.store((index + 1) % kCapacity, std::memory_order_release);
}

int Scope::read(float* interleaved, int maxFrames) const noexcept
{
    if (!interleaved || maxFrames <= 0) return 0;

    const std::uint32_t write = writeIndex_.load(std::memory_order_acquire);
    const int available = std::min(maxFrames, kCapacity);
    const std::uint32_t start =
        (write + kCapacity - static_cast<std::uint32_t>(available)) % kCapacity;

    for (int i = 0; i < available; ++i) {
        const std::uint32_t index = (start + static_cast<std::uint32_t>(i)) % kCapacity;
        interleaved[i * 2] = left_[index].load(std::memory_order_relaxed);
        interleaved[i * 2 + 1] = right_[index].load(std::memory_order_relaxed);
    }
    return available;
}

} // namespace opk
