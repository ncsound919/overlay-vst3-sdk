#pragma once

#include <vector>

#include "Fft.h"

namespace supalevel::dsp
{
    /// Loudness-matched A/B: a slow, BS.1770-K-weighted gain that aligns the
    /// delay-matched dry path with the processed path (±6 dB), with BS.1770-style
    /// two-stage gating so pauses do not drag the match. Also meters true peak.
    class LoudnessMatcher
    {
    public:
        struct Biquad
        {
            double b0 { 1 }, b1 { 0 }, b2 { 0 }, a1 { 0 }, a2 { 0 }, z1 { 0 }, z2 { 0 };
            double process (double x) noexcept
            {
                const double y = b0 * x + z1;
                z1 = b1 * x - a1 * y + z2;
                z2 = b2 * x - a2 * y;
                return y;
            }
            void reset() noexcept { z1 = 0; z2 = 0; }
        };

        void prepare (double sampleRate);
        void reset();

        void processSample (double wet, double dry) noexcept;

        double matchGainDb() const noexcept { return matchDb_; }
        double truePeakDb() const noexcept { return truePeakDb_; }
        bool holding() const noexcept { return holding_; }

        /// BS.1770-style gated loudness of a whole stereo signal (test/telemetry).
        static double measureLufs (const float* left, const float* right, int numSamples, double sampleRate);

        /// Two-stage gated mean over a ring of window levels in dB.
        static bool gatedRingMean (const double* ringDb, int count, double& outDb);

        static constexpr double kMatchLimitDb = 6.0;
        static constexpr double kMatchTauSec = 0.35;
        static constexpr double kGateAbsDb = -70.0;
        static constexpr double kGateRelLu = 10.0;

    private:
        double sampleRate_ { 0.0 };
        Biquad wetShelf_, wetHp_, dryShelf_, dryHp_;

        double subLen_ { 4800.0 };
        double wetSubSq_ { 0.0 }, drySubSq_ { 0.0 };
        int subCount_ { 0 };
        int winCounter_ { 0 };
        std::vector<double> wetWinRing_, dryWinRing_;   // 400 ms window dB
        int winIdx_ { 0 }, winCount_ { 0 };
        std::vector<double> subWinScratch_;

        double matchDb_ { 0.0 };
        double tauCoeff_ { 0.0 };
        bool holding_ { false };
        double truePeakDb_ { -140.0 };
    };
}
