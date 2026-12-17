#pragma once

// Ported from Mixology `Source/Dsp/Limiter.h`. The algorithm is unchanged; the
// delay lines are sized once for the maximum lookahead so the lookahead can
// follow its parameter without allocating on the audio thread.

#include <vector>

#include "DspUtil.h"

namespace mixology
{
    /// Lookahead brickwall limiter.
    ///
    /// Structure (per the design brief): a delayed main path plus a peak detector that
    /// sees BOTH the incoming sample and the delayed sample about to be emitted. The gain
    /// envelope attacks instantly (no attack time constant - the delay line is what makes
    /// that possible) and releases exponentially. Because the sample leaving the delay line
    /// is itself included in the peak that sets the required gain, the output cannot exceed
    /// the ceiling: the guarantee is structural, not a clamp.
    class DspLookaheadLimiter
    {
    public:
        /// Allocates the delay lines for the maximum lookahead. Call from the message thread.
        void prepare (double sampleRate, double maxLookaheadMs = 20.0, double releaseMs = 50.0);

        void reset() noexcept;

        void setCeilingDb (double db) noexcept { ceilingLinear_ = dbToLinear (db); }
        void setReleaseMs (double releaseMs) noexcept
        {
            releaseCoeff_ = releaseMs <= 0.01 ? 0.0
                                              : std::exp (-1.0 / ((releaseMs * 0.001) * sampleRate_));
        }

        /// Sets the active lookahead (clamped to the prepared maximum). Never allocates.
        void setLookaheadMs (double lookaheadMs) noexcept
        {
            const int requested = static_cast<int> (std::lround ((lookaheadMs * 0.001) * sampleRate_));
            lookaheadSamples_ = requested < 1 ? 1 : (requested > capacity_ ? capacity_ : requested);
        }

        int lookaheadSamples() const noexcept { return lookaheadSamples_; }
        int maxLookaheadSamples() const noexcept { return capacity_; }

        /// In-place stereo processing. Zero allocation.
        void processStereoBlock (float* left, float* right, int numSamples) noexcept;

    private:
        // Delay lines store float samples (the host is float anyway); the
        // double up-conversion for gain math happens on read, so the stored
        // values are exact while moves stay in single precision.
        std::vector<float> delayL_, delayR_;
        int capacity_ { 1 };
        int lookaheadSamples_ { 1 };
        int writePos_ { 0 };
        double ceilingLinear_ { 1.0 };
        double currentGain_ { 1.0 };
        double releaseCoeff_ { 0.9995 };
        double sampleRate_ { kFallbackSampleRate }; // overwritten by prepare()
    };
}
