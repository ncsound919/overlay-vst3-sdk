#include "selfsynth/analysis/spectrum.hpp"

#include <chowdsp_fft.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

namespace selfsynth::analysis {
namespace {

constexpr double minimum_chroma_hz = 55.0;
constexpr double maximum_chroma_hz = 5000.0;

} // namespace

Fft::Fft(std::size_t size) : size_(size < 2 ? 2 : size), io_(size_ * 2U, 0.0F) {
    // Null when PFFFT cannot build this size; forward() then leaves input
    // untouched, matching the old short-span early return.
    setup_ = chowdsp::fft::fft_new_setup(static_cast<int>(size_), chowdsp::fft::FFT_COMPLEX,
                                         /*use_avx_if_available=*/true);
}

Fft::~Fft() {
    if (setup_ != nullptr) {
        chowdsp::fft::fft_destroy_setup(setup_);
    }
}

void Fft::forward(std::span<double> real, std::span<double> imag) const noexcept {
    if (real.size() < size_ || imag.size() < size_ || io_.size() < size_ * 2U ||
        setup_ == nullptr) {
        return;
    }

    for (std::size_t index = 0; index < size_; ++index) {
        io_[index * 2U] = static_cast<float>(real[index]);
        io_[index * 2U + 1U] = static_cast<float>(imag[index]);
    }
    // PFFFT forward is unscaled like the transform this replaced, and input
    // may alias output. Null work area selects the stack path (N < 16384).
    chowdsp::fft::fft_transform(setup_, io_.data(), io_.data(), /*work=*/nullptr,
                                chowdsp::fft::FFT_FORWARD);
    for (std::size_t index = 0; index < size_; ++index) {
        real[index] = static_cast<double>(io_[index * 2U]);
        imag[index] = static_cast<double>(io_[index * 2U + 1U]);
    }
}

auto Spectrum::bin_hz(std::size_t bin) const noexcept -> double {
    const auto window = static_cast<double>(magnitude.empty() ? 2U : (magnitude.size() - 1U) * 2U);
    return static_cast<double>(bin) * sample_rate / std::max(window, 2.0);
}

auto compute_spectrum(std::span<const float> samples, double sample_rate) -> Spectrum {
    Spectrum spectrum;
    spectrum.sample_rate = sample_rate;
    spectrum.magnitude.assign(spectrum_size / 2U + 1U, 0.0);

    if (samples.empty() || !(sample_rate > 0.0)) {
        return spectrum;
    }

    std::vector<double> real(spectrum_size, 0.0);
    std::vector<double> imag(spectrum_size, 0.0);

    const auto window = std::min(spectrum_size, samples.size());
    const auto start = samples.size() > spectrum_size ? (samples.size() - spectrum_size) / 2U : 0U;
    const auto denominator = static_cast<double>(std::max<std::size_t>(1, window - 1U));
    for (std::size_t index = 0; index < window; ++index) {
        const auto phase = 2.0 * std::numbers::pi * static_cast<double>(index) / (denominator + 1e-12);
        const auto hann = 0.5 * (1.0 - std::cos(phase));
        real[index] = static_cast<double>(samples[start + index]) * hann;
    }

    const Fft fft{spectrum_size};
    fft.forward(real, imag);

    const auto scale = 2.0 / static_cast<double>(spectrum_size);
    for (std::size_t bin = 0; bin < spectrum.magnitude.size(); ++bin) {
        spectrum.magnitude[bin] = scale * std::sqrt(real[bin] * real[bin] + imag[bin] * imag[bin]);
    }
    return spectrum;
}

auto chroma_from_spectrum(const Spectrum &spectrum) -> ChromaVector {
    ChromaVector chroma{};
    if (spectrum.magnitude.size() < 3U) {
        return chroma;
    }

    double peak = 0.0;
    for (std::size_t bin = 1; bin < spectrum.magnitude.size(); ++bin) {
        const auto frequency = spectrum.bin_hz(bin);
        if (frequency >= minimum_chroma_hz && frequency <= maximum_chroma_hz) {
            peak = std::max(peak, spectrum.magnitude[bin]);
        }
    }
    if (!(peak > 0.0)) {
        return chroma;
    }

    // Only local maxima, with parabolic interpolation of the peak position.
    // Folding every bin would let a low note's window leakage land in the
    // neighbouring pitch class and win the key estimate.
    const auto spacing = spectrum.bin_hz(1) - spectrum.bin_hz(0);
    for (std::size_t bin = 2; bin + 1U < spectrum.magnitude.size(); ++bin) {
        const auto centre = spectrum.magnitude[bin];
        if (centre < peak * 0.01 || centre <= spectrum.magnitude[bin - 1U] ||
            centre < spectrum.magnitude[bin + 1U]) {
            continue;
        }

        const auto left = spectrum.magnitude[bin - 1U];
        const auto right = spectrum.magnitude[bin + 1U];
        const auto denominator = left - 2.0 * centre + right;
        const auto offset = denominator != 0.0 ? 0.5 * (left - right) / denominator : 0.0;
        const auto frequency = spectrum.bin_hz(bin) + offset * spacing;
        if (frequency < minimum_chroma_hz || frequency > maximum_chroma_hz) {
            continue;
        }

        const auto midi = 69.0 + 12.0 * std::log2(frequency / 440.0);
        const auto pitch_class = ((static_cast<int>(std::llround(midi)) % 12) + 12) % 12;
        chroma[static_cast<std::size_t>(pitch_class)] += centre * centre;
    }
    return chroma;
}

auto normalise_chroma(const ChromaVector &chroma) -> ChromaVector {
    const auto total = std::accumulate(chroma.begin(), chroma.end(), 0.0);
    if (!(total > 0.0)) {
        return ChromaVector{};
    }
    ChromaVector out{};
    for (std::size_t index = 0; index < out.size(); ++index) {
        out[index] = chroma[index] / total;
    }
    return out;
}

auto spectral_centroid(const Spectrum &spectrum) noexcept -> double {
    double weighted = 0.0;
    double total = 0.0;
    for (std::size_t bin = 1; bin < spectrum.magnitude.size(); ++bin) {
        const auto magnitude = spectrum.magnitude[bin];
        weighted += spectrum.bin_hz(bin) * magnitude;
        total += magnitude;
    }
    return total > 0.0 ? weighted / total : 0.0;
}

auto spectral_rolloff(const Spectrum &spectrum, double fraction) noexcept -> double {
    double total = 0.0;
    for (std::size_t bin = 1; bin < spectrum.magnitude.size(); ++bin) {
        total += spectrum.magnitude[bin] * spectrum.magnitude[bin];
    }
    if (!(total > 0.0)) {
        return 0.0;
    }

    const auto target = std::clamp(fraction, 0.0, 1.0) * total;
    double cumulative = 0.0;
    for (std::size_t bin = 1; bin < spectrum.magnitude.size(); ++bin) {
        cumulative += spectrum.magnitude[bin] * spectrum.magnitude[bin];
        if (cumulative >= target) {
            return spectrum.bin_hz(bin);
        }
    }
    return spectrum.bin_hz(spectrum.magnitude.size() - 1U);
}

auto spectral_flatness(const Spectrum &spectrum) noexcept -> double {
    double log_sum = 0.0;
    double linear_sum = 0.0;
    std::size_t count = 0;
    for (std::size_t bin = 1; bin < spectrum.magnitude.size(); ++bin) {
        const auto magnitude = spectrum.magnitude[bin];
        if (magnitude > 0.0) {
            log_sum += std::log(magnitude);
        }
        linear_sum += magnitude;
        ++count;
    }
    if (count == 0 || !(linear_sum > 0.0)) {
        return 0.0;
    }
    const auto geometric = std::exp(log_sum / static_cast<double>(count));
    const auto arithmetic = linear_sum / static_cast<double>(count);
    return arithmetic > 0.0 ? unit(geometric / arithmetic) : 0.0;
}

auto band_fraction(const Spectrum &spectrum, double low_hz, double high_hz) noexcept -> double {
    double band = 0.0;
    double total = 0.0;
    for (std::size_t bin = 1; bin < spectrum.magnitude.size(); ++bin) {
        const auto frequency = spectrum.bin_hz(bin);
        const auto power = spectrum.magnitude[bin] * spectrum.magnitude[bin];
        total += power;
        if (frequency >= low_hz && frequency < high_hz) {
            band += power;
        }
    }
    return total > 0.0 ? unit(band / total) : 0.0;
}

} // namespace selfsynth::analysis
