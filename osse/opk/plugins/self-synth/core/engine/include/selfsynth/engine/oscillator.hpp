#pragma once

#include "selfsynth/engine/types.hpp"

namespace selfsynth::engine {

enum class Waveform : std::uint8_t {
    sine = 0,
    saw,
    square,
    triangle,
    pulse,
};

/// Band-limited oscillator. Saw and square use PolyBLEP; pulse uses the same
/// correction with a variable width. FM callers use the phase-offset overload.
class Oscillator {
  public:
    void prepare(double sample_rate) noexcept;
    void reset(double phase = 0.0) noexcept;

    void set_frequency(double hz) noexcept;
    void set_waveform(Waveform waveform) noexcept { waveform_ = waveform; }
    void set_pulse_width(double width) noexcept;

    [[nodiscard]] auto frequency() const noexcept -> double { return frequency_; }
    [[nodiscard]] auto phase() const noexcept -> double { return phase_; }

    [[nodiscard]] auto next() noexcept -> Sample { return next(0.0); }
    [[nodiscard]] auto next(double phase_offset) noexcept -> Sample;

  private:
    [[nodiscard]] static auto poly_blep(double t, double dt) noexcept -> double;

    double sample_rate_{default_sample_rate};
    double frequency_{concert_a_hz};
    double increment_{concert_a_hz / default_sample_rate};
    double phase_{0.0};
    double pulse_width_{0.5};
    Waveform waveform_{Waveform::sine};
};

} // namespace selfsynth::engine
