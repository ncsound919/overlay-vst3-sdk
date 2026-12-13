#pragma once

// Ported verbatim from Mixology `Source/Dsp/Compressor.h` (JUCE-free).

#include "DspUtil.h"

namespace mixology
{
    /// Feed-forward compressor: exact threshold, ratio, attack, release and makeup gain.
    /// Threshold/ratio are stepped from the message thread; the per-sample envelope is
    /// smoothed by its own attack/release coefficients, so no zipper is possible.
    class DspCompressor
    {
    public:
        DspCompressor() = default;

        void configure (double thresholdDb, double ratio, double attackMs,
                        double releaseMs, double makeupGainDb, double sampleRate) noexcept
        {
            thresholdDb_ = thresholdDb;
            ratio_ = ratio < 1.0 ? 1.0 : ratio;
            sampleRate_ = sampleRate;

            attackCoeff_ = attackMs <= 0.01 ? 0.0
                                            : std::exp (-1.0 / ((attackMs * 0.001) * sampleRate_));
            releaseCoeff_ = releaseMs <= 0.01 ? 0.0
                                              : std::exp (-1.0 / ((releaseMs * 0.001) * sampleRate_));
            makeupLinear_ = dbToLinear (makeupGainDb);
        }

        void reset() noexcept { envDb_ = -140.0; }

        double processSample (double x) noexcept
        {
            // Unity-ratio fast path (the factory default is 1:1): no envelope,
            // log or exp work is needed. The envelope stays parked at -140 dB,
            // so raising the ratio later attacks from silence as normal.
            if (ratio_ <= 1.0)
                return sanitizeSample (x * makeupLinear_);

            const double inputDb = linearToDb (std::abs (x));

            if (inputDb > envDb_)
                envDb_ = attackCoeff_ * envDb_ + (1.0 - attackCoeff_) * inputDb;
            else
                envDb_ = releaseCoeff_ * envDb_ + (1.0 - releaseCoeff_) * inputDb;

            double gainReductionDb = 0.0;
            if (envDb_ > thresholdDb_)
            {
                const double overshoot = envDb_ - thresholdDb_;
                gainReductionDb = overshoot * (1.0 - 1.0 / ratio_);
            }

            // Under threshold the reduction is zero; exp(0) is exactly 1, so
            // skip the transcendental and go straight to the makeup gain.
            if (gainReductionDb <= 1e-9)
                return sanitizeSample (x * makeupLinear_);

            const double totalGainLinear = dbToLinear (-gainReductionDb) * makeupLinear_;
            return sanitizeSample (x * totalGainLinear);
        }

        /// Current gain reduction in dB (>= 0). Useful for a GR meter.
        double currentGainReductionDb() const noexcept
        {
            if (envDb_ <= thresholdDb_)
                return 0.0;
            return (envDb_ - thresholdDb_) * (1.0 - 1.0 / ratio_);
        }

    private:
        double thresholdDb_ { -18.0 };
        double ratio_ { 4.0 };
        double attackCoeff_ { 0.0 };
        double releaseCoeff_ { 0.0 };
        double makeupLinear_ { 1.0 };
        double envDb_ { -140.0 };
        double sampleRate_ { kFallbackSampleRate }; // overwritten by prepare/configure()
    };
}
