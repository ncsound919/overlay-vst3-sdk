#pragma once

#include "selfsynth/analysis/features.hpp"

#include <cstddef>
#include <span>
#include <vector>

namespace selfsynth::analysis {

/// Window length used by every analyzer. 8192 samples is 171 ms at 48 kHz:
/// needed to separate semitones down to ~100 Hz when folding chroma (2048
/// samples puts a bass note's window leakage in the neighbouring pitch class).
inline constexpr std::size_t spectrum_size = 8192;

/// Radix-2 FFT backed by chowdsp_fft (PFFFT). Deterministic per machine and
/// allocation-free after construction; the setup is shared safely across threads.
class Fft {
  public:
    explicit Fft(std::size_t size = spectrum_size);
    ~Fft();

    Fft(const Fft &) = delete;
    auto operator=(const Fft &) -> Fft & = delete;
    Fft(Fft &&) = delete;
    auto operator=(Fft &&) -> Fft & = delete;

    void forward(std::span<double> real, std::span<double> imag) const noexcept;

    [[nodiscard]] auto size() const noexcept -> std::size_t { return size_; }

  private:
    std::size_t size_{0};
    void *setup_{nullptr};
    mutable std::vector<float> io_{};
};

/// One-sided magnitude spectrum of a Hann-windowed frame.
struct Spectrum {
    std::vector<double> magnitude{};
    double sample_rate{48000.0};

    [[nodiscard]] auto bin_hz(std::size_t bin) const noexcept -> double;
};

[[nodiscard]] auto compute_spectrum(std::span<const float> samples, double sample_rate) -> Spectrum;

/// Pitch-class energy folded from 55 Hz to 5 kHz.
[[nodiscard]] auto chroma_from_spectrum(const Spectrum &spectrum) -> ChromaVector;

/// Scales a chroma vector so its values sum to one (all zero stays zero).
[[nodiscard]] auto normalise_chroma(const ChromaVector &chroma) -> ChromaVector;

[[nodiscard]] auto spectral_centroid(const Spectrum &spectrum) noexcept -> double;
[[nodiscard]] auto spectral_rolloff(const Spectrum &spectrum, double fraction) noexcept -> double;
[[nodiscard]] auto spectral_flatness(const Spectrum &spectrum) noexcept -> double;

/// Fraction of total spectral energy in [low_hz, high_hz).
[[nodiscard]] auto band_fraction(const Spectrum &spectrum, double low_hz,
                                 double high_hz) noexcept -> double;

} // namespace selfsynth::analysis
