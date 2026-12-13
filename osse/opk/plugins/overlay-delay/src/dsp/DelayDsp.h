#pragma once


#include <algorithm>
#include <cmath>
#include <vector>
#include <cstdint>

namespace overlay::delay::dsp
{
    inline constexpr float kPi = 3.14159265358979323846f;
    inline constexpr float kTwoPi = 2.0f * kPi;
    inline constexpr double kPiD = 3.14159265358979323846;
    inline constexpr double kTwoPiD = 2.0 * kPiD;

    // Fractional delay ring with raw reverse read for the Reverse mode.
    class RingDelay
    {
    public:
        void prepare (int maxSamples)
        {
            size = std::max (8, maxSamples);
            buffer.assign ((size_t) size, 0.0f);
            writePos = 0;
            count = 0;
        }

        void reset() noexcept
        {
            std::fill (buffer.begin(), buffer.end(), 0.0f);
            writePos = 0;
            count = 0;
        }

        float read (float delaySamples) const noexcept
        {
            if (size <= 4)
                return 0.0f;

            // Integer part and fraction are split BEFORE wrapping. Wrapping a float
            // position (writePos - d + size) loses the fraction on long rings (the
            // float spacing near 400k samples is 1/32) and could even round up to
            // index == size (out of bounds): a delay a hair above an integer then
            // read almost nothing.
            const float d = std::clamp (delaySamples, 1.0f, (float) (size - 2));
            const int di = (int) d;
            const float f = d - (float) di;
            int i0 = writePos - di;          // x[n - di]
            if (i0 < 0) i0 += size;
            int i1 = i0 - 1;                 // x[n - di - 1]
            if (i1 < 0) i1 += size;
            return buffer[(size_t) i0] * (1.0f - f) + buffer[(size_t) i1] * f;
        }

        // Plays the most recently completed window [t0-D, t0-1] backwards.
        float readReverse (int delaySamples) const noexcept
        {
            if (size <= 4 || count == 0)
                return 0.0f;

            const int D = std::clamp (delaySamples, 1, std::max (1, size / 2 - 2));
            const std::int64_t t = count - 1;
            const std::int64_t t0 = (t / D) * D;
            std::int64_t r = 2 * t0 - 1 - t;

            if (r < 0)
                r = 0;

            return buffer[(size_t) (((std::uint64_t) r) % (std::uint64_t) size)];
        }

        void write (float x) noexcept
        {
            if (size <= 0)
                return;

            buffer[(size_t) writePos] = std::isfinite (x) ? std::clamp (x, -8.0f, 8.0f) : 0.0f;
            writePos = (writePos + 1) % size;
            ++count;
        }

    private:
        std::vector<float> buffer;
        int size { 0 };
        int writePos { 0 };
        std::int64_t count { 0 };
    };

    // Schroeder allpass used by the diffusion chain.
    class SchroederAllpass
    {
    public:
        void prepare (int maxSamples) { line.prepare (maxSamples); }
        void reset() noexcept { line.reset(); }
        void setGain (float g) noexcept { gain = std::clamp (g, 0.0f, 0.95f); }

        float process (float x, float delaySamples) noexcept
        {
            const float delayed = line.read (delaySamples);
            const float y = -gain * x + delayed;
            line.write (x + gain * y);
            return y;
        }

    private:
        RingDelay line;
        float gain { 0.0f };
    };

    // Single-sideband frequency shifter (windowed Hilbert FIR + quadrature
    // modulation). Shifts every partial by a fixed number of Hz.
    class FrequencyShifter
    {
    public:
        void prepare (double sampleRate)
        {
            sr = std::max (1.0, sampleRate);

            // A 127-tap windowed Hilbert FIR. The previous 31-tap (half=15)
            // filter left the image sideband only ~18 dB down; 127 taps pushes
            // it to ~60 dB for materially better single-sideband rejection.
            constexpr int half = 63;
            const int len = 2 * half + 1;
            h.assign ((size_t) len, 0.0f);
            hist.assign ((size_t) len, 0.0f);
            w = 0;

            for (int m = 1; m <= half; m += 2)
            {
                const float v = 2.0f / ((float) kPi * (float) m);
                h[(size_t) (half + m)] = v;
                h[(size_t) (half - m)] = -v;
            }

            for (int i = 0; i < len; ++i)
                h[(size_t) i] *= 0.5f - 0.5f
                    * std::cos (kTwoPi * (float) i / (float) (len - 1));

            theta = 0.0;
            setShiftHz (7.0f);
        }

        void reset() noexcept
        {
            std::fill (hist.begin(), hist.end(), 0.0f);
            w = 0;
            theta = 0.0;
        }

        void setShiftHz (float hz) noexcept
        {
            dTheta = 2.0 * kPiD * (double) hz / sr;
        }

        float process (float x) noexcept
        {
            const int len = (int) h.size();

            if (len < 3)
                return x;

            const int half = len / 2;
            hist[(size_t) w] = x;

            float q = 0.0f;

            for (int j = 0; j < len; ++j)
            {
                const int idx = (w - j + len) % len;
                q += h[(size_t) j] * hist[(size_t) idx];
            }

            const int idel = (w - half + len) % len;
            const float inPhase = hist[(size_t) idel];
            w = (w + 1) % len;

            const float out = inPhase * (float) std::cos (theta) - q * (float) std::sin (theta);
            theta += dTheta;

            if (theta > kTwoPiD)
                theta -= kTwoPiD;

            return out;
        }

    private:
        std::vector<float> h, hist;
        int w { 0 };
        double sr { 0.0 }, theta { 0.0 }, dTheta { 0.0 };
    };

    // Two-head granular pitch shifter. Real resampling of the delayed stream,
    // so the feedback loop shifts in pitch on every pass.
    class PitchShifter
    {
    public:
        void prepare (double sampleRate)
        {
            sr = std::max (1.0, sampleRate);
            window = std::max (64, (int) (sr * 0.020));
            size = std::max (window * 3, (int) (sr * 0.080));
            buffer.assign ((size_t) size, 0.0f);
            writePos = 0;
            phase = 0.0;
        }

        void reset() noexcept
        {
            std::fill (buffer.begin(), buffer.end(), 0.0f);
            writePos = 0;
            phase = 0.0;
        }

        void setRatio (float r) noexcept { ratio = std::clamp (r, 0.25f, 4.0f); }

        float process (float x) noexcept
        {
            if (size <= 0)
                return x;

            buffer[(size_t) writePos] = std::isfinite (x) ? x : 0.0f;
            writePos = (writePos + 1) % size;

            if (std::abs (ratio - 1.0f) < 1.0e-4f)
                return x;

            phase += 1.0 / (double) window;

            if (phase >= 1.0)
                phase -= 1.0;

            const double base = (double) window + 2.0;

            auto readAt = [&] (double p) noexcept
            {
                const double d = base + (1.0 - (double) ratio) * p * (double) window;
                // Bounded wrap (single fmod, no loop): terminates for any d,
                // even if the ring is shorter than the requested pitch window.
                double rp = std::fmod ((double) writePos - 1.0 - d, (double) size);
                if (rp < 0.0)
                    rp += (double) size;

                const int i0 = (int) rp % size;
                const int i1 = (i0 + 1) % size;
                const float f = (float) (rp - std::floor (rp));
                return buffer[(size_t) i0] * (1.0f - f) + buffer[(size_t) i1] * f;
            };

            auto tri = [] (double p) { return (float) (1.0 - std::abs (2.0 * p - 1.0)); };

            const double p1 = phase;
            double p2 = phase + 0.5;

            if (p2 >= 1.0)
                p2 -= 1.0;

            return tri (p1) * readAt (p1) + tri (p2) * readAt (p2);
        }

    private:
        std::vector<float> buffer;
        int size { 0 }, writePos { 0 }, window { 1024 };
        double sr { 0.0 }, phase { 0.0 };
        float ratio { 1.0f };
    };
}
