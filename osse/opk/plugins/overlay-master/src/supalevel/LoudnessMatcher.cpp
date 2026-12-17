#include "LoudnessMatcher.h"

#include <cmath>

namespace supalevel::dsp
{
    namespace
    {
        struct Coeffs { double b0, b1, b2, a1, a2; };

        Coeffs designBiquad (bool highshelf, double f0, double q, double dbGain, double sr)
        {
            const double A = std::pow (10.0, dbGain / 40.0);
            const double w0 = 2.0 * 3.14159265358979323846 * std::min (f0, sr * 0.49) / sr;
            const double cw = std::cos (w0);
            const double sw = std::sin (w0);
            const double alpha = sw / (2.0 * q);
            double b0, b1, b2, a0, a1, a2;
            if (highshelf)
            {
                const double sqA = 2.0 * std::sqrt (A) * alpha;
                b0 = A * ((A + 1.0) + (A - 1.0) * cw + sqA);
                b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cw);
                b2 = A * ((A + 1.0) + (A - 1.0) * cw - sqA);
                a0 = (A + 1.0) - (A - 1.0) * cw + sqA;
                a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cw);
                a2 = (A + 1.0) - (A - 1.0) * cw - sqA;
            }
            else
            {
                b0 = (1.0 + cw) / 2.0;
                b1 = -(1.0 + cw);
                b2 = (1.0 + cw) / 2.0;
                a0 = 1.0 + alpha;
                a1 = -2.0 * cw;
                a2 = 1.0 - alpha;
            }
            return { b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 };
        }

        void applyCoeffs (LoudnessMatcher::Biquad& bq, const Coeffs& c)
        {
            bq.b0 = c.b0; bq.b1 = c.b1; bq.b2 = c.b2; bq.a1 = c.a1; bq.a2 = c.a2;
        }

        constexpr double kShelfF0 = 1681.9744509555319;
        constexpr double kShelfGainDb = 3.99984385397;
        constexpr double kShelfQ = 0.7071752369554196;
        constexpr double kHpF0 = 38.13547087602444;
        constexpr double kHpQ = 0.5003270373238773;
    }

    void LoudnessMatcher::prepare (double sampleRate)
    {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 1.0;
        applyCoeffs (wetShelf_, designBiquad (true, kShelfF0, kShelfQ, kShelfGainDb, sampleRate_));
        applyCoeffs (dryShelf_, designBiquad (true, kShelfF0, kShelfQ, kShelfGainDb, sampleRate_));
        applyCoeffs (wetHp_, designBiquad (false, kHpF0, kHpQ, 0.0, sampleRate_));
        applyCoeffs (dryHp_, designBiquad (false, kHpF0, kHpQ, 0.0, sampleRate_));

        subLen_ = std::max (1.0, std::round (0.1 * sampleRate_));
        wetWinRing_.assign (16, -120.0);
        dryWinRing_.assign (16, -120.0);
        subWinScratch_.assign (4, -120.0);
        tauCoeff_ = 1.0 - std::exp (-(kHopSize / sampleRate_) / kMatchTauSec);
        reset();
    }

    void LoudnessMatcher::reset()
    {
        wetShelf_.reset(); wetHp_.reset(); dryShelf_.reset(); dryHp_.reset();
        std::fill (wetWinRing_.begin(), wetWinRing_.end(), -120.0);
        std::fill (dryWinRing_.begin(), dryWinRing_.end(), -120.0);
        std::fill (subWinScratch_.begin(), subWinScratch_.end(), -120.0);
        wetSubSq_ = drySubSq_ = 0.0;
        subCount_ = 0; winIdx_ = 0; winCount_ = 0; winCounter_ = 0;
        matchDb_ = 0.0; holding_ = false; truePeakDb_ = -140.0;
    }

    void LoudnessMatcher::processSample (double wet, double dry) noexcept
    {
        const double kw = wetHp_.process (wetShelf_.process (wet));
        const double kd = dryHp_.process (dryShelf_.process (dry));
        wetSubSq_ += kw * kw;
        drySubSq_ += kd * kd;

        const double a = std::abs (wet);
        const double aDb = a > 1e-7 ? 20.0 * std::log10 (a) : -140.0;
        if (aDb > truePeakDb_)
            truePeakDb_ = aDb;

        if (++subCount_ >= static_cast<int> (subLen_))
        {
            const double wetDb = 10.0 * std::log10 (wetSubSq_ / subLen_ + 1e-12);
            const double dryDb = 10.0 * std::log10 (drySubSq_ / subLen_ + 1e-12);
            subWinScratch_[0] = subWinScratch_[1];
            subWinScratch_[1] = subWinScratch_[2];
            subWinScratch_[2] = subWinScratch_[3];
            subWinScratch_[3] = wetDb;

            wetSubSq_ = drySubSq_ = 0.0;
            subCount_ = 0;

            // Every 4 sub-blocks (400 ms) commit a window.
            if (++winCounter_ >= 4)
            {
                winCounter_ = 0;
                double sum = 0.0;
                for (double v : subWinScratch_) sum += v;
                const double winDb = sum / 4.0;
                wetWinRing_[static_cast<size_t> (winIdx_)] = winDb;
                dryWinRing_[static_cast<size_t> (winIdx_)] = dryDb;
                winIdx_ = (winIdx_ + 1) % static_cast<int> (wetWinRing_.size());
                if (winCount_ < static_cast<int> (wetWinRing_.size()))
                    ++winCount_;
            }

            double wetLevel = 0.0, dryLevel = 0.0;
            const bool wetOk = gatedRingMean (wetWinRing_.data(), winCount_, wetLevel);
            const bool dryOk = gatedRingMean (dryWinRing_.data(), winCount_, dryLevel);

            if (wetOk && dryOk)
            {
                holding_ = false;
                double target = wetLevel - dryLevel;
                if (target > kMatchLimitDb) target = kMatchLimitDb;
                else if (target < -kMatchLimitDb) target = -kMatchLimitDb;
                matchDb_ += (target - matchDb_) * tauCoeff_;
            }
            else
            {
                holding_ = true;   // gated block: freeze the matcher
            }
        }
    }

    bool LoudnessMatcher::gatedRingMean (const double* ringDb, int count, double& outDb)
    {
        double s1 = 0.0; int c1 = 0;
        for (int i = 0; i < count; ++i)
        {
            const double v = ringDb[i];
            if (v > kGateAbsDb) { s1 += std::pow (10.0, v / 10.0); ++c1; }
        }
        if (c1 == 0)
            return false;
        const double mean1 = 10.0 * std::log10 (s1 / c1);

        double s2 = 0.0; int c2 = 0;
        for (int i = 0; i < count; ++i)
        {
            const double v = ringDb[i];
            if (v > kGateAbsDb && v > mean1 - kGateRelLu) { s2 += std::pow (10.0, v / 10.0); ++c2; }
        }
        if (c2 == 0)
            return false;
        outDb = 10.0 * std::log10 (s2 / c2);
        return true;
    }

    double LoudnessMatcher::measureLufs (const float* left, const float* right, int n, double sampleRate)
    {
        if (n <= 0)
            return -70.0;

        const auto s1 = designBiquad (true, kShelfF0, kShelfQ, kShelfGainDb, sampleRate);
        const auto s2 = designBiquad (false, kHpF0, kHpQ, 0.0, sampleRate);
        Biquad fl1, fl2, fr1, fr2;
        applyCoeffs (fl1, s1); applyCoeffs (fl2, s2);
        applyCoeffs (fr1, s1); applyCoeffs (fr2, s2);

        std::vector<double> kL (static_cast<size_t> (n)), kR (static_cast<size_t> (n));
        for (int i = 0; i < n; ++i)
        {
            kL[static_cast<size_t> (i)] = fl2.process (fl1.process (left[i]));
            kR[static_cast<size_t> (i)] = fr2.process (fr1.process (right[i]));
        }

        const int blockSamples = static_cast<int> (std::lround (0.4 * sampleRate));
        const int hop = static_cast<int> (std::lround (0.1 * sampleRate));
        if (n < blockSamples)
        {
            double s = 0.0;
            for (int i = 0; i < n; ++i)
                s += kL[static_cast<size_t> (i)] * kL[static_cast<size_t> (i)] + kR[static_cast<size_t> (i)] * kR[static_cast<size_t> (i)];
            return -0.691 + 10.0 * std::log10 (std::max (1e-12, s / n));
        }

        std::vector<double> energies;
        for (int start = 0; start + blockSamples <= n; start += hop)
        {
            double s = 0.0;
            for (int i = start; i < start + blockSamples; ++i)
                s += kL[static_cast<size_t> (i)] * kL[static_cast<size_t> (i)] + kR[static_cast<size_t> (i)] * kR[static_cast<size_t> (i)];
            energies.push_back (s / blockSamples);
        }

        auto loudness = [](double z) { return -0.691 + 10.0 * std::log10 (std::max (1e-12, z)); };

        double s1sum = 0.0; int c1 = 0;
        for (double z : energies)
            if (loudness (z) > -70.0) { s1sum += z; ++c1; }
        if (c1 == 0)
            return -70.0;
        const double rel = loudness (s1sum / c1) - 10.0;

        double s2sum = 0.0; int c2 = 0;
        for (double z : energies)
            if (loudness (z) > rel) { s2sum += z; ++c2; }
        if (c2 == 0)
            return -70.0;
        return loudness (s2sum / c2);
    }
}
