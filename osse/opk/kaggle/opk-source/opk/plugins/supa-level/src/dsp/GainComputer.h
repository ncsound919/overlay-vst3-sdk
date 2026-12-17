#pragma once

#include <vector>

#include "BarkModel.h"

namespace supalevel::dsp
{
    struct GainParams
    {
        double tame { 0.0 };
        double recover { 0.0 };
        double bias { 0.0 };
        double brighten { 0.0 };
        double boost { 0.0 };
        bool earWeighting { true };
        bool toneOn { false };
    };

    /// The per-bin gain rule: excess over the masking threshold, normalised by
    /// the energy-weighted mean excess (so Tame/Recover RESHAPE, not re-level),
    /// plus bias, brightness tilt, flat boost, the manual trim lane and the
    /// learned tone pull. Followed by a 3-tap binomial frequency smoothing.
    class GainComputer
    {
    public:
        void prepare (const BarkModel& bark);

        void compute (const double* mag,
                      const double* levelDb,
                      const double* threshDb,
                      const double* perceptWeightPerBin,
                      const double* toneBinDb,
                      double toneMean,
                      const GainParams& params,
                      const double* trimBin,
                      double* gainDbOut) const;

        /// 3-point binomial (0.25, 0.5, 0.25) smoothing.
        static void smooth3 (const double* in, double* out, int n) noexcept;

        static constexpr double kTameSlope = 0.5;
        static constexpr double kRecoverSlope = 0.3;
        static constexpr double kTiltDb = 12.0;
        static constexpr double kBoostDb = 6.0;
        static constexpr double kGainLimitDb = 24.0;
        static constexpr double kExcessLimit = 24.0;
        static constexpr double kBiasRangeDb = 12.0;

    private:
        const BarkModel* bark_ { nullptr };
        mutable std::vector<double> excess_;   // preallocated scratch
    };
}
