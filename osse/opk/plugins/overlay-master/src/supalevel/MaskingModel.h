#pragma once

#include <vector>

#include "BarkModel.h"

namespace supalevel::dsp
{
    /// 24-Bark masking thresholds with temporal (forward) masking: the per-band
    /// threshold rises almost instantly but decays with a ~120 ms release.
    /// The per-band threshold state is owned by the caller (per channel) so a
    /// single model instance serves every channel without hidden state.
    class MaskingModel
    {
    public:
        void prepare (double sampleRate, const BarkModel& bark);

        /// mag: NUM_BINS magnitudes. bandThreshDbInOut: per-channel NUM_BANDS
        /// running threshold state (updated in place). bandRawDbOut: pre-spread
        /// band levels. threshDbOut: per-bin thresholds.
        void compute (const double* mag,
                      double* bandThreshDbInOut,
                      double* bandRawDbOut,
                      double* threshDbOut) const;

        static constexpr double kMaskAttackCoeff = 0.85;
        static constexpr double kThreshOffsetDb = 12.0;
        static constexpr double kMaskReleaseSec = 0.12;

    private:
        const BarkModel* bark_ { nullptr };
        double maskRelease_ { 0.0 };
        mutable std::vector<double> bandLin_;
        mutable std::vector<double> maskedDb_;
    };
}
