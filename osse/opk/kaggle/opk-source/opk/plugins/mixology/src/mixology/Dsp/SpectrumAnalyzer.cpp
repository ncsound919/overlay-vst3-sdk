// Ported from Mixology `Source/Dsp/SpectrumAnalyzer.cpp`. Framework glue only:
// `juce::ScopedNoDenormals` replaced by `opk::rt::ScopedNoDenormals`, and
// `juce::jmax` by `std::max`.

#include "SpectrumAnalyzer.h"

#include <cmath>
#include <algorithm>

#include <opk/rt/ScopedNoDenormals.h>

namespace mixology
{
    namespace
    {
        // 4-term Blackman-Harris window corners (minimum 92 dB sidelobes).
        constexpr double kBlackmanHarris0 = 0.35875;
        constexpr double kBlackmanHarris1 = 0.48829;
        constexpr double kBlackmanHarris2 = 0.14128;
        constexpr double kBlackmanHarris3 = 0.01168;
    }

    void radix2FftInPlace (std::vector<double>& real, std::vector<double>& imag) noexcept
    {
        const int n = static_cast<int> (real.size());
        int j = 0;
        for (int i = 0; i < n; ++i)
        {
            if (i < j)
            {
                std::swap (real[static_cast<size_t> (i)], real[static_cast<size_t> (j)]);
                std::swap (imag[static_cast<size_t> (i)], imag[static_cast<size_t> (j)]);
            }
            int m = n >> 1;
            while (m >= 1 && j >= m)
            {
                j -= m;
                m >>= 1;
            }
            j += m;
        }

        for (int size = 2; size <= n; size <<= 1)
        {
            const int half = size >> 1;
            const double angleStep = (-2.0 * 3.14159265358979323846) / size;
            for (int i = 0; i < n; i += size)
            {
                for (int k = 0; k < half; ++k)
                {
                    const double angle = k * angleStep;
                    const double cosA = std::cos (angle);
                    const double sinA = std::sin (angle);
                    const int evenIdx = i + k;
                    const int oddIdx = i + k + half;
                    const double treal = cosA * real[static_cast<size_t> (oddIdx)] - sinA * imag[static_cast<size_t> (oddIdx)];
                    const double timag = sinA * real[static_cast<size_t> (oddIdx)] + cosA * imag[static_cast<size_t> (oddIdx)];
                    real[static_cast<size_t> (oddIdx)] = real[static_cast<size_t> (evenIdx)] - treal;
                    imag[static_cast<size_t> (oddIdx)] = imag[static_cast<size_t> (evenIdx)] - timag;
                    real[static_cast<size_t> (evenIdx)] += treal;
                    imag[static_cast<size_t> (evenIdx)] += timag;
                }
            }
        }
    }

    void SpectrumAnalyzer::prepare (double sampleRate, int fftSize)
    {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : kFallbackSampleRate;
        fftSize_ = fftSize;
        window_.assign (static_cast<size_t> (fftSize_), 0.0);
        real_.assign (static_cast<size_t> (fftSize_), 0.0);
        imag_.assign (static_cast<size_t> (fftSize_), 0.0);
        bandsDb_.assign (16, -120.0f);
        reset();

        for (int i = 0; i < fftSize_; ++i)
        {
            const double d = static_cast<double> (fftSize_ - 1);
            window_[static_cast<size_t> (i)] =
                kBlackmanHarris0
                - kBlackmanHarris1 * std::cos ((2.0 * 3.14159265358979323846 * i) / d)
                + kBlackmanHarris2 * std::cos ((4.0 * 3.14159265358979323846 * i) / d)
                - kBlackmanHarris3 * std::cos ((6.0 * 3.14159265358979323846 * i) / d);
        }
    }

    void SpectrumAnalyzer::reset() noexcept
    {
        std::fill (real_.begin(), real_.end(), 0.0);
        std::fill (imag_.begin(), imag_.end(), 0.0);
        std::fill (bandsDb_.begin(), bandsDb_.end(), -120.0f);
        centroidHz_ = 0.0;
    }

    void SpectrumAnalyzer::processBlock (const float* mono, int numSamples) noexcept
    {
        const opk::rt::ScopedNoDenormals noDenormals;
        if (numSamples <= 0 || mono == nullptr || real_.empty())
            return;

        const int len = numSamples < fftSize_ ? numSamples : fftSize_;
        std::fill (real_.begin(), real_.end(), 0.0);
        std::fill (imag_.begin(), imag_.end(), 0.0);
        for (int i = 0; i < len; ++i)
            real_[static_cast<size_t> (i)] = static_cast<double> (mono[i]) * window_[static_cast<size_t> (i)];

        radix2FftInPlace (real_, imag_);

        const int half = fftSize_ >> 1;
        const double binHz = sampleRate_ / fftSize_;
        double weightedFreqSum = 0.0;
        double magSum = 0.0;

        for (int b = 1; b < half; ++b)
        {
            const double mag = std::sqrt (real_[static_cast<size_t> (b)] * real_[static_cast<size_t> (b)]
                                        + imag_[static_cast<size_t> (b)] * imag_[static_cast<size_t> (b)]);
            const double power = mag * mag;
            weightedFreqSum += b * binHz * power;
            magSum += power;
        }
        centroidHz_ = magSum > 1e-12 ? weightedFreqSum / magSum : 0.0;

        // Log-spaced display bands (16) between 40 Hz and Nyquist. Keep fHigh
        // above fLow so the log ratio is always > 1 even at pathological rates.
        const double fLow = 40.0;
        const double fHigh = std::max (fLow * 2.0, sampleRate_ * 0.5);
        const double bandRatio = std::max (1.0, fHigh / fLow);
        for (int band = 0; band < 16; ++band)
        {
            const double upperT = (band + 1) / 16.0;
            const double f0 = fLow * std::pow (bandRatio, band / 16.0);
            const double f1 = fLow * std::pow (bandRatio, upperT);
            const int b0 = std::max (1, static_cast<int> (f0 / binHz));
            const int b1 = std::min (half - 1, static_cast<int> (f1 / binHz));
            double sum = 0.0;
            int count = 0;
            for (int b = b0; b <= b1; ++b)
            {
                sum += real_[static_cast<size_t> (b)] * real_[static_cast<size_t> (b)]
                     + imag_[static_cast<size_t> (b)] * imag_[static_cast<size_t> (b)];
                ++count;
            }
            const double mean = count > 0 ? sum / count : 0.0;
            bandsDb_[static_cast<size_t> (band)] =
                static_cast<float> (20.0 * std::log10 (std::sqrt (std::max (0.0, mean)) / (half * 0.5) + 1e-12));
        }
    }
}
