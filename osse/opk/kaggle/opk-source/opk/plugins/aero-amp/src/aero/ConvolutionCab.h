#pragma once

#include "ToneStack.h"
#include <vector>
#include <string>

namespace aero::dsp
{
    class ConvolutionCab
    {
    public:
        enum class CabType
        {
            B15_1x15 = 0,
            SVT_8x10,
            Tweed_4x10,
            Cab1960_4x12,
            Twin_2x12,
            Bypass
        };

        void prepare(double sampleRate)
        {
            sr = static_cast<float>(sampleRate);
            reset();
        }

        void reset()
        {
            cabFilterL.reset();
            cabFilterR.reset();
        }

        void setCab(CabType cab)
        {
            currentCab = cab;
            float cutoff = 4500.0f;

            switch (cab)
            {
                case CabType::B15_1x15:     cutoff = 3200.0f; break;
                case CabType::SVT_8x10:     cutoff = 3800.0f; break;
                case CabType::Tweed_4x10:   cutoff = 5000.0f; break;
                case CabType::Cab1960_4x12: cutoff = 4400.0f; break;
                case CabType::Twin_2x12:    cutoff = 5800.0f; break;
                case CabType::Bypass:       return;
            }

            cabFilterL.setCoefficients(Biquad::Type::lowpass, cutoff, 0.707f, 0.0f, sr);
            cabFilterR.setCoefficients(Biquad::Type::lowpass, cutoff, 0.707f, 0.0f, sr);
        }

        void processStereo(float& sL, float& sR) noexcept
        {
            if (currentCab == CabType::Bypass) return;

            sL = cabFilterL.processSample(sL);
            sR = cabFilterR.processSample(sR);
        }

    private:
        Biquad cabFilterL, cabFilterR;
        CabType currentCab { CabType::B15_1x15 };
        float sr { 0.0f };
    };
}
