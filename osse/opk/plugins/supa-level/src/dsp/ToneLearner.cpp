#include "ToneLearner.h"

#include <cmath>

namespace supalevel::dsp
{
    void ToneLearner::prepare (double sampleRate, int channels, const BarkModel& bark)
    {
        bark_ = &bark;
        const double hopSec = kHopSize / sampleRate;
        coeffUp_ = 1.0 - std::exp (-hopSec / kToneTauSec);
        coeffDn_ = coeffUp_ * kTonePctRatio;

        const int n = channels < 1 ? 1 : channels;
        toneDb_.assign (static_cast<size_t> (n), std::vector<double> (kNumBands, -120.0));
        init_.assign (static_cast<size_t> (n), 0);
        gainScratch_.assign (static_cast<size_t> (kNumBands), 0.0);
    }

    void ToneLearner::reset()
    {
        for (auto& t : toneDb_)
            std::fill (t.begin(), t.end(), -120.0);
        std::fill (init_.begin(), init_.end(), 0);
    }

    void ToneLearner::update (int channel, const double* bandRawDb, double engage, double* toneBinDbOut)
    {
        if (channel < 0 || channel >= static_cast<int> (toneDb_.size()))
            return;

        auto& tone = toneDb_[static_cast<size_t> (channel)];
        if (! init_[static_cast<size_t> (channel)])
        {
            for (int b = 0; b < kNumBands; ++b)
                tone[static_cast<size_t> (b)] = bandRawDb[b];
            init_[static_cast<size_t> (channel)] = 1;
        }

        for (int b = 0; b < kNumBands; ++b)
        {
            const double raw = bandRawDb[b];
            tone[static_cast<size_t> (b)] += (raw - tone[static_cast<size_t> (b)])
                                           * (raw > tone[static_cast<size_t> (b)] ? coeffUp_ : coeffDn_);
            double pull = -(raw - tone[static_cast<size_t> (b)]) * kToneSlope;
            if (pull > kToneMaxDb) pull = kToneMaxDb;
            else if (pull < -kToneMaxDb) pull = -kToneMaxDb;
            gainScratch_[static_cast<size_t> (b)] = pull * engage;
        }

        const int* binToBand = bark_->binToBand();
        for (int k = 0; k < kNumBins; ++k)
            toneBinDbOut[k] = gainScratch_[static_cast<size_t> (binToBand[k])];
    }

    double ToneLearner::toneMean (const double* toneBinDb, const double* mag) const
    {
        double num = 0.0, den = 0.0;
        for (int k = 0; k < kNumBins; ++k)
        {
            const double w = mag[k] * mag[k];
            num += toneBinDb[k] * w;
            den += w;
        }
        return den > 1e-12 ? num / den : 0.0;
    }
}
