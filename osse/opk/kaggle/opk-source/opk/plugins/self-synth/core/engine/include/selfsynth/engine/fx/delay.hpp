#pragma once

#include <cstddef>
#include <vector>

namespace selfsynth::engine::fx {

struct DelayParams {
    double time_ms{320.0};
    double feedback{0.32};
    /// Return level of the wet signal, 0..1. The send amount lives on the mixer.
    double mix{0.22};
    double tone_hz{4500.0};
    double ping_pong{0.0};
    bool enabled{false};

    friend auto operator==(const DelayParams &, const DelayParams &) noexcept -> bool = default;
};

/// Stereo delay with a damped feedback path and an optional ping-pong cross.
///
/// Ported from the VoxStudio channel strip (`rvm::fx::Delay`). The damping filter
/// sits inside the loop, not on the output: a repeat that is darker than the one
/// before it is what makes a delay sit behind a mix instead of beside it.
///
/// `prepare` allocates (call it off the audio thread); `process_send` does not.
class Delay {
  public:
    void prepare(double sample_rate);
    void reset() noexcept;

    void set_params(const DelayParams &params) noexcept;

    /// Reads the wet signal only; the caller owns the dry path and the amount.
    void process_send(double in_left, double in_right, double &wet_left,
                      double &wet_right) noexcept;

    [[nodiscard]] auto params() const noexcept -> DelayParams { return params_; }

    static constexpr double max_time_ms = 2000.0;

  private:
    std::vector<double> left_{};
    std::vector<double> right_{};
    std::size_t write_index_{0};
    double damping_left_{0.0};
    double damping_right_{0.0};
    double damping_coefficient_{0.5};
    double sample_rate_{48000.0};
    DelayParams params_{};
};

} // namespace selfsynth::engine::fx
