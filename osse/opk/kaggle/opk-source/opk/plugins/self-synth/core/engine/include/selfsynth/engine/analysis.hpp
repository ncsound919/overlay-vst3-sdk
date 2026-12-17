#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace selfsynth::engine {

inline constexpr int analysis_window = 1024;
inline constexpr int spectrum_bands = 32;
inline constexpr int spectrum_wave_points = 256;

/// Everything the visualiser needs for one frame. Plain data, normalised to
/// 0..1 so the UI never has to know about dB or sample rates.
struct SpectrumFrame {
    std::array<float, spectrum_bands> bands{};
    std::array<float, spectrum_wave_points> wave{};
    float rms{0.0F};
    float peak{0.0F};
    std::uint64_t frame{0};
};

/// Centre frequency of `band` in a log-spaced analysis bank.
[[nodiscard]] auto band_frequency(int band, int bands) noexcept -> double;

/// Power at one frequency (Goertzel estimator). Named distinctly from the test
/// helper so both can be pulled into scope without ambiguity.
[[nodiscard]] auto spectrum_power(std::span<const float> samples, double frequency,
                                  double sample_rate) noexcept -> double;

/// Fills `frame` from a mono window of at least `analysis_window` samples.
void analyse_spectrum(std::span<const float> samples, double sample_rate,
                      SpectrumFrame &frame) noexcept;

} // namespace selfsynth::engine
