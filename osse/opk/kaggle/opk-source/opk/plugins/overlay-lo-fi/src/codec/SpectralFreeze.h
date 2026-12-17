#pragma once

// True STFT spectral freeze: analysis -> capture magnitudes/phases -> hold the
// spectrum -> resynthesise with phase advance. JUCE-free rewrite of the
// original juce::dsp::FFT version using the plugin's own radix-2 FFT.
// Real-time safe after prepare(): no allocations in processSample().

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "../dsp/Fft.h"

namespace overlay::retrocolor::dsp {

class SpectralFreeze {
  public:
    void prepare(double sampleRate, int maxBlockSize) {
        (void)maxBlockSize;
        sr = sampleRate > 0.0 ? sampleRate : 44100.0;

        fftOrder = 11;
        fftSize = 1 << fftOrder; // 2048
        hopSize = fftSize / 4;   // 512
        overlap = fftSize - hopSize;

        fft.prepare(fftSize);
        window.resize(static_cast<std::size_t>(fftSize));
        for (int i = 0; i < fftSize; ++i) {
            const double phase = 2.0 * 3.14159265358979323846 * static_cast<double>(i) /
                                 static_cast<double>(fftSize);
            window[static_cast<std::size_t>(i)] =
                static_cast<float>(0.5 - 0.5 * std::cos(phase));
        }

        const std::size_t bins = static_cast<std::size_t>(fftSize) / 2 + 1;
        frozenMag.assign(bins, 0.0f);
        frozenPhase.assign(bins, 0.0f);
        runningPhase.assign(bins, 0.0f);
        analysisFrame.assign(static_cast<std::size_t>(fftSize), Complex{});
        inputFifo.assign(static_cast<std::size_t>(fftSize), 0.0f);
        outputAccum.assign(static_cast<std::size_t>(fftSize) + hopSize, 0.0f);

        fifoIndex = 0;
        samplesSinceLastHop = 0;
        hasFrozenFrame = false;
        frozen = false;
        olaGain = 1.5f; // Hann at 75% overlap
    }

    void reset() {
        std::fill(inputFifo.begin(), inputFifo.end(), 0.0f);
        std::fill(outputAccum.begin(), outputAccum.end(), 0.0f);
        std::fill(runningPhase.begin(), runningPhase.end(), 0.0f);
        std::fill(frozenMag.begin(), frozenMag.end(), 0.0f);
        std::fill(frozenPhase.begin(), frozenPhase.end(), 0.0f);
        std::fill(analysisFrame.begin(), analysisFrame.end(), Complex{});
        fifoIndex = 0;
        samplesSinceLastHop = 0;
        hasFrozenFrame = false;
        frozen = false;
    }

    void setFrozen(bool shouldFreeze) {
        if (shouldFreeze && !frozen) {
            if (hasFrozenFrame) runningPhase = frozenPhase;
            std::fill(outputAccum.begin(), outputAccum.end(), 0.0f);
        }
        frozen = shouldFreeze;
        if (!frozen) std::fill(outputAccum.begin(), outputAccum.end(), 0.0f);
    }

    bool isFrozen() const noexcept { return frozen; }

    float processSample(float input, float freezeMix, float smear, float drift) {
        (void)drift;
        if (fftSize == 0) return input;

        inputFifo[static_cast<std::size_t>(fifoIndex)] = input;

        const float wetOut = outputAccum[static_cast<std::size_t>(fifoIndex)] / olaGain;
        outputAccum[static_cast<std::size_t>(fifoIndex)] = 0.0f;

        ++fifoIndex;
        if (fifoIndex >= fftSize) {
            processFrame(smear);
            fifoIndex = 0;
        }

        if (!frozen) return input;

        const float m = std::clamp(freezeMix, 0.0f, 1.0f);
        return input * (1.0f - m) + wetOut * m;
    }

    void processBlock(float* data, int numSamples, bool shouldFreeze,
                      float freezeMix, float smear, float drift) {
        setFrozen(shouldFreeze);
        for (int i = 0; i < numSamples; ++i)
            data[i] = processSample(data[i], freezeMix, smear, drift);
    }

  private:
    void processFrame(float smear) {
        const std::size_t bins = static_cast<std::size_t>(fftSize) / 2 + 1;

        for (int i = 0; i < fftSize; ++i)
            analysisFrame[static_cast<std::size_t>(i)] =
                Complex(inputFifo[static_cast<std::size_t>(i)] *
                                 window[static_cast<std::size_t>(i)],
                             0.0f);

        fft.forward(analysisFrame.data());

        if (!frozen) {
            for (std::size_t b = 0; b < bins; ++b) {
                const auto re = analysisFrame[b].real();
                const auto im = analysisFrame[b].imag();
                frozenMag[b] = std::sqrt(re * re + im * im);
                frozenPhase[b] = std::atan2(im, re);
            }
            runningPhase = frozenPhase;
            hasFrozenFrame = true;
            return;
        }

        const float phaseAdvanceScale = static_cast<float>(hopSize) /
                                       static_cast<float>(fftSize) * 6.283185307179586f;
        for (std::size_t b = 0; b < bins; ++b) {
            float mag = frozenMag[b];
            if (smear > 0.001f && b > 0 && b + 1 < bins) {
                const float blurred = 0.25f * frozenMag[b - 1] + 0.5f * frozenMag[b] +
                                      0.25f * frozenMag[b + 1];
                mag = mag + (blurred - mag) * std::clamp(smear, 0.0f, 1.0f);
            }

            runningPhase[b] += phaseAdvanceScale * static_cast<float>(b);
            if (runningPhase[b] > 6.283185307179586f)
                runningPhase[b] -= 6.283185307179586f;
            if (runningPhase[b] < -6.283185307179586f)
                runningPhase[b] += 6.283185307179586f;

            analysisFrame[b] =
                Complex(mag * std::cos(runningPhase[b]),
                             mag * std::sin(runningPhase[b]));
        }

        // Rebuild the Hermitian spectrum so the inverse is real.
        for (std::size_t b = 1; b < static_cast<std::size_t>(fftSize) / 2; ++b)
            analysisFrame[static_cast<std::size_t>(fftSize) - b] =
                std::conj(analysisFrame[b]);
        analysisFrame[0] = Complex(analysisFrame[0].real(), 0.0f);
        analysisFrame[static_cast<std::size_t>(fftSize) / 2] =
            Complex(analysisFrame[static_cast<std::size_t>(fftSize) / 2].real(), 0.0f);

        fft.inverse(analysisFrame.data());

        for (int i = 0; i < fftSize; ++i) {
            const int outIdx = (fifoIndex + i) % fftSize;
            outputAccum[static_cast<std::size_t>(outIdx)] +=
                analysisFrame[static_cast<std::size_t>(i)].real() *
                window[static_cast<std::size_t>(i)];
        }
    }

    double sr { 44100.0 };
    int fftOrder { 11 };
    int fftSize { 2048 };
    int hopSize { 512 };
    int overlap { 1536 };
    float olaGain { 1.5f };

    Fft fft;
    std::vector<float> window;
    std::vector<float> frozenMag;
    std::vector<float> frozenPhase;
    std::vector<float> runningPhase;
    std::vector<Complex> analysisFrame;
    std::vector<float> inputFifo;
    std::vector<float> outputAccum;

    int fifoIndex { 0 };
    int samplesSinceLastHop { 0 };
    bool hasFrozenFrame { false };
    bool frozen { false };
};

} // namespace overlay::retrocolor::dsp
