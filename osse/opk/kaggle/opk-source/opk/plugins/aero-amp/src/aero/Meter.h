#pragma once

#include <atomic>
#include <algorithm>
#include <cmath>

namespace aero::dsp
{
    class Meter
    {
    public:
        void processSample(float inputL, float inputR, float outputL, float outputR) noexcept
        {
            inPeakL_ = std::max(inPeakL_, std::abs(inputL));
            inPeakR_ = std::max(inPeakR_, std::abs(inputR));
            outPeakL_ = std::max(outPeakL_, std::abs(outputL));
            outPeakR_ = std::max(outPeakR_, std::abs(outputR));
        }

        void updateReadouts() noexcept
        {
            inL.store(inPeakL_);
            inR.store(inPeakR_);
            outL.store(outPeakL_);
            outR.store(outPeakR_);

            // Decay peak hold
            inPeakL_ *= 0.90f;
            inPeakR_ *= 0.90f;
            outPeakL_ *= 0.90f;
            outPeakR_ *= 0.90f;
        }

        void reset() noexcept
        {
            inPeakL_ = inPeakR_ = outPeakL_ = outPeakR_ = 0.0f;
            inL.store (0.0f);
            inR.store (0.0f);
            outL.store (0.0f);
            outR.store (0.0f);
        }

        float getInputPeakL()  const noexcept { return inL.load(); }
        float getInputPeakR()  const noexcept { return inR.load(); }
        float getOutputPeakL() const noexcept { return outL.load(); }
        float getOutputPeakR() const noexcept { return outR.load(); }

    private:
        float inPeakL_ { 0.0f }, inPeakR_ { 0.0f };
        float outPeakL_ { 0.0f }, outPeakR_ { 0.0f };

        std::atomic<float> inL { 0.0f }, inR { 0.0f };
        std::atomic<float> outL { 0.0f }, outR { 0.0f };
    };
}
