#include "opk/response.h"

namespace opk {

void ResponseCurve::clear() noexcept
{
    count_.store(0, std::memory_order_release);
    for (int i = 0; i < kCapacity; ++i) {
        frequencies_[i].store(0.0f, std::memory_order_relaxed);
        gains_[i].store(0.0f, std::memory_order_relaxed);
    }
}

bool ResponseCurve::setFrequencyGrid(const float* hz, int count) noexcept
{
    if (!hz || count <= 0 || count > kCapacity) return false;
    for (int i = 0; i < count; ++i) {
        if (!(hz[i] > 0.0f)) return false;
        if (i > 0 && !(hz[i] > hz[i - 1])) return false;
    }
    for (int i = 0; i < count; ++i) frequencies_[i].store(hz[i], std::memory_order_relaxed);
    count_.store(count, std::memory_order_release);
    return true;
}

int ResponseCurve::pointCount() const noexcept
{
    return count_.load(std::memory_order_acquire);
}

float ResponseCurve::frequency(int index) const noexcept
{
    if (index < 0 || index >= pointCount()) return 0.0f;
    return frequencies_[index].load(std::memory_order_relaxed);
}

void ResponseCurve::setGainDb(int index, float db) noexcept
{
    if (index < 0 || index >= pointCount()) return;
    gains_[index].store(db, std::memory_order_relaxed);
}

float ResponseCurve::gainDb(int index) const noexcept
{
    if (index < 0 || index >= pointCount()) return 0.0f;
    return gains_[index].load(std::memory_order_relaxed);
}

} // namespace opk
