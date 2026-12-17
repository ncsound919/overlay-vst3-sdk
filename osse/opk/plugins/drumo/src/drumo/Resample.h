#pragma once

// Band-limited resampling for user one-shots. Called on the message thread
// when a user bank is published for the current host sample rate, so a 96 kHz
// one-shot played at 48 kHz does not fold high frequencies back (the linear
// interpolation used for playback cannot filter). Blackman-windowed sinc
// kernel in a 256-phase table: exact DC gain, no allocation in the inner loop.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace drumo {

// Resamples mono 16-bit PCM from `srcRate` to `hostRate`. Returns the input
// unchanged when the rates already match (within 0.5 %).
inline std::vector<std::int16_t> resamplePcm(const std::vector<std::int16_t>& src, double srcRate,
                                             double hostRate) {
    if (src.empty() || !(srcRate > 0.0) || !(hostRate > 0.0)) return {};
    if (std::abs(srcRate - hostRate) <= hostRate * 0.005) return src;

    constexpr double kPi = 3.14159265358979323846;
    constexpr int kPhases = 256;
    const double ratio = hostRate / srcRate;  // output samples per input sample
    const double step = srcRate / hostRate;   // input samples per output sample
    const std::size_t inFrames = src.size();
    const std::size_t outFrames = std::max<std::size_t>(
        1, static_cast<std::size_t>(std::llround(static_cast<double>(inFrames) * ratio)));

    // Low-pass cutoff in cycles per input sample: the host Nyquist when
    // downsampling, the source Nyquist otherwise (pure interpolation).
    const double cutoff = 0.5 * std::min(1.0, ratio);
    const int half = std::clamp(
        static_cast<int>(std::ceil(12.0 / std::max(0.05, std::min(1.0, ratio)))), 8, 64);
    const int taps = 2 * half + 1;

    // Polyphase kernel table: phases x taps.
    std::vector<double> table(static_cast<std::size_t>(kPhases) * static_cast<std::size_t>(taps));
    for (int phase = 0; phase < kPhases; ++phase) {
        const double frac = static_cast<double>(phase) / static_cast<double>(kPhases);
        for (int k = -half; k <= half; ++k) {
            const double d = static_cast<double>(k) - frac;
            const double x = 2.0 * cutoff * d;
            const double sinc = std::fabs(x) < 1.0e-9 ? 1.0 : std::sin(kPi * x) / (kPi * x);
            const double u = d / static_cast<double>(half);
            const double window = std::fabs(u) >= 1.0
                                      ? 0.0
                                      : 0.42 + 0.5 * std::cos(kPi * u) + 0.08 * std::cos(2.0 * kPi * u);
            table[static_cast<std::size_t>(phase) * static_cast<std::size_t>(taps) +
                  static_cast<std::size_t>(k + half)] = 2.0 * cutoff * sinc * window;
        }
    }

    std::vector<std::int16_t> out(outFrames, 0);
    for (std::size_t i = 0; i < outFrames; ++i) {
        const double t = static_cast<double>(i) * step;
        const double baseD = std::floor(t);
        const int base = static_cast<int>(baseD);
        const double frac = t - baseD;
        const int phase = std::clamp(static_cast<int>(std::lround(frac * kPhases)), 0, kPhases - 1);
        const double* weights = &table[static_cast<std::size_t>(phase) * static_cast<std::size_t>(taps)];
        double sum = 0.0;
        double weightSum = 0.0;
        for (int k = -half; k <= half; ++k) {
            const double w = weights[static_cast<std::size_t>(k + half)];
            const int index = base + k;
            if (index >= 0 && index < static_cast<int>(inFrames)) {
                sum += w * static_cast<double>(src[static_cast<std::size_t>(index)]);
                weightSum += w;
            }
        }
        double value = weightSum > 1.0e-6 ? sum / weightSum : 0.0;
        value = std::clamp(value, -32767.0, 32767.0);
        out[i] = static_cast<std::int16_t>(std::lround(value));
    }
    return out;
}

}  // namespace drumo
