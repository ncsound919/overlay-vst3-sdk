#include "selfsynth/engine/analysis.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine {
namespace {

constexpr double low_hz = 40.0;
constexpr double high_hz = 16000.0;
constexpr double two_pi = 6.28318530717958647692;

/// dB range the visualiser maps onto 0..1. -78 dB is the noise floor of a quiet
/// mix, -12 dB is a healthy peak band.
constexpr double floor_db = -78.0;
constexpr double ceiling_db = -12.0;

} // namespace

auto band_frequency(int band, int bands) noexcept -> double {
    const auto count = std::max(1, bands);
    const auto t = static_cast<double>(std::clamp(band, 0, count - 1)) /
                   static_cast<double>(std::max(1, count - 1));
    return low_hz * std::pow(high_hz / low_hz, t);
}

auto spectrum_power(std::span<const float> samples, double frequency,
                    double sample_rate) noexcept -> double {
    if (samples.empty() || sample_rate <= 0.0) {
        return 0.0;
    }
    const auto omega = two_pi * frequency / sample_rate;
    const auto coefficient = 2.0 * std::cos(omega);
    double s0 = 0.0;
    double s1 = 0.0;
    double s2 = 0.0;
    for (const auto value : samples) {
        s0 = static_cast<double>(value) + coefficient * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    const auto power = s1 * s1 + s2 * s2 - coefficient * s1 * s2;
    return std::max(0.0, power) / static_cast<double>(samples.size());
}

void analyse_spectrum(std::span<const float> samples, double sample_rate,
                      SpectrumFrame &frame) noexcept {
    if (samples.empty()) {
        frame = SpectrumFrame{};
        return;
    }

    // Hann window: no leakage skirts on the display, and an honest RMS reading
    // from the unwindowed signal.
    std::array<float, analysis_window> window{};
    const auto count = std::min<std::size_t>(samples.size(), window.size());
    const auto denominator = static_cast<double>(std::max<std::size_t>(1, count - 1));

    double energy = 0.0;
    double peak = 0.0;
    for (std::size_t index = 0; index < count; ++index) {
        const auto value = samples[index];
        energy += static_cast<double>(value) * value;
        peak = std::max(peak, std::abs(static_cast<double>(value)));
        const auto taper = 0.5 - 0.5 * std::cos(two_pi * static_cast<double>(index) / (denominator + 1e-12));
        window[index] = static_cast<float>(static_cast<double>(value) * taper);
    }
    frame.rms = static_cast<float>(std::sqrt(energy / static_cast<double>(count)));
    frame.peak = static_cast<float>(std::min(1.0, peak));

    // Waveform: peak-preserving decimation so transients stay visible.
    const auto bucket = std::max<std::size_t>(1, count / spectrum_wave_points);
    for (int point = 0; point < spectrum_wave_points; ++point) {
        const auto start = static_cast<std::size_t>(point) * bucket;
        const auto end = std::min(count, start + bucket);
        double loudest = 0.0;
        double signed_value = 0.0;
        for (auto index = start; index < end; ++index) {
            const auto magnitude = std::abs(static_cast<double>(samples[index]));
            if (magnitude > loudest) {
                loudest = magnitude;
                signed_value = static_cast<double>(samples[index]);
            }
        }
        frame.wave[static_cast<std::size_t>(point)] =
            static_cast<float>(std::clamp(signed_value, -1.0, 1.0));
    }
    frame.wave[0] = 0.0F;
    frame.wave[static_cast<std::size_t>(spectrum_wave_points - 1)] = 0.0F;

    const auto span = std::span<const float>(window.data(), count);
    for (int band = 0; band < spectrum_bands; ++band) {
        const auto centre = band_frequency(band, spectrum_bands);
        if (centre >= sample_rate * 0.45) {
            frame.bands[static_cast<std::size_t>(band)] = 0.0F;
            continue;
        }
        const auto next = band_frequency(band + 1, spectrum_bands);
        // Three probes per band: wide bands need more than one tone to look
        // alive, narrow low bands must stay pinned to their centre.
        const auto spread = std::clamp((next - centre) / centre, 0.0, 0.35);
        double power = spectrum_power(span, centre, sample_rate);
        power += spectrum_power(span, centre * (1.0 - spread * 0.5), sample_rate);
        power += spectrum_power(span, centre * (1.0 + spread * 0.5), sample_rate);
        power /= 3.0;

        const auto db = 10.0 * std::log10(power + 1.0e-12);
        const auto normalised = (db - floor_db) / (ceiling_db - floor_db);
        frame.bands[static_cast<std::size_t>(band)] =
            static_cast<float>(std::clamp(normalised, 0.0, 1.0));
    }
}

} // namespace selfsynth::engine
