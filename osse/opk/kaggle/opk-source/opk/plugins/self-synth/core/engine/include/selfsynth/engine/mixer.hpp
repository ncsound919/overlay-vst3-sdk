#pragma once

#include "selfsynth/engine/part.hpp"
#include "selfsynth/engine/types.hpp"

#include <array>
#include <atomic>

namespace selfsynth::engine {

/// A single mixer channel's user-facing state.
struct PartMixSnapshot {
    double gain{0.8};
    double pan{0.0};
    bool muted{false};
    bool solo{false};
    /// Feed into the master delay bus, 0..1. Sends are board state, not patch
    /// state: a patch sets balance, the player sets space.
    double delay_send{0.0};
};

/// Owns the mixer state the UI edits. Every field is atomic and every setter is
/// callable from a non-audio thread: the audio thread only ever reads snapshots,
/// so a fader drag can never block a render.
class Mixer {
  public:
    Mixer() noexcept { reset(); }

    void reset() noexcept;

    void set_gain(PartId part, double gain) noexcept;
    void set_pan(PartId part, double pan) noexcept;
    void set_muted(PartId part, bool muted) noexcept;
    void set_solo(PartId part, bool solo) noexcept;
    void set_delay_send(PartId part, double send) noexcept;

    [[nodiscard]] auto channel(PartId part) const noexcept -> PartMixSnapshot;
    [[nodiscard]] auto any_solo() const noexcept -> bool;

    /// Post-fader block peak, written by the audio thread.
    void store_peak(PartId part, float peak) noexcept;
    [[nodiscard]] auto peak(PartId part) const noexcept -> float;

    /// Post-fader block RMS, written by the audio thread beside the peak.
    void store_rms(PartId part, float rms) noexcept;
    [[nodiscard]] auto rms(PartId part) const noexcept -> float;

    void store_master_peak(float peak) noexcept;
    [[nodiscard]] auto master_peak() const noexcept -> float;

    void store_master_rms(float rms) noexcept;
    [[nodiscard]] auto master_rms() const noexcept -> float;

  private:
    [[nodiscard]] static constexpr auto index_of(PartId part) noexcept -> int {
        return static_cast<int>(part);
    }

    std::array<std::atomic<double>, part_count> gain_{};
    std::array<std::atomic<double>, part_count> pan_{};
    std::array<std::atomic<bool>, part_count> muted_{};
    std::array<std::atomic<bool>, part_count> solo_{};
    std::array<std::atomic<double>, part_count> delay_send_{};
    std::array<std::atomic<float>, part_count> peak_{};
    std::array<std::atomic<float>, part_count> rms_{};
    std::atomic<float> master_peak_{0.0F};
    std::atomic<float> master_rms_{0.0F};
};

} // namespace selfsynth::engine
