#pragma once

// Ported from Mixology `Source/Dsp/OnsetDetector.h` (JUCE-free).

#include <vector>

#include "DspUtil.h"

namespace mixology
{
    /// Detects onset timestamps (seconds) via high-resolution energy flux.
    std::vector<double> detectOnsetsSeconds (const float* samples, int numSamples,
                                             double sampleRate, double thresholdLinear = 0.08);

    /// Tempo in BPM and a beat grid (seconds) derived from onset intervals.
    struct TempoResult
    {
        double bpm { 120.0 };
        std::vector<double> beatGridSeconds;
    };
    TempoResult detectTempoAndBeatGrid (const float* samples, int numSamples, double sampleRate);

    /// Streaming onset detector for the plugin. O(1) per sample, no allocation in processBlock.
    class OnsetDetector
    {
    public:
        void prepare (double sampleRate);
        void reset() noexcept;

        void processBlock (const float* mono, int numSamples) noexcept;

        int onsetCount() const noexcept { return onsetHistoryCount_; }
        double lastOnsetSeconds() const noexcept { return lastOnsetSeconds_; }
        double bpm() const noexcept { return bpm_; }

    private:
        void recomputeTempo() noexcept;

        double sampleRate_ { kFallbackSampleRate }; // overwritten by prepare()
        int hop_ { 96 };
        int win_ { 192 };

        std::vector<float> ring_;
        int ringPos_ { 0 };
        double sumSq_ { 0.0 };
        int sinceLastHop_ { 0 };
        double prevEnergy_ { 0.0 };
        int cooldown_ { 0 };
        long long sampleCounter_ { 0 };

        // Onset history (ring) for tempo estimation, in seconds.
        std::vector<double> onsetHistory_;
        std::vector<double> intervalScratch_;   // preallocated; recomputeTempo must not allocate
        int onsetHistoryCount_ { 0 };
        int onsetWrite_ { 0 };
        double lastOnsetSeconds_ { -1.0 };
        double bpm_ { 0.0 };
    };
}
