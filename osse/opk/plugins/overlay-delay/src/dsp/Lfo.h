#pragma once

#include <cmath>
#include <cstdint>

namespace fx
{
    // Low-frequency oscillator with selectable shape. Bipolar output in [-1, 1].
    class Lfo
    {
    public:
        enum class Wave { sine, triangle, sawUp, sawDown, square, sampleHold };

        void prepare (double sampleRate) noexcept { sr = sampleRate > 0.0 ? sampleRate : 48000.0; reset(); }

        void reset() noexcept { phase = 0.0; hold = 0.0f; }

        void setRate (float hz) noexcept { rate = hz < 0.0f ? 0.0f : hz; }
        void setWave (Wave w) noexcept { wave = w; }
        void setPhase (double p) noexcept { phase = p - std::floor (p); }

        // Constant offset (cycles) added when reading the shape. Unlike setPhase it does not
        // touch the running phase, so it is safe to call every block: a stereo pair keeps
        // R locked at a fixed offset from L without restarting either LFO.
        void setPhaseOffset (double p) noexcept { phaseOffset = p - std::floor (p); }

        float process() noexcept
        {
            const auto v = value();

            if (rate > 0.0f)
            {
                phase += (double) rate / sr;

                if (phase >= 1.0)
                {
                    phase -= std::floor (phase);
                    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
                    hold = (rng / (float) 0xFFFFFFFFu) * 2.0f - 1.0f;
                }
            }

            return v;
        }

    private:
        float value() const noexcept
        {
            auto ph = phase + phaseOffset;
            ph -= std::floor (ph);
            const auto p = (float) ph;

            switch (wave)
            {
                case Wave::triangle:   return 4.0f * std::fabs (p - 0.5f) - 1.0f;
                case Wave::sawUp:      return 2.0f * p - 1.0f;
                case Wave::sawDown:    return 1.0f - 2.0f * p;
                case Wave::square:     return p < 0.5f ? 1.0f : -1.0f;
                case Wave::sampleHold: return hold;
                case Wave::sine:
                default:               return std::sin (2.0f * 3.14159265f * p);
            }
        }

        double sr { 48000.0 };
        double phase { 0.0 };
        double phaseOffset { 0.0 };
        float rate { 1.0f };
        float hold { 0.0f };
        Wave wave { Wave::sine };
        std::uint32_t rng { 0x1234567u };
    };

    // First-order all-pass, used to build phasers.
    class AllPass1
    {
    public:
        void setFrequency (double sampleRate, double freq) noexcept
        {
            const auto t = std::tan (3.14159265358979 * freq / sampleRate);
            a = (float) ((t - 1.0) / (t + 1.0));
        }

        void reset() noexcept { z = 0.0f; }

        float process (float x) noexcept
        {
            const auto y = a * x + z;
            z = x - a * y;
            return y;
        }

    private:
        float a { 0.0f }, z { 0.0f };
    };
}
