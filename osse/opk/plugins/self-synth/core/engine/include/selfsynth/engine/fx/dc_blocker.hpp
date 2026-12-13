#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace selfsynth::engine::fx {

/// One-pole high-pass at 1 Hz on the finished stereo mix.
///
/// Asymmetric drive and oscillator shapes can leave a constant offset on the
/// master bus. It eats headroom and becomes an audible thump when a host starts
/// or stops playback, so the engine removes it after the master strip and gain.
/// The corner is deliberately below the musical bass range; the filter is
/// allocation-free and safe to call from the audio thread once prepared.
class DcBlocker {
  public:
    static constexpr double cutoff_hz = 1.0;

    void prepare(double sample_rate) noexcept {
        sample_rate = std::max(1.0, sample_rate);
        coefficient_ = std::exp(-2.0 * 3.14159265358979323846 * cutoff_hz / sample_rate);
        reset();
    }

    void reset() noexcept {
        previous_input_.fill(0.0);
        previous_output_.fill(0.0);
    }

    void process(double &left, double &right) noexcept {
        left = process_channel(0, left);
        right = process_channel(1, right);
    }

  private:
    auto process_channel(std::size_t channel, double input) noexcept -> double {
        const auto output =
            input - previous_input_[channel] + coefficient_ * previous_output_[channel];
        previous_input_[channel] = input;
        previous_output_[channel] = output;
        return output;
    }

    double coefficient_{0.0};
    std::array<double, 2> previous_input_{};
    std::array<double, 2> previous_output_{};
};

} // namespace selfsynth::engine::fx
