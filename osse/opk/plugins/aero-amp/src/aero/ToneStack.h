#pragma once

#include <cmath>
#include <algorithm>

namespace aero::dsp
{
    class Biquad
    {
    public:
        enum class Type
        {
            lowpass,
            highpass,
            peaking,
            lowshelf,
            highshelf
        };

        void setCoefficients(Type type, float freqHz, float q, float gainDb, float sampleRate)
        {
            const float w0 = 2.0f * 3.14159265358979323846f * freqHz / sampleRate;
            const float cosW0 = std::cos(w0);
            const float sinW0 = std::sin(w0);
            const float alpha = sinW0 / (2.0f * q);
            const float A = std::pow(10.0f, gainDb / 40.0f);

            float b0_raw = 1.0f, b1_raw = 0.0f, b2_raw = 0.0f;
            float a0_raw = 1.0f, a1_raw = 0.0f, a2_raw = 0.0f;

            switch (type)
            {
                case Type::lowpass:
                    b0_raw = (1.0f - cosW0) * 0.5f;
                    b1_raw = 1.0f - cosW0;
                    b2_raw = (1.0f - cosW0) * 0.5f;
                    a0_raw = 1.0f + alpha;
                    a1_raw = -2.0f * cosW0;
                    a2_raw = 1.0f - alpha;
                    break;

                case Type::highpass:
                    b0_raw = (1.0f + cosW0) * 0.5f;
                    b1_raw = -(1.0f + cosW0);
                    b2_raw = (1.0f + cosW0) * 0.5f;
                    a0_raw = 1.0f + alpha;
                    a1_raw = -2.0f * cosW0;
                    a2_raw = 1.0f - alpha;
                    break;

                case Type::peaking:
                    b0_raw = 1.0f + alpha * A;
                    b1_raw = -2.0f * cosW0;
                    b2_raw = 1.0f - alpha * A;
                    a0_raw = 1.0f + alpha / A;
                    a1_raw = -2.0f * cosW0;
                    a2_raw = 1.0f - alpha / A;
                    break;

                case Type::lowshelf:
                {
                    const float twoSqrtAAlpha = 2.0f * std::sqrt(A) * alpha;
                    b0_raw = A * ((A + 1.0f) - (A - 1.0f) * cosW0 + twoSqrtAAlpha);
                    b1_raw = 2.0f * A * ((A - 1.0f) - (A + 1.0f) * cosW0);
                    b2_raw = A * ((A + 1.0f) - (A - 1.0f) * cosW0 - twoSqrtAAlpha);
                    a0_raw = (A + 1.0f) + (A - 1.0f) * cosW0 + twoSqrtAAlpha;
                    a1_raw = -2.0f * ((A - 1.0f) + (A + 1.0f) * cosW0);
                    a2_raw = (A + 1.0f) + (A - 1.0f) * cosW0 - twoSqrtAAlpha;
                    break;
                }

                case Type::highshelf:
                {
                    const float twoSqrtAAlpha = 2.0f * std::sqrt(A) * alpha;
                    b0_raw = A * ((A + 1.0f) + (A - 1.0f) * cosW0 + twoSqrtAAlpha);
                    b1_raw = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cosW0);
                    b2_raw = A * ((A + 1.0f) + (A - 1.0f) * cosW0 - twoSqrtAAlpha);
                    a0_raw = (A + 1.0f) - (A - 1.0f) * cosW0 + twoSqrtAAlpha;
                    a1_raw = 2.0f * ((A - 1.0f) - (A + 1.0f) * cosW0);
                    a2_raw = (A + 1.0f) - (A - 1.0f) * cosW0 - twoSqrtAAlpha;
                    break;
                }
            }

            b0 = b0_raw / a0_raw;
            b1 = b1_raw / a0_raw;
            b2 = b2_raw / a0_raw;
            a1 = a1_raw / a0_raw;
            a2 = a2_raw / a0_raw;
        }

        void reset() noexcept
        {
            z1 = 0.0f;
            z2 = 0.0f;
        }

        float processSample(float x) noexcept
        {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            
            // FTZ denormal protection
            if (std::abs(z1) < 1e-15f) z1 = 0.0f;
            if (std::abs(z2) < 1e-15f) z2 = 0.0f;
            
            return y;
        }

    private:
        float b0 { 1.0f }, b1 { 0.0f }, b2 { 0.0f };
        float a1 { 0.0f }, a2 { 0.0f };
        float z1 { 0.0f }, z2 { 0.0f };
    };
}
