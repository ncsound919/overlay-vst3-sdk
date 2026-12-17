#include "MaskingModel.h"

#include <cmath>

namespace supalevel::dsp
{
    void MaskingModel::prepare (double sampleRate, const BarkModel& bark)
    {
        bark_ = &bark;
        const double hopSec = kHopSize / sampleRate;
        maskRelease_ = std::exp (-hopSec / kMaskReleaseSec);
        bandLin_.assign (static_cast<size_t> (kNumBands), 1e-12);
        maskedDb_.assign (static_cast<size_t> (kNumBands), -120.0);
    }

    void MaskingModel::compute (const double* mag,
                                double* bandThreshDbInOut,
                                double* bandRawDbOut,
                                double* threshDbOut) const
    {
        const int* binToBand = bark_->binToBand();

        for (int b = 0; b < kNumBands; ++b)
            bandLin_[static_cast<size_t> (b)] = 1e-12;
        for (int k = 0; k < kNumBins; ++k)
            bandLin_[static_cast<size_t> (binToBand[k])] += mag[k] * mag[k];

        for (int b = 0; b < kNumBands; ++b)
            bandRawDbOut[b] = 10.0 * std::log10 (bandLin_[static_cast<size_t> (b)] + 1e-12);

        for (int t = 0; t < kNumBands; ++t)
        {
            double sum = 0.0;
            for (int m = 0; m < kNumBands; ++m)
                sum += bandLin_[static_cast<size_t> (m)] * bark_->spreadGain (m, t);
            maskedDb_[static_cast<size_t> (t)] = 10.0 * std::log10 (sum + 1e-12);
        }

        for (int t = 0; t < kNumBands; ++t)
        {
            const double v = maskedDb_[static_cast<size_t> (t)];
            const double coeff = v > bandThreshDbInOut[t] ? kMaskAttackCoeff : maskRelease_;
            bandThreshDbInOut[t] += (v - bandThreshDbInOut[t]) * coeff;
        }

        for (int k = 0; k < kNumBins; ++k)
            threshDbOut[k] = bandThreshDbInOut[binToBand[k]] - kThreshOffsetDb;
    }
}
