#pragma once

#include "selfsynth/engine/types.hpp"

#include <array>

namespace selfsynth::engine {

/// Stereo plate/room reverb: parallel damped combs into two allpasses per
/// channel. Every feedback path is a single comb whose loop gain is the feedback
/// coefficient (< 1), so the tail can only decay — no resonance can run away.
///
/// Fixed storage, no allocation, no randomness: the same input always produces
/// the same tail.
class Reverb {
  public:
    void prepare(double sample_rate) noexcept;
    void reset() noexcept;

    /// 0.3 small room .. 1.0 large hall.
    void set_size(double size) noexcept;
    /// 0 bright .. 1 heavily damped.
    void set_damping(double damping) noexcept;

    /// Writes only the wet signal; the caller owns the dry path and the amount.
    void process_send(Sample in_left, Sample in_right, Sample &wet_left,
                      Sample &wet_right) noexcept;

  private:
    static constexpr int comb_count = 4;
    static constexpr int allpass_count = 2;
    static constexpr int max_line_samples = 4096;

    struct CombLine {
        std::array<Sample, max_line_samples> buffer{};
        int index{0};
        int length{1};
        double damp_state{0.0};

        [[nodiscard]] auto process(Sample input, double feedback,
                                   double damping) noexcept -> Sample;
    };

    struct AllpassLine {
        std::array<Sample, max_line_samples> buffer{};
        int index{0};
        int length{1};

        [[nodiscard]] auto process(Sample input, double gain) noexcept -> Sample;
    };

    void update_lengths() noexcept;
    [[nodiscard]] static auto process_channel(std::array<CombLine, comb_count> &combs,
                                              std::array<AllpassLine, allpass_count> &allpasses,
                                              Sample input, double feedback,
                                              double damping) noexcept -> Sample;

    std::array<CombLine, comb_count> combs_left_{};
    std::array<CombLine, comb_count> combs_right_{};
    std::array<AllpassLine, allpass_count> allpass_left_{};
    std::array<AllpassLine, allpass_count> allpass_right_{};

    double sample_rate_{default_sample_rate};
    double size_{0.6};
    double damping_{0.35};
    double feedback_{0.80};
    double damp_coefficient_{0.4};
};

} // namespace selfsynth::engine
