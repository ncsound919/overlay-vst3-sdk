#pragma once

// Small, allocation-free DSP toolkit shared by the Overlay 80 port. The
// JUCE-free subset of the source plugin's ChordStudio DSP is kept verbatim
// (algorithms and tuning unchanged); only the JUCE editor helpers were
// dropped and the scalar helpers re-expressed with the standard library.

#include <algorithm>
#include <cmath>
#include <vector>

namespace csdsp
{
inline float dbToGain (float db) noexcept { return std::pow (10.0f, db * 0.05f); }
inline float gainToDb (float g) noexcept { return 20.0f * std::log10 (std::max (1.0e-6f, g)); }
inline float clamp01 (float v) noexcept { return std::clamp (v, 0.0f, 1.0f); }

// ---------------------------------------------------------------- filters
struct Biquad
{
    enum class Type { lowpass, highpass, bandpass, peak, lowshelf, highshelf };

    void set (Type t, double sr, double freq, double q, double gainDb = 0.0) noexcept
    {
        freq = std::clamp (freq, 10.0, sr * 0.49);
        q = std::max (0.05, q);
        const double w = 2.0 * 3.14159265358979323846 * freq / sr;
        const double cw = std::cos (w), sw = std::sin (w);
        const double alpha = sw / (2.0 * q);
        const double A = std::pow (10.0, gainDb / 40.0);
        double nb0 = 1, nb1 = 0, nb2 = 0, na0 = 1, na1 = 0, na2 = 0;

        switch (t)
        {
            case Type::lowpass:
                nb0 = (1 - cw) * 0.5; nb1 = 1 - cw; nb2 = nb0;
                na0 = 1 + alpha; na1 = -2 * cw; na2 = 1 - alpha; break;
            case Type::highpass:
                nb0 = (1 + cw) * 0.5; nb1 = -(1 + cw); nb2 = nb0;
                na0 = 1 + alpha; na1 = -2 * cw; na2 = 1 - alpha; break;
            case Type::bandpass:
                nb0 = alpha; nb1 = 0; nb2 = -alpha;
                na0 = 1 + alpha; na1 = -2 * cw; na2 = 1 - alpha; break;
            case Type::peak:
                nb0 = 1 + alpha * A; nb1 = -2 * cw; nb2 = 1 - alpha * A;
                na0 = 1 + alpha / A; na1 = -2 * cw; na2 = 1 - alpha / A; break;
            case Type::lowshelf:
            {
                const double s = 2.0 * std::sqrt (A) * alpha;
                nb0 = A * ((A + 1) - (A - 1) * cw + s);
                nb1 = 2 * A * ((A - 1) - (A + 1) * cw);
                nb2 = A * ((A + 1) - (A - 1) * cw - s);
                na0 = (A + 1) + (A - 1) * cw + s;
                na1 = -2 * ((A - 1) + (A + 1) * cw);
                na2 = (A + 1) + (A - 1) * cw - s;
                break;
            }
            case Type::highshelf:
            {
                const double s = 2.0 * std::sqrt (A) * alpha;
                nb0 = A * ((A + 1) + (A - 1) * cw + s);
                nb1 = -2 * A * ((A - 1) + (A + 1) * cw);
                nb2 = A * ((A + 1) + (A - 1) * cw - s);
                na0 = (A + 1) - (A - 1) * cw + s;
                na1 = 2 * ((A - 1) - (A + 1) * cw);
                na2 = (A + 1) - (A - 1) * cw - s;
                break;
            }
        }

        b0 = (float) (nb0 / na0); b1 = (float) (nb1 / na0); b2 = (float) (nb2 / na0);
        a1 = (float) (na1 / na0); a2 = (float) (na2 / na0);
    }

    float process (float x) noexcept
    {
        const float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x; y2 = y1; y1 = y;
        return y;
    }

    void reset() noexcept { x1 = x2 = y1 = y2 = 0.0f; }

    float b0 { 1 }, b1 { 0 }, b2 { 0 }, a1 { 0 }, a2 { 0 };
    float x1 { 0 }, x2 { 0 }, y1 { 0 }, y2 { 0 };
};

// Single pole high pass, the workhorse for "remove the mud" duties.
struct OnePoleHP
{
    void set (double sr, double freq) noexcept
    {
        const double rc = 1.0 / (2.0 * 3.14159265358979323846 * std::max (1.0, freq));
        alpha = (float) (rc / (rc + 1.0 / sr));
    }

    float process (float x) noexcept
    {
        const float y = alpha * (yPrev + x - xPrev);
        xPrev = x; yPrev = y;
        return y;
    }

    void reset() noexcept { xPrev = yPrev = 0.0f; }
    float alpha { 0.99f }, xPrev { 0 }, yPrev { 0 };
};

// ----------------------------------------------------------------- delay
struct DelayLine
{
    void prepare (int maxSamples)
    {
        buffer.assign ((std::size_t) std::max (4, maxSamples), 0.0f);
        writePos = 0;
    }

    void clear() noexcept { std::fill (buffer.begin(), buffer.end(), 0.0f); }

    void write (float x) noexcept
    {
        buffer[(std::size_t) writePos] = x;
        if (++writePos >= (int) buffer.size()) writePos = 0;
    }

    float readFrac (float delaySamples) const noexcept
    {
        const int size = (int) buffer.size();
        delaySamples = std::clamp (delaySamples, 1.0f, (float) size - 2.0f);
        float readPos = (float) writePos - delaySamples;
        while (readPos < 0.0f) readPos += (float) size;
        const int i0 = (int) readPos;
        const float frac = readPos - (float) i0;
        const int i1 = (i0 + 1) % size;
        return buffer[(std::size_t) i0] + frac * (buffer[(std::size_t) i1] - buffer[(std::size_t) i0]);
    }

    int size() const noexcept { return (int) buffer.size(); }

    std::vector<float> buffer;
    int writePos { 0 };
};

// Schroeder allpass, used for input diffusion.
struct Allpass
{
    void prepare (int len)
    {
        buffer.assign ((std::size_t) std::max (16, len), 0.0f);
        pos = 0;
    }

    void clear() noexcept { std::fill (buffer.begin(), buffer.end(), 0.0f); }

    float process (float x, float g) noexcept
    {
        // Schroeder allpass: y[n] = -g*w[n] + w[n-N] with w[n] = x[n] + g*w[n-N].
        const float delayed = buffer[(std::size_t) pos];
        const float w = x + g * delayed;
        buffer[(std::size_t) pos] = w;
        if (++pos >= (int) buffer.size()) pos = 0;
        return delayed - g * w;
    }

    std::vector<float> buffer;
    int pos { 0 };
};

// ------------------------------------------------------------ waveshapes
enum class Drive { tube, tanh, hardClip, fold };

inline float softClip (float x, float drive, Drive type) noexcept
{
    if (drive <= 0.001f) return x;
    const float g = 1.0f + drive * 4.0f;
    float y = x * g;

    switch (type)
    {
        case Drive::tube: y = ((y >= 0.0f) ? 1.0f - std::exp (-y) : -(1.0f - std::exp (y))) / g; break;
        case Drive::tanh: y = std::tanh (y) / g; break;
        case Drive::hardClip: { const float t = std::max (0.05f, 1.0f - drive * 0.7f); y = std::clamp (y, -t, t) / t; break; }
        case Drive::fold: { if (y > 1.0f) y = 2.0f - y; if (y < -1.0f) y = -2.0f - y; y = std::sin (y * 1.5707963267948966f); break; }
    }

    return x * (1.0f - drive * 0.6f) + y * (drive * 0.6f);
}

// Quantiser with sample-and-hold rate reduction (the lo-fi block).
struct BitCrusher
{
    void set (float bits, float reduction) noexcept
    {
        step = std::pow (2.0f, std::clamp (bits, 1.0f, 16.0f)) * 0.5f;
        hold = std::max (1, (int) std::lround (std::clamp (reduction, 1.0f, 16.0f)));
    }

    float process (float x) noexcept
    {
        if (--counter <= 0) { counter = hold; held = std::round (x * step) / step; }
        return held;
    }

    void reset() noexcept { counter = 0; held = 0.0f; }
    float step { 1024.0f }, held { 0.0f };
    int hold { 1 }, counter { 0 };
};

struct EnvFollower
{
    void set (double sr, double attackMs, double releaseMs) noexcept
    {
        aCoef = (float) std::exp (-1.0 / (sr * std::max (0.1, attackMs) * 0.001));
        rCoef = (float) std::exp (-1.0 / (sr * std::max (0.1, releaseMs) * 0.001));
    }

    float process (float x) noexcept
    {
        const float rect = std::abs (x);
        const float c = (rect > env) ? aCoef : rCoef;
        env = rect + c * (env - rect);
        return env;
    }

    void reset() noexcept { env = 0.0f; }
    float env { 0.0f }, aCoef { 0.9f }, rCoef { 0.999f };
};

// ------------------------------------------------------------- utilities
// Offline onset detection, ported from the Chop Station slice finder.
// Returns slice start positions in samples, always beginning with 0.
inline std::vector<int> detectSlices (const float* data, int numSamples, double sampleRate,
                                      float sensitivity, float minDistanceSec)
{
    std::vector<int> slices { 0 };
    if (data == nullptr || numSamples <= 0) return slices;

    const float frameSec = 0.01f;
    const int frameSize = std::max (1, (int) (sampleRate * frameSec));
    const int numFrames = numSamples / frameSize;
    if (numFrames < 4) return slices;

    std::vector<float> energy ((std::size_t) numFrames, 0.0f);
    for (int f = 0; f < numFrames; ++f)
    {
        float sum = 0.0f;
        const int offset = f * frameSize;
        for (int i = 0; i < frameSize; ++i) { const float v = data[offset + i]; sum += v * v; }
        energy[(std::size_t) f] = std::sqrt (sum / (float) frameSize);
    }

    std::vector<float> flux ((std::size_t) numFrames, 0.0f);
    float maxFlux = 0.0f;
    for (int f = 1; f < numFrames; ++f)
    {
        const float d = energy[(std::size_t) f] - energy[(std::size_t) f - 1];
        flux[(std::size_t) f] = d > 0.0f ? d : 0.0f;
        maxFlux = std::max (maxFlux, flux[(std::size_t) f]);
    }

    if (maxFlux <= 0.0f) return slices;

    const float threshold = maxFlux * (1.0f - clamp01 (sensitivity) * 0.8f);
    const int minFrames = std::max (1, (int) (minDistanceSec / frameSec));
    int last = 0;

    for (int f = 2; f < numFrames - 1; ++f)
    {
        if (flux[(std::size_t) f] > threshold
            && flux[(std::size_t) f] >= flux[(std::size_t) f - 1]
            && flux[(std::size_t) f] >= flux[(std::size_t) f + 1]
            && (f - last) >= minFrames)
        {
            int pos = f * frameSize;
            const int win = (int) (sampleRate * 0.01);
            const int lo = std::max (0, pos - win), hi = std::min (numSamples - 2, pos + win);
            for (int i = lo; i < hi; ++i)
                if ((data[i] >= 0.0f) != (data[i + 1] >= 0.0f)) { pos = i; break; }

            if (! slices.empty() && pos - slices.back() < (int) (sampleRate * 0.02)) continue;
            slices.push_back (pos);
            last = f;
        }
    }

    return slices;
}
} // namespace csdsp
