// Ported from Mixology `Source/Dsp/LufsMeter.cpp`. Framework glue only:
// `juce::ScopedNoDenormals` replaced by `opk::rt::ScopedNoDenormals`, and
// `juce::jmax/jmin` by `std::max/min`. The BS.1770-4 algorithm is unchanged.

#include "LufsMeter.h"

#include <algorithm>
#include <cmath>

#include <opk/rt/ScopedNoDenormals.h>

namespace mixology
{
    namespace
    {
        // EBU R128 / BS.1770 K-weighting is specified at 48 kHz: at that rate the
        // published stage tables are exact, at any other rate the RBJ design is used.
        constexpr double kKWeightingReferenceRate = 48.0e3;

        // Stage 1 (head high-shelf) + stage 2 (RLB high-pass) K-weighting coefficients.
        void kWeightingCoefficients (double sampleRate, BiquadCoefficients& stage1, BiquadCoefficients& stage2)
        {
            if (std::abs (sampleRate - kKWeightingReferenceRate) < 1.0)
            {
                stage1 = { 1.53512485958697, -2.69169618940638, 1.19839281085285,
                           -1.69065929318241, 0.73248077421585 };
                stage2 = { 1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621 };
            }
            else
            {
                stage1 = computeRbjCoefficients (BiquadType::highshelf, 1681.97, sampleRate, 0.7071, 3.9998);
                stage2 = computeRbjCoefficients (BiquadType::highpass, 38.135, sampleRate, 0.5003, 0.0);
            }
        }
    }

    PeakRms measurePeakAndRms (const float* data, int numSamples) noexcept
    {
        PeakRms r;
        double maxPeak = 0.0;
        double sumSq = 0.0;
        for (int i = 0; i < numSamples; ++i)
        {
            const double s = static_cast<double> (data[i]);
            const double a = std::abs (s);
            if (a > maxPeak)
                maxPeak = a;
            sumSq += s * s;
        }
        const double rms = std::sqrt (sumSq / std::max (1, numSamples));
        r.peakDb = linearToDb (maxPeak);
        r.rmsDb = linearToDb (rms);
        return r;
    }

    double measureBs1770IntegratedLufs (const float* left, const float* right,
                                        int numSamples, double sampleRate) noexcept
    {
        const int n = numSamples;
        if (n <= 0)
            return -70.0;

        BiquadCoefficients s1, s2;
        kWeightingCoefficients (sampleRate, s1, s2);

        DspBiquadFilter f1L, f2L, f1R, f2R;
        f1L.setCoefficients (s1); f2L.setCoefficients (s2);
        f1R.setCoefficients (s1); f2R.setCoefficients (s2);

        std::vector<double> kL (static_cast<size_t> (n)), kR (static_cast<size_t> (n));
        for (int i = 0; i < n; ++i)
        {
            kL[static_cast<size_t> (i)] = f2L.processSample (f1L.processSample (static_cast<double> (left[i])));
            kR[static_cast<size_t> (i)] = f2R.processSample (f1R.processSample (static_cast<double> (right[i])));
        }

        const int blockSamples = static_cast<int> (std::lround (0.4 * sampleRate));
        const int hopSamples = static_cast<int> (std::lround (0.1 * sampleRate));

        if (n < blockSamples)
        {
            double sumSq = 0.0;
            for (int i = 0; i < n; ++i)
                sumSq += kL[static_cast<size_t> (i)] * kL[static_cast<size_t> (i)]
                       + kR[static_cast<size_t> (i)] * kR[static_cast<size_t> (i)];
            const double z = sumSq / n;
            return -0.691 + 10.0 * std::log10 (std::max (1e-12, z));
        }

        std::vector<double> blockEnergies;
        for (int start = 0; start + blockSamples <= n; start += hopSamples)
        {
            double sumL = 0.0, sumR = 0.0;
            for (int i = start; i < start + blockSamples; ++i)
            {
                sumL += kL[static_cast<size_t> (i)] * kL[static_cast<size_t> (i)];
                sumR += kR[static_cast<size_t> (i)] * kR[static_cast<size_t> (i)];
            }
            blockEnergies.push_back ((sumL + sumR) / blockSamples);
        }

        // Gate 1: absolute threshold (-70 LKFS).
        double sumAbs = 0.0;
        int countAbs = 0;
        for (double z : blockEnergies)
        {
            if (-0.691 + 10.0 * std::log10 (std::max (1e-12, z)) > -70.0)
            {
                sumAbs += z;
                ++countAbs;
            }
        }
        if (countAbs == 0)
            return -70.0;

        const double avgAbsEnergy = sumAbs / countAbs;
        const double relativeThresholdLufs = -0.691 + 10.0 * std::log10 (avgAbsEnergy) - 10.0;

        // Gate 2: relative threshold (-10 LU below the ungated mean).
        double sumRel = 0.0;
        int countRel = 0;
        for (double z : blockEnergies)
        {
            if (-0.691 + 10.0 * std::log10 (std::max (1e-12, z)) > relativeThresholdLufs)
            {
                sumRel += z;
                ++countRel;
            }
        }
        if (countRel == 0)
            return -70.0;

        const double finalMeanEnergy = sumRel / countRel;
        return -0.691 + 10.0 * std::log10 (std::max (1e-12, finalMeanEnergy));
    }

    //==============================================================================
    void LufsMeter::prepare (double sampleRate)
    {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : kFallbackSampleRate;
        blockSamples_ = static_cast<int> (std::lround (0.4 * sampleRate_));
        hopSamples_ = static_cast<int> (std::lround (0.1 * sampleRate_));

        BiquadCoefficients s1, s2;
        kWeightingCoefficients (sampleRate_, s1, s2);
        kStage1L_.setCoefficients (s1); kStage2L_.setCoefficients (s2);
        kStage1R_.setCoefficients (s1); kStage2R_.setCoefficients (s2);

        weighted_.assign (static_cast<size_t> (std::max (blockSamples_, hopSamples_) * 2 + 8), 0.0);
        blockEnergies_.assign (36000, 0.0);   // 3600 s at 100 ms hop
        reset();
    }

    void LufsMeter::reset() noexcept
    {
        kStage1L_.reset(); kStage2L_.reset(); kStage1R_.reset(); kStage2R_.reset();
        std::fill (weighted_.begin(), weighted_.end(), 0.0);
        std::fill (blockEnergies_.begin(), blockEnergies_.end(), 0.0);
        weightedWrite_ = 0; weightedCount_ = 0;
        blockWrite_ = 0; blockCount_ = 0;
        blockSumSq_ = 0.0; samplesIntoBlock_ = 0;
        truePeakDb_ = -140.0;
    }

    void LufsMeter::processBlock (const float* left, const float* right, int numSamples) noexcept
    {
        const opk::rt::ScopedNoDenormals noDenormals;
        if (numSamples <= 0 || left == nullptr || right == nullptr)
            return;
        if (weighted_.empty())
            return;

        const int cap = static_cast<int> (weighted_.size());
        // A zero hop (only possible for absurdly low sample rates before prepare)
        // would make the commit loop below spin forever.
        const int hop = std::max (1, hopSamples_);
        const int blockLen = std::max (1, blockSamples_);

        for (int i = 0; i < numSamples; ++i)
        {
            const double l = static_cast<double> (left[i]);
            const double r = static_cast<double> (right[i]);
            const double kL = kStage2L_.processSample (kStage1L_.processSample (l));
            const double kR = kStage2R_.processSample (kStage1R_.processSample (r));

            const double tp = std::max (std::abs (l), std::abs (r));
            const double tpDb = linearToDb (tp);
            if (tpDb > truePeakDb_)
                truePeakDb_ = tpDb;

            weighted_[static_cast<size_t> (weightedWrite_)] = kL * kL + kR * kR;  // power
            weightedWrite_ = (weightedWrite_ + 1) % cap;
            if (weightedCount_ < cap)
                ++weightedCount_;
        }

        // Commit a 400 ms block every 100 ms hop. Approximate by counting samples since the
        // last commit against the hop; a full block's worth of summed power is maintained in
        // a short running window over the weighted ring.
        samplesIntoBlock_ += numSamples;
        // Iteration count is computed up front, so termination is guaranteed by
        // construction (hop >= 1) rather than by a mutable loop condition.
        const int commits = samplesIntoBlock_ / hop;
        samplesIntoBlock_ -= commits * hop;

        if (weightedCount_ >= blockLen)
        {
            double sum = 0.0;
            for (int k = 0; k < blockLen; ++k)
            {
                int idx = weightedWrite_ - 1 - k;
                idx %= cap;
                if (idx < 0)
                    idx += cap;
                sum += weighted_[static_cast<size_t> (idx)];
            }

            for (int c = 0; c < commits; ++c)
            {
                blockEnergies_[static_cast<size_t> (blockWrite_)] = sum / blockLen;
                blockWrite_ = (blockWrite_ + 1) % static_cast<int> (blockEnergies_.size());
                if (blockCount_ < static_cast<int> (blockEnergies_.size()))
                    ++blockCount_;
            }
        }
    }

    double LufsMeter::integratedLufs() const noexcept
    {
        if (blockCount_ == 0)
            return -70.0;

        double sumAbs = 0.0;
        int countAbs = 0;
        for (int i = 0; i < blockCount_; ++i)
        {
            const double z = blockEnergies_[static_cast<size_t> (i)];
            if (blockLoudness (z) > -70.0)
            {
                sumAbs += z;
                ++countAbs;
            }
        }
        if (countAbs == 0)
            return -70.0;

        const double relativeThreshold = -0.691 + 10.0 * std::log10 (sumAbs / countAbs) - 10.0;

        double sumRel = 0.0;
        int countRel = 0;
        for (int i = 0; i < blockCount_; ++i)
        {
            const double z = blockEnergies_[static_cast<size_t> (i)];
            if (blockLoudness (z) > relativeThreshold)
            {
                sumRel += z;
                ++countRel;
            }
        }
        if (countRel == 0)
            return -70.0;

        return -0.691 + 10.0 * std::log10 (std::max (1e-12, sumRel / countRel));
    }

    double LufsMeter::shortTermLufs() const noexcept
    {
        if (blockCount_ == 0)
            return -70.0;
        double sum = 0.0;
        int n = std::min (30, blockCount_);   // 30 * 100 ms = 3 s
        for (int i = 0; i < n; ++i)
        {
            int idx = blockWrite_ - 1 - i;
            idx %= static_cast<int> (blockEnergies_.size());
            if (idx < 0)
                idx += static_cast<int> (blockEnergies_.size());
            sum += blockEnergies_[static_cast<size_t> (idx)];
        }
        return blockLoudness (sum / n);
    }

    double LufsMeter::momentaryLufs() const noexcept
    {
        if (blockCount_ == 0)
            return -70.0;
        int idx = blockWrite_ - 1;
        idx %= static_cast<int> (blockEnergies_.size());
        if (idx < 0)
            idx += static_cast<int> (blockEnergies_.size());
        return blockLoudness (blockEnergies_[static_cast<size_t> (idx)]);
    }
}
