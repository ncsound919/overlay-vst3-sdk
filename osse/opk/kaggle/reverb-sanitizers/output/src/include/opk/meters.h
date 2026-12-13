#pragma once

#include <atomic>
#include <cstdint>
#include <string_view>

namespace opk {

using MeterIndex = std::int32_t;
inline constexpr MeterIndex kInvalidMeter = -1;
inline constexpr int kMaxMeters = 64;

// A meter is a named scalar the audio thread publishes and the UI reads.
// Values are in the meter's own unit (dBFS by default).
struct MeterInfo {
    std::string_view id;   // stable, e.g. "out.l"
    std::string_view name; // display name
    std::string_view unit = "dB";
    float min = -60.0f;
    float max = 0.0f;
};

// Fixed-capacity, lock-free meter transport.
//
//   audio thread: setValue()      (atomic store, wait-free)
//   UI thread:    value(), normalised()
//
// add()/clear() are setup-time only. No allocation anywhere.
class MeterRegistry {
  public:
    MeterIndex add(const MeterInfo& info) noexcept;
    void clear() noexcept;

    int size() const noexcept { return count_; }
    bool empty() const noexcept { return count_ == 0; }

    const MeterInfo& info(MeterIndex index) const noexcept;
    MeterIndex find(std::string_view id) const noexcept;

    void setValue(MeterIndex index, float value) noexcept;
    float value(MeterIndex index) const noexcept;

    // Clamped to 0..1 across the meter's [min, max] range.
    float normalised(MeterIndex index) const noexcept;

  private:
    MeterInfo infos_[kMaxMeters] {};
    std::atomic<float> values_[kMaxMeters] {};
    int count_ = 0;
};

} // namespace opk
