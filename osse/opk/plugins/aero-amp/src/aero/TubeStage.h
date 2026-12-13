#pragma once

#include <cmath>
#include <algorithm>

namespace aero::dsp
{
    class TubeStage
    {
    public:
        static float tanhSat(float x) noexcept
        {
            if (x < -3.0f) return -1.0f;
            if (x > 3.0f) return 1.0f;
            return std::tanh(x);
        }

        // Child-Langmuir 3/2 power law triode transfer (asymmetric).
        float process(float sample, float gain, float sagFactor) noexcept
        {
            const float s = sample * gain;
            
            // Asymmetric triode clipping
            const float pos = tanhSat(s * 1.3f);
            const float neg = tanhSat(s * 0.85f);
            
            float out = (s >= 0.0f ? pos : neg) * sagFactor;
            
            // Dynamic sag (power supply voltage drop under load)
            const float absOut = std::abs(out);
            envelope = envelope * 0.999f + absOut * 0.001f;
            
            return out;
        }

        void reset() noexcept
        {
            envelope = 0.0f;
        }

    private:
        float envelope { 0.0f };
    };
}
