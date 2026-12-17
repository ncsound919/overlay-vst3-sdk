#pragma once

#include "selfsynth/engine/types.hpp"

#include <array>

namespace selfsynth::engine {

/// Stereo ensemble/chorus with two phase-offset modulated taps. Fixed storage,
/// no allocation in `process`. The dry signal is kept per channel so panning
/// survives; only the wet taps are decorrelated.
class Chorus {
  public:
    void prepare(double sample_rate) noexcept;
    void reset() noexcept;

    void set_rate(double hz) noexcept;
    void set_depth(double milliseconds) noexcept;
    void set_mix(double mix) noexcept;
    void set_feedback(double feedback) noexcept;

    /// Mono-in convenience overload (both channels receive `input`).
    void process(Sample input, Sample &out_left, Sample &out_right) noexcept;

    /// Stereo-in: dry is preserved per channel, wet taps come from the mid.
    void process_stereo(Sample in_left, Sample in_right, Sample &out_left,
                        Sample &out_right) noexcept;

  private:
    static constexpr int max_delay_samples = 4096;

    [[nodiscard]] auto read(double delay_samples) const noexcept -> Sample;

    std::array<Sample, max_delay_samples> buffer_{};
    int write_index_{0};
    double sample_rate_{default_sample_rate};
    double phase_{0.0};
    double rate_hz_{0.35};
    double depth_samples_{0.0};
    double mix_{0.35};
    double feedback_{0.15};
    double base_delay_samples_{0.0};
    Sample last_left_{0.0F};
    Sample last_right_{0.0F};
};

} // namespace selfsynth::engine
