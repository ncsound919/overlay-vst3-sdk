#include "BarkModel.h"

#include <cmath>

namespace supalevel::dsp
{
    namespace
    {
        const double kBarkEdges[25] = {
            0, 100, 200, 300, 400, 510, 630, 770, 920, 1080, 1270, 1480, 1720,
            2000, 2320, 2700, 3150, 3700, 4400, 5300, 6400, 7700, 9500, 12000, 15500
        };

        const double kPerceptQuiet[24] = {
            10, 7, 5, 3.5, 2.5, 1.8, 1.3, 0.9, 0.6, 0.4, 0.25, 0.1,
            0, -0.1, -0.2, -0.2, -0.2, -0.1, 0, 0.3, 0.8, 1.6, 3, 5
        };

        const double kPerceptLoud[24] = {
            3, 2.2, 1.6, 1.2, 0.9, 0.7, 0.5, 0.4, 0.3, 0.2, 0.1, 0.05,
            0, 0, 0, 0, 0, 0, 0, 0.1, 0.3, 0.6, 1.2, 2
        };
    }

    double BarkModel::barkEdgeHz (int i) const noexcept
    {
        if (i < 0) i = 0;
        if (i > 24) i = 24;
        return kBarkEdges[i];
    }

    void BarkModel::prepare (double sampleRate)
    {
        binToBand_.assign (static_cast<size_t> (kNumBins), 0);
        trimBinA_.assign (static_cast<size_t> (kNumBins), 0);
        trimBinB_.assign (static_cast<size_t> (kNumBins), 0);
        trimBinW_.assign (static_cast<size_t> (kNumBins), 0.0);
        centres_.assign (static_cast<size_t> (kNumBands), 0.0);
        perceptQuiet_.assign (kPerceptQuiet, kPerceptQuiet + kNumBands);
        perceptLoud_.assign (kPerceptLoud, kPerceptLoud + kNumBands);

        const double binHz = sampleRate / kFftSize;

        for (int k = 0; k < kNumBins; ++k)
        {
            const double f = k * binHz;
            int b = 0;
            while (b < kNumBands - 1 && f >= kBarkEdges[b + 1])
                ++b;
            binToBand_[static_cast<size_t> (k)] = b;
        }

        // Band centres: geometric mean of the band edges (top band -> Nyquist).
        for (int b = 0; b < kNumBands; ++b)
        {
            const double fLo = b == 0 ? 20.0 : kBarkEdges[b];
            const double fHi = b == kNumBands - 1 ? sampleRate * 0.5 : kBarkEdges[b + 1];
            centres_[static_cast<size_t> (b)] = std::sqrt (fLo * fHi);
        }

        for (int k = 0; k < kNumBins; ++k)
        {
            const double f = std::max (1.0, k * binHz);
            if (f <= centres_[0])
            {
                trimBinA_[k] = 0; trimBinB_[k] = 0; trimBinW_[k] = 0.0;
            }
            else if (f >= centres_[kNumBands - 1])
            {
                trimBinA_[k] = kNumBands - 1; trimBinB_[k] = kNumBands - 1; trimBinW_[k] = 0.0;
            }
            else
            {
                int j = 0;
                while (j < kNumBands - 2 && f > centres_[static_cast<size_t> (j + 1)])
                    ++j;
                trimBinA_[k] = j;
                trimBinB_[k] = j + 1;
                trimBinW_[k] = (std::log (f) - std::log (centres_[static_cast<size_t> (j)]))
                             / (std::log (centres_[static_cast<size_t> (j + 1)]) - std::log (centres_[static_cast<size_t> (j)]));
            }
        }

        // Schroeder spreading function as linear power gains.
        spreadLin_.assign (static_cast<size_t> (kNumBands * kNumBands), 0.0);
        for (int m = 0; m < kNumBands; ++m)
        {
            for (int t = 0; t < kNumBands; ++t)
            {
                const double d = t - m;
                const double x = d + 0.474;
                const double sDb = 15.81 + 7.5 * x - 17.5 * std::sqrt (1.0 + x * x);
                spreadLin_[static_cast<size_t> (m * kNumBands + t)] = std::pow (10.0, sDb / 10.0);
            }
        }
    }
}
