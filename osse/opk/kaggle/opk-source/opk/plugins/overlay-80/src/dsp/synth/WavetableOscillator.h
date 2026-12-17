#pragma once

#include "Wavetable.h"
#include <array>
#include <cmath>

namespace overlay80::wt {

// Mipmapped wavetable oscillator with frame crossfade and phase warp.
// One instance per voice. The Wavetable it points at must outlive it and stay
// immutable while audio is running.
class WavetableOscillator
{
public:
    static constexpr int kWarpLutSize = 512;

    void prepare (double newSampleRate) noexcept
    {
        sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
        updateMip();
    }

    void reset (double phase01 = 0.0) noexcept
    {
        phase = phase01 - std::floor (phase01);
    }

    void setTable (const Wavetable* newTable) noexcept
    {
        table = newTable;
        updateMip();
    }

    // Sets the phase increment and re-selects the mip level.
    void setFrequency (float hz) noexcept
    {
        const double nyquistGuard = sampleRate * 0.45;
        const double f = juce::jlimit (0.0, nyquistGuard, (double) hz);
        phaseIncrement = f / sampleRate;
        updateMip();
    }

    void setPhaseIncrement (double cyclesPerSample) noexcept
    {
        phaseIncrement = juce::jlimit (-0.999, 0.999, cyclesPerSample);
        updateMip();
    }

    void updateMip() noexcept
    {
        currentMip = (bandLimit && table != nullptr)
                         ? mipForIncrement (*table, phaseIncrement)
                         : 0;
    }

    // Hardware-character switch: off plays mip 0 only, reproducing the
    // aliasing of the original PPG oscillator (which had no band-limiting).
    void setBandLimitEnabled (bool enabled) noexcept
    {
        bandLimit = enabled;
        updateMip();
    }

    bool isBandLimitEnabled() const noexcept { return bandLimit; }

    // 0..1 across the table's frames (UI subOrIndex / 100).
    void setFramePosition (float pos01) noexcept
    {
        framePosition = juce::jlimit (0.0f, 1.0f, pos01);
    }

    // -1..+1 phase warp (UI shapeOrFold < 50 maps to negative values).
    // Warp is a monotonic power curve so it does not add aliasing by itself.
    void setWarp (float amount) noexcept
    {
        const float clamped = juce::jlimit (-1.0f, 1.0f, amount);
        if (clamped == warpAmount)
            return;
        warpAmount = clamped;
        rebuildWarpLut();
    }

    float getNextSample() noexcept
    {
        float out = 0.0f;

        if (table != nullptr && ! table->isEmpty())
        {
            const float frameIndex = framePosition * (float) (table->getNumFrames() - 1);
            const int f0 = (int) frameIndex;
            const int f1 = juce::jmin (f0 + 1, table->getNumFrames() - 1);
            const float frac = frameIndex - (float) f0;
            const float warped = applyWarp ((float) phase);
            out = table->getSampleLinear (f0, f1, frac, currentMip, warped);
        }

        advance();        return out;
    }

    void advance() noexcept
    {
        phase += phaseIncrement;
        if (phase >= 1.0)      phase -= 1.0;
        else if (phase < 0.0)  phase += 1.0;
    }

    double getPhase() const noexcept { return phase; }
    int getCurrentMip() const noexcept { return currentMip; }
    double getPhaseIncrement() const noexcept { return phaseIncrement; }

private:
    // Guard is below Nyquist to leave headroom for linear interpolation error.
    static int mipForIncrement (const Wavetable& wavetable, double inc) noexcept
    {
        inc = std::abs (inc);
        if (inc < 1.0e-9)
            return 0;

        const double maxHarmonic = 0.45 / inc;
        int m = 0;
        while (m + 1 < wavetable.getNumMips()
               && (double) wavetable.getHarmonicLimit (m) > maxHarmonic)
            ++m;
        return m;
    }

    void rebuildWarpLut() noexcept
    {
        // k in [0.25, 4]: p^k bends the waveform asymmetrically (monotonic).
        const float k = std::exp2 (warpAmount * 2.0f);

        for (int i = 0; i <= kWarpLutSize; ++i)
        {
            const float x = (float) i / (float) kWarpLutSize;
            warpLut[(size_t) i] = (warpAmount == 0.0f || i == 0) ? x : std::pow (x, k);
        }
        warpLut[0] = 0.0f;
    }

    float applyWarp (float p01) const noexcept
    {
        if (warpAmount == 0.0f)
            return p01;

        const float pos = juce::jlimit (0.0f, 0.99999f, p01) * (float) kWarpLutSize;
        const int i0 = (int) pos;
        const float frac = pos - (float) i0;
        const float a = warpLut[(size_t) i0];
        const float b = warpLut[(size_t) juce::jmin (i0 + 1, kWarpLutSize)];
        return a + frac * (b - a);
    }

    const Wavetable* table = nullptr;
    double sampleRate = 48000.0;
    double phase = 0.0;
    double phaseIncrement = 0.0;
    int currentMip = 0;
    bool bandLimit = true;
    float framePosition = 0.0f; // 0..1 across frames
    float warpAmount = 0.0f;
    std::array<float, kWarpLutSize + 1> warpLut {};
};

} // namespace overlay80::wt
