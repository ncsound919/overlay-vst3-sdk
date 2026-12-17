#pragma once
#include "../Compat.h"
#include "../Compat.h"
#include <array>
#include <cmath>

namespace overlay80::stringmodel {

enum class ResonatorMode { Low, Band, High, Bypass };

// Three parallel resonant bands, modelled on the reference "Upper Resonator"
// (Arturia Solina V): three synth filters in parallel over the ranges
// 60-300 Hz, 300-1500 Hz and 1500-7500 Hz, sharing one mode (LP/BP/HP/bypass)
// with per-band cutoff, resonance and gain.
//
// process() returns dry + wet; with every band at minimum gain (or Bypass)
// it is exactly transparent. RT-safe after prepare().
class Resonator
{
public:
    void prepare (double newSampleRate) noexcept
    {
        sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
        updateAll();
    }

    void reset() noexcept
    {
        for (auto& b : bands)
            b.filter.reset();
    }

    void setMode (ResonatorMode newMode) noexcept
    {
        mode = newMode;
        updateAll();
    }

    ResonatorMode getMode() const noexcept { return mode; }

    void setBand (int index, float cutoffHz, float resonance, float gainDb) noexcept
    {
        if (index < 0 || index >= (int) bands.size())
            return;

        auto& b = bands[(size_t) index];
        b.cutoffHz = cutoffHz;
        b.resonance = resonance;
        b.gainDb = gainDb;
        updateBand (index);
    }

    float process (float x) noexcept
    {
        if (mode == ResonatorMode::Bypass)
            return x;

        float wet = 0.0f;
        for (auto& b : bands)
            wet += b.filter.process (x);
        return x + wet;
    }

private:
    struct Biquad
    {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        float z1 = 0.0f, z2 = 0.0f;

        float process (float x) noexcept
        {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }

        void reset() noexcept { z1 = z2 = 0.0f; }

        void setLowPass (float freq, float q, float gain, double sampleRate) noexcept
        {
            const float w = juce::MathConstants<float>::twoPi * freq / (float) sampleRate;
            const float cosw = std::cos (w);
            const float alpha = std::sin (w) / (2.0f * juce::jmax (0.05f, q));
            const float a0 = 1.0f + alpha;

            b0 = ((1.0f - cosw) * 0.5f) * gain / a0;
            b1 = (1.0f - cosw) * gain / a0;
            b2 = b0;
            a1 = (-2.0f * cosw) / a0;
            a2 = (1.0f - alpha) / a0;
        }

        void setHighPass (float freq, float q, float gain, double sampleRate) noexcept
        {
            const float w = juce::MathConstants<float>::twoPi * freq / (float) sampleRate;
            const float cosw = std::cos (w);
            const float alpha = std::sin (w) / (2.0f * juce::jmax (0.05f, q));
            const float a0 = 1.0f + alpha;

            b0 = ((1.0f + cosw) * 0.5f) * gain / a0;
            b1 = -(1.0f + cosw) * gain / a0;
            b2 = b0;
            a1 = (-2.0f * cosw) / a0;
            a2 = (1.0f - alpha) / a0;
        }

        void setBandPass (float freq, float q, float gain, double sampleRate) noexcept
        {
            const float w = juce::MathConstants<float>::twoPi * freq / (float) sampleRate;
            const float cosw = std::cos (w);
            const float alpha = std::sin (w) / (2.0f * juce::jmax (0.05f, q));
            const float a0 = 1.0f + alpha;

            b0 = alpha * gain / a0;
            b1 = 0.0f;
            b2 = -alpha * gain / a0;
            a1 = (-2.0f * cosw) / a0;
            a2 = (1.0f - alpha) / a0;
        }
    };

    struct Band
    {
        Biquad filter;
        float cutoffHz = 300.0f;
        float resonance = 1.0f;
        float gainDb = 0.0f;
    };

    void updateBand (int index) noexcept
    {
        auto& b = bands[(size_t) index];
        const float gain = static_cast<float> (juce::Decibels::decibelsToGain (b.gainDb));
        const float nyquistLimited = juce::jmin (b.cutoffHz, (float) sampleRate * 0.45f);
        const float freq = juce::jmax (10.0f, nyquistLimited);

        switch (mode)
        {
            case ResonatorMode::Low:  b.filter.setLowPass  (freq, b.resonance, gain, sampleRate); break;
            case ResonatorMode::Band: b.filter.setBandPass (freq, b.resonance, gain, sampleRate); break;
            case ResonatorMode::High: b.filter.setHighPass (freq, b.resonance, gain, sampleRate); break;
            case ResonatorMode::Bypass: break;
        }
    }

    void updateAll() noexcept
    {
        for (int i = 0; i < (int) bands.size(); ++i)
            updateBand (i);
    }

    std::array<Band, 3> bands;
    ResonatorMode mode = ResonatorMode::Band;
    double sampleRate = 48000.0;
};

} // namespace overlay80::stringmodel
