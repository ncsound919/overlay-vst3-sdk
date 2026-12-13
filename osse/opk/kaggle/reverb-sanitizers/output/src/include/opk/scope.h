#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace opk {

// Stereo waveform ring: one writer (audio thread), one reader (UI thread).
// A frame may tear at the write edge; a visualiser does not care, and the
// audio thread never blocks.
class Scope {
  public:
    static constexpr int kCapacity = 1024;

    void clear() noexcept;

    // Audio thread: wait-free.
    void write(float left, float right) noexcept;

    // UI thread: copies the newest maxFrames as interleaved L,R. Returns the
    // number of frames copied.
    int read(float* interleaved, int maxFrames) const noexcept;

  private:
    std::array<std::atomic<float>, kCapacity> left_ {};
    std::array<std::atomic<float>, kCapacity> right_ {};
    std::atomic<std::uint32_t> writeIndex_ { 0 };
};

} // namespace opk
