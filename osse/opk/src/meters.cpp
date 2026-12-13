#include "opk/meters.h"

namespace opk {
namespace {
const MeterInfo kEmptyMeter {};
} // namespace

MeterIndex MeterRegistry::add(const MeterInfo& info) noexcept
{
    if (count_ >= kMaxMeters) return kInvalidMeter;
    if (info.id.empty()) return kInvalidMeter;
    if (find(info.id) != kInvalidMeter) return kInvalidMeter;

    infos_[count_] = info;
    values_[count_].store(info.min, std::memory_order_relaxed);
    return count_++;
}

void MeterRegistry::clear() noexcept
{
    count_ = 0;
}

const MeterInfo& MeterRegistry::info(MeterIndex index) const noexcept
{
    return (index >= 0 && index < count_) ? infos_[index] : kEmptyMeter;
}

MeterIndex MeterRegistry::find(std::string_view id) const noexcept
{
    for (int i = 0; i < count_; ++i) {
        const std::string_view candidate = infos_[i].id;
        if (candidate.size() == id.size() && candidate == id) return i;
    }
    return kInvalidMeter;
}

void MeterRegistry::setValue(MeterIndex index, float value) noexcept
{
    if (index < 0 || index >= count_) return;
    values_[index].store(value, std::memory_order_relaxed);
}

float MeterRegistry::value(MeterIndex index) const noexcept
{
    if (index < 0 || index >= count_) return 0.0f;
    return values_[index].load(std::memory_order_relaxed);
}

float MeterRegistry::normalised(MeterIndex index) const noexcept
{
    if (index < 0 || index >= count_) return 0.0f;
    const MeterInfo& meta = infos_[index];
    const float range = meta.max - meta.min;
    if (range <= 0.0f) return 0.0f;
    const float v = value(index);
    const float n = (v - meta.min) / range;
    return n < 0.0f ? 0.0f : (n > 1.0f ? 1.0f : n);
}

} // namespace opk
