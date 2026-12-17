#include "GainComputer.h"

#include <cmath>

namespace supalevel::dsp
{
    void GainComputer::prepare (const BarkModel& bark)
    {
        bark_ = &bark;
        excess_.assign (static_cast<size_t> (kNumBins), 0.0);
    }

    void GainComputer::compute (const double* mag,
                                const double* levelDb,
                                const double* threshDb,
                                const double* perceptWeightPerBin,
                                const double* toneBinDb,
                                double toneMean,
                                const GainParams& params,
                                const double* trimBin,
                                double* gainDbOut) const
    {
        const double biasShift = params.bias * kBiasRangeDb;
        const int* binToBand = bark_->binToBand();

        // Per-bin excess (perception-weighted when enabled).
        // (Caller supplies perceptWeightPerBin already resolved to 0 when off.)
        double num = 0.0, den = 0.0;
        auto& excess = excess_;
        for (int k = 0; k < kNumBins; ++k)
        {
            const double e = levelDb[k] - perceptWeightPerBin[k] - threshDb[k];
            excess[static_cast<size_t> (k)] = e;
            const double w = mag[k] * mag[k];
            num += e * w;
            den += w;
        }
        const double meanExcess = den > 1e-12 ? num / den : 0.0;

        const double binNorm = 1.0 / std::max (1, kNumBins - 1);

        for (int k = 0; k < kNumBins; ++k)
        {
            double e = excess[static_cast<size_t> (k)] - meanExcess + biasShift;
            if (e > kExcessLimit) e = kExcessLimit;
            else if (e < -kExcessLimit) e = -kExcessLimit;

            double g = 0.0;
            if (e > 0.0)
                g -= params.tame * e * kTameSlope;
            else
                g -= params.recover * e * kRecoverSlope;

            g += params.brighten * (k * binNorm - 0.5) * kTiltDb;
            g += params.boost * kBoostDb;
            g += trimBin[k];
            if (params.toneOn)
                g += toneBinDb[k] - toneMean;

            if (g > kGainLimitDb) g = kGainLimitDb;
            else if (g < -kGainLimitDb) g = -kGainLimitDb;
            gainDbOut[k] = g;
        }

        (void) binToBand;
    }

    void GainComputer::smooth3 (const double* in, double* out, int n) noexcept
    {
        for (int k = 0; k < n; ++k)
        {
            const int km = k > 0 ? k - 1 : 0;
            const int kp = k < n - 1 ? k + 1 : n - 1;
            out[k] = 0.25 * (in[km] + 2.0 * in[k] + in[kp]);
        }
    }
}
