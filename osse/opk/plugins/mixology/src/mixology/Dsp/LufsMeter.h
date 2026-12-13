#pragma once

// Ported from Mixology `Source/Dsp/LufsMeter.h` (JUCE-free).

#include <vector>

#include "Biquad.h"
#include "DspUtil.h"

namespace mixology
{
    struct PeakRms
    {
        double peakDb { -140.0 };
        double rmsDb { -140.0 };
    };

    PeakRms measurePeakAndRms (const float* data, int numSamples) noexcept;

    /// ITU-R BS.1770-4 integrated loudness over a whole signal (the exact algorithm the
    /// technical reference implements). Returns LKFS; -70.0 when there is no gated content.
    double measureBs1770IntegratedLufs (const float* left, const float* right,
                                        int numSamples, double sampleRate) noexcept;

    /// Streaming, allocation-free gated loudness meter for the plugin's readouts.
    /// Block energies live in a preallocated ring, so processBlock never allocates.
    class LufsMeter
    {
    public:
        void prepare (double sampleRate);
        void reset() noexcept;

        /// Accumulate one block. Real-time safe.
        void processBlock (const float* left, const float* right, int numSamples) noexcept;

        double integratedLufs() const noexcept;
        double shortTermLufs() const noexcept;   // 3 s window
        double momentaryLufs() const noexcept;   // 400 ms window
        double truePeakDb() const noexcept { return truePeakDb_; }

    private:
        static double blockLoudness (double meanSquare) noexcept
        {
            return -0.691 + 10.0 * std::log10 (meanSquare > 1e-12 ? meanSquare : 1e-12);
        }

        double sampleRate_ { kFallbackSampleRate }; // overwritten by prepare()
        int blockSamples_ { 19200 };
        int hopSamples_ { 4800 };

        DspBiquadFilter kStage1L_, kStage2L_, kStage1R_, kStage2R_;

        double blockSumSq_ { 0.0 };
        int samplesIntoBlock_ { 0 };

        // Rolling buffer of K-weighted mono-summed samples for block formation.
        std::vector<double> weighted_;
        int weightedWrite_ { 0 };
        int weightedCount_ { 0 };

        // Committed 400 ms block mean-square values (ring of ~1 hour at 100 ms hop).
        std::vector<double> blockEnergies_;
        int blockWrite_ { 0 };
        int blockCount_ { 0 };

        double truePeakDb_ { -140.0 };
    };
}
