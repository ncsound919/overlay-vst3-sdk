#pragma once

#include <array>
#include <atomic>

namespace opk {

// Frequency-response points published by a plugin and drawn by the UI.
//
// The frequency grid is set once (message thread). Gains are atomic, so the
// message or audio thread can update them while the UI reads without locking.
class ResponseCurve {
  public:
    static constexpr int kCapacity = 128;

    void clear() noexcept;

    // Copies an ascending, positive frequency grid (Hz). Returns false on a
    // bad grid (empty, too large, non-positive or non-ascending).
    bool setFrequencyGrid(const float* hz, int count) noexcept;

    int pointCount() const noexcept;
    float frequency(int index) const noexcept;

    void setGainDb(int index, float db) noexcept;
    float gainDb(int index) const noexcept;

  private:
    std::array<std::atomic<float>, kCapacity> frequencies_ {};
    std::array<std::atomic<float>, kCapacity> gains_ {};
    std::atomic<int> count_ { 0 };
};

} // namespace opk
