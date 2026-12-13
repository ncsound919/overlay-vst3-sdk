#pragma once

#include "selfsynth/engine/types.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace selfsynth::engine {

/// Fixed-size one-shot PCM audio buffer.
struct OneShotBuffer {
    static constexpr std::size_t max_samples = 262144; // ~5.9s @ 44.1kHz

    std::array<float, max_samples> samples{};
    std::atomic<std::size_t> count{0};
    double root_midi{36.0}; // Default root: C2 (bass pitch)
};

/// Global/default one-shot buffer shared across voices.
[[nodiscard]] auto default_oneshot_buffer() noexcept -> OneShotBuffer &;

/// Polyphonic one-shot sample player voice unit.
///
/// Storage is non-allocating. It references a `OneShotBuffer` (by default the shared
/// engine one-shot buffer), maintaining per-voice playback position and pitch-shifting.
class SamplePlayer {
  public:
    void prepare(double sample_rate) noexcept;

    void set_buffer(const OneShotBuffer *buffer) noexcept { buffer_ = buffer; }

    /// Off-thread convenience to load PCM into the assigned or default buffer.
    void load(const float *data, std::size_t count, double root_midi = 36.0) noexcept;

    [[nodiscard]] auto ready() const noexcept -> bool;

    void note_on(double midi, float velocity) noexcept;
    void note_off() noexcept {} // one-shot plays through
    void kill() noexcept;

    [[nodiscard]] auto active() const noexcept -> bool { return active_; }

    /// Next mono sample with linear interpolation pitch shift.
    [[nodiscard]] auto next() noexcept -> Sample;

    /// Accumulates rendered audio into caller's buffers.
    void render_add(Sample *left, Sample *right, int frames) noexcept;

  private:
    double sample_rate_{default_sample_rate};
    double root_midi_{36.0};
    double position_{0.0};
    double increment_{1.0};
    float velocity_{1.0F};
    bool active_{false};

    const OneShotBuffer *buffer_{nullptr};
};

} // namespace selfsynth::engine
