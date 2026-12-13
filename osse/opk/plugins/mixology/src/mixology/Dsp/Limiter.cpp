// Ported from Mixology `Source/Dsp/Limiter.cpp`: same algorithm, with the
// delay lines sized once for the maximum lookahead.

#include "Limiter.h"

#include <algorithm>
#include <cmath>

namespace mixology
{
    void DspLookaheadLimiter::prepare (double sampleRate, double maxLookaheadMs, double releaseMs)
    {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : kFallbackSampleRate;
        capacity_ = std::max (1, static_cast<int> (std::lround ((maxLookaheadMs * 0.001) * sampleRate_)));
        delayL_.assign (static_cast<size_t> (capacity_), 0.0f);
        delayR_.assign (static_cast<size_t> (capacity_), 0.0f);
        setReleaseMs (releaseMs);
        reset();
    }

    void DspLookaheadLimiter::reset() noexcept
    {
        std::fill (delayL_.begin(), delayL_.end(), 0.0f);
        std::fill (delayR_.begin(), delayR_.end(), 0.0f);
        writePos_ = 0;
        currentGain_ = 1.0;
    }

    void DspLookaheadLimiter::processStereoBlock (float* left, float* right, int numSamples) noexcept
    {
        if (capacity_ <= 0 || delayL_.empty())
            return;

        const int delay = std::clamp (lookaheadSamples_, 1, capacity_);

        for (int i = 0; i < numSamples; ++i)
        {
            const double inL = static_cast<double> (left[i]);
            const double inR = static_cast<double> (right[i]);

            int readPos = writePos_ - delay;
            if (readPos < 0)
                readPos += capacity_;

            const double delayedL = delayL_[static_cast<size_t> (readPos)];
            const double delayedR = delayR_[static_cast<size_t> (readPos)];

            delayL_[static_cast<size_t> (writePos_)] = static_cast<float> (inL);
            delayR_[static_cast<size_t> (writePos_)] = static_cast<float> (inR);
            writePos_ = (writePos_ + 1) % capacity_;

            const double peakNow = std::max (std::max (std::abs (inL), std::abs (inR)),
                                             std::max (std::abs (delayedL), std::abs (delayedR)));
            const double requiredGain = peakNow > ceilingLinear_ ? ceilingLinear_ / peakNow : 1.0;

            if (requiredGain < currentGain_)
            {
                currentGain_ = requiredGain;                    // instant attack
            }
            else
            {
                currentGain_ = releaseCoeff_ * currentGain_ + (1.0 - releaseCoeff_) * requiredGain;
                if (currentGain_ > requiredGain)
                    currentGain_ = requiredGain;                // never exceed what the exiting sample needs
            }

            left[i] = static_cast<float> (sanitizeSample (delayedL * currentGain_));
            right[i] = static_cast<float> (sanitizeSample (delayedR * currentGain_));
        }
    }
}
