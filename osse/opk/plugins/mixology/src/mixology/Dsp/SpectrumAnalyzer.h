#pragma once

// Ported from Mixology `Source/Dsp/SpectrumAnalyzer.h` (JUCE-free).

#include <vector>

#include "DspUtil.h"

namespace mixology
{
    /// In-place radix-2 Cooley-Tukey FFT (matches the TS reference; no external library).
    void radix2FftInPlace (std::vector<double>& real, std::vector<double>& imag) noexcept;

    /// Blackman-Harris windowed spectral analyzer producing a power-weighted spectral
    /// centroid and a set of display band levels. Buffers are allocated in prepare().
    class SpectrumAnalyzer
    {
    public:
        void prepare (double sampleRate, int fftSize = kDefaultFftSize);
        void reset() noexcept;

        /// Feed mono samples. Real-time safe (no allocation).
        void processBlock (const float* mono, int numSamples) noexcept;

        double centroidHz() const noexcept { return centroidHz_; }
        const std::vector<float>& bandsDb() const noexcept { return bandsDb_; }

    private:
        static constexpr int kDefaultFftSize = 4096;
        int fftSize_ { kDefaultFftSize };
        double sampleRate_ { kFallbackSampleRate }; // overwritten by prepare()
        std::vector<double> window_;
        std::vector<double> real_, imag_;
        std::vector<float> bandsDb_;
        double centroidHz_ { 0.0 };
    };
}
