#include "SampleAnalysis.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "WavFile.h"
#include "signalsmith-linear/fft.h"

namespace romp {
namespace {
constexpr double kPi = 3.14159265358979323846;

int nextPowerOfTwo(int n) {
    int p = 1;
    while (p < n) p <<= 1;
    return p;
}
} // namespace

int detectRootNote(const AudioBuffer& buffer, double sampleRate) {
    if (buffer.getNumSamples() < 512 || sampleRate < 8000.0) return -1;

    const int total = buffer.getNumSamples();
    const int channels = std::max(1, buffer.getNumChannels());

    // Skip the attack; decay/sustain is where the pitch is stable.
    const int skip = std::min(total / 5, static_cast<int>(0.05 * sampleRate));
    int fftSize = nextPowerOfTwo(std::min(32768, total));
    while (fftSize > total && fftSize > 2048) fftSize >>= 1;
    if (fftSize < 2048) return -1;

    const int start = std::max(0, std::min(total - fftSize, skip));

    std::vector<float> real(static_cast<std::size_t>(fftSize), 0.0f);
    std::vector<float> imag(static_cast<std::size_t>(fftSize), 0.0f);
    std::vector<float> outR(static_cast<std::size_t>(fftSize), 0.0f);
    std::vector<float> outI(static_cast<std::size_t>(fftSize), 0.0f);

    double mean = 0.0;
    for (int i = 0; i < fftSize; ++i) {
        double s = 0.0;
        for (int ch = 0; ch < channels; ++ch) s += buffer.getSample(ch, start + i);
        mean += s / channels;
    }
    mean /= static_cast<double>(fftSize);

    for (int i = 0; i < fftSize; ++i) {
        double s = 0.0;
        for (int ch = 0; ch < channels; ++ch) s += buffer.getSample(ch, start + i);
        s = s / channels - mean;
        const double w =
            0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) /
                                static_cast<double>(fftSize - 1));
        real[static_cast<std::size_t>(i)] = static_cast<float>(s * w);
    }

    signalsmith::linear::Pow2FFT<float> fft(static_cast<std::size_t>(fftSize));
    fft.fft(real.data(), imag.data(), outR.data(), outI.data());

    auto magnitude = [&](int bin) -> double {
        if (bin < 0 || bin >= fftSize) return 0.0;
        const double re = static_cast<double>(outR[static_cast<std::size_t>(bin)]);
        const double im = static_cast<double>(outI[static_cast<std::size_t>(bin)]);
        return std::sqrt(re * re + im * im);
    };

    const int half = fftSize / 2;
    const double binHz = sampleRate / static_cast<double>(fftSize);
    const int loBin = std::max(1, static_cast<int>(std::floor(25.0 / binHz)));
    const int hiBin = std::min(half - 1, static_cast<int>(std::ceil(2500.0 / binHz)));
    if (hiBin <= loBin + 2) return -1;

    // Strongest spectral peak, then walk down to a subharmonic when the
    // fundamental is present but weaker than its 2nd/3rd harmonic. This
    // works for a pure sine (no harmonics) and for harmonic instruments.
    double bestMag = 0.0;
    int bestBin = loBin;
    for (int b = loBin; b <= hiBin; ++b) {
        const double m = magnitude(b);
        if (m > bestMag) {
            bestMag = m;
            bestBin = b;
        }
    }
    if (bestMag <= 0.0) return -1;

    auto magnitudeNear = [&](int bin) {
        double m = 0.0;
        for (int b = std::max(loBin, bin - 1); b <= std::min(hiBin, bin + 1); ++b) {
            m = std::max(m, magnitude(b));
        }
        return m;
    };

    for (int div = 2; div <= 4; ++div) {
        const int cand = bestBin / div;
        if (cand < loBin) break;
        const double m = magnitudeNear(cand);
        if (m > bestMag * 0.22) {
            bestBin = cand;
            bestMag = m;
            break;
        }
    }

    double bandSum = 0.0;
    for (int b = loBin; b <= hiBin; ++b) bandSum += magnitude(b);
    const double bandMean = bandSum / static_cast<double>(hiBin - loBin + 1);

    // Reject flat/noisy material: a note puts far more energy in one bin than
    // the average of the band.
    if (bestMag < bandMean * 3.0) return -1;

    // Parabolic interpolation around the peak.
    double offset = 0.0;
    if (bestBin > 1 && bestBin < half - 1) {
        const double y0 = magnitude(bestBin - 1);
        const double y1 = magnitude(bestBin);
        const double y2 = magnitude(bestBin + 1);
        const double denom = y0 - 2.0 * y1 + y2;
        if (std::abs(denom) > 1.0e-12) offset = 0.5 * (y0 - y2) / denom;
    }

    const double f0 = (static_cast<double>(bestBin) + offset) * binHz;
    if (f0 < 20.0 || f0 > 4000.0) return -1;

    return std::clamp(static_cast<int>(std::lround(69.0 + 12.0 * std::log2(f0 / 440.0))), 0, 127);
}

int detectRootNoteFromFile(const std::string& path, int maxSamples) {
    LoadedAudio loaded = loadAudioFile(path);
    if (!loaded.ok()) return -1;

    const int frames = std::min(loaded.buffer.getNumSamples(), maxSamples);
    AudioBuffer window(loaded.buffer.getNumChannels(), frames);
    for (int ch = 0; ch < loaded.buffer.getNumChannels(); ++ch) {
        window.copyFrom(ch, 0, loaded.buffer, ch, 0, frames);
    }
    return detectRootNote(window, loaded.sampleRate > 0.0 ? loaded.sampleRate : 44100.0);
}

} // namespace romp
