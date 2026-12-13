#pragma once

#include <vector>

#include "BarkModel.h"

namespace supalevel::dsp
{
    /// Learned tone estimation: a slowly-adapting per-Bark tone target
    /// (asymmetric percentile tracker) plus the gentle counter-pull that
    /// reshapes the spectrum toward the material's own learned balance.
    class ToneLearner
    {
    public:
        void prepare (double sampleRate, int channels, const BarkModel& bark);
        void reset();

        /// Update channel `c`'s target from the raw band levels and fill
        /// toneBinDbOut (NUM_BINS) with the per-bin pull (engage-scaled).
        void update (int channel, const double* bandRawDb, double engage, double* toneBinDbOut);

        /// Energy-weighted mean of a per-bin tone pull (for mean subtraction).
        double toneMean (const double* toneBinDb, const double* mag) const;

        bool initialised (int channel) const noexcept { return init_[static_cast<size_t> (channel)] != 0; }
        const double* toneTarget (int channel) const noexcept { return toneDb_[static_cast<size_t> (channel)].data(); }

        static constexpr double kToneSlope = 0.10;
        static constexpr double kToneMaxDb = 3.0;
        static constexpr double kToneTauSec = 4.0;
        static constexpr double kTonePctRatio = 0.7;

    private:
        const BarkModel* bark_ { nullptr };
        double coeffUp_ { 0.0 };
        double coeffDn_ { 0.0 };
        std::vector<std::vector<double>> toneDb_;
        std::vector<char> init_;
        std::vector<double> gainScratch_;   // NUM_BANDS
    };
}
