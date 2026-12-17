#pragma once
#include "../Compat.h"
#include <atomic>
#include <cmath>
#include <cstdint>
#include "../State/PresetSchema.h"
#include "ModulationTypes.h"

namespace overlay80::mod {

class Lfo
{
public:
    void setSampleRate (double sr) noexcept { sampleRate = sr > 0.0 ? sr : 44100.0; }

    // Full config (id/label included). Message thread only: it copies a string.
    void setConfig (const ModSourceConfig& c)
    {
        config = c;
        setNumbers (c.rate, c.phase, c.sync, (int) c.shape);
    }

    // The numbers the audio thread needs. Atomic, so the UI can write them
    // while the audio thread reads them.
    void setNumbers (float rate0to100, float phase0to100,
                     bool syncToTransportIn, int shapeIndex) noexcept
    {
        rateValue.store (juce::jlimit (0.0f, 100.0f, rate0to100), std::memory_order_relaxed);
        phaseOffsetValue.store (juce::jlimit (0.0f, 100.0f, phase0to100), std::memory_order_relaxed);
        syncToTransport.store (syncToTransportIn, std::memory_order_relaxed);
        shapeValue.store (juce::jlimit (0, 4, shapeIndex), std::memory_order_relaxed);
    }

    const ModSourceConfig& getConfig() const noexcept { return config; }

    float getRate() const noexcept { return rateValue.load (std::memory_order_relaxed); }
    float getPhase() const noexcept { return phaseOffsetValue.load (std::memory_order_relaxed); }
    bool getSync() const noexcept { return syncToTransport.load (std::memory_order_relaxed); }
    LfoShape getShape() const noexcept { return (LfoShape) shapeValue.load (std::memory_order_relaxed); }

    void reset (double phaseNorm = 0.0) noexcept
    {
        phase = juce::jlimit (0.0, 1.0, phaseNorm);
    }

    // Advance by one audio block and return current output (-1..+1). Audio thread.
    float processBlock (const ModContext& ctx) noexcept
    {
        const float rate = getRate();
        const float phase0to100 = getPhase();
        const bool synced = getSync();
        const auto shape = getShape();

        const double hz = frequencyHz (ctx, rate, synced);
        const double inc = hz / sampleRate * (double) juce::jmax (1, ctx.blockSize);

        if (synced && ctx.hasTransport)
        {
            // Lock phase to transport for deterministic sync.
            const double cycles = cyclesPerQuarterNote (rate) * ctx.ppqPosition;
            phase = wrap01 (cycles + (phase0to100 / 100.0));
        }
        else
        {
            phase = wrap01 (phase + inc);
        }

        currentValue = sample (shape, phase);
        return currentValue;
    }

    float getCurrentValue() const noexcept { return currentValue; }

    static float sample (LfoShape shape, double phase01) noexcept
    {
        const double p = wrap01 (phase01);
        switch (shape)
        {
            case LfoShape::Sine:
                return (float) std::sin (juce::MathConstants<double>::twoPi * p);
            case LfoShape::Tri:
                if (p < 0.25) return (float) (p * 4.0);
                if (p < 0.75) return (float) (2.0 - p * 4.0);
                return (float) (p * 4.0 - 4.0);
            case LfoShape::Saw:
                return (float) (p * 2.0 - 1.0);
            case LfoShape::Square:
                return p < 0.5 ? 1.0f : -1.0f;
            case LfoShape::SampleHold:
            {
                // Deterministic stepped pattern (matches UI feel, no random state needed).
                // For true S&H, replace with a seeded random held per step.
                constexpr float table[8] = { 0.85f, -0.65f, 0.25f, 0.95f, -0.35f, -0.9f, 0.55f, -0.1f };
                const int idx = ((int) std::floor (p * 8.0)) & 7;
                return table[idx];
            }
        }
        return 0.0f;
    }

private:
    double frequencyHz (const ModContext& ctx, float rate0to100, bool synced) const noexcept
    {
        const float rate = juce::jlimit (0.0f, 100.0f, rate0to100);
        if (synced)
        {
            // Sync: rate maps to musical divisions (slow->fast).
            // 0 = 8 bars, 100 = 1/32
            const double bpm = juce::jmax (1.0, ctx.bpm);
            const double beatsPerSec = bpm / 60.0;
            const double quarterNotes = syncQuarterNotesForRate (rate);
            const double seconds = juce::jmax (0.001, quarterNotes / beatsPerSec);
            return 1.0 / seconds;
        }

        // Free: 0.02 Hz .. 20 Hz exponential
        const double minHz = 0.02;
        const double maxHz = 20.0;
        return minHz * std::pow (maxHz / minHz, (double) rate / 100.0);
    }

    static double syncQuarterNotesForRate (float rate0to100) noexcept
    {
        // Piecewise musical mapping.
        if (rate0to100 < 12.5f) return 32.0; // 8 bars
        if (rate0to100 < 25.0f) return 16.0; // 4 bars
        if (rate0to100 < 37.5f) return 8.0;  // 2 bars
        if (rate0to100 < 50.0f) return 4.0;  // 1 bar
        if (rate0to100 < 62.5f) return 2.0;  // 1/2
        if (rate0to100 < 75.0f) return 1.0;  // 1/4
        if (rate0to100 < 87.5f) return 0.5;  // 1/8
        return 0.25;                          // 1/16
    }

    static double cyclesPerQuarterNote (float rate0to100) noexcept
    {
        const double qn = syncQuarterNotesForRate (rate0to100);
        return 1.0 / juce::jmax (0.001, qn);
    }

    static double wrap01 (double p) noexcept
    {
        p -= std::floor (p);
        if (p < 0.0) p += 1.0;
        return p;
    }

    ModSourceConfig config;
    std::atomic<float> rateValue { 28.0f };
    std::atomic<float> phaseOffsetValue { 0.0f };
    std::atomic<bool> syncToTransport { false };
    std::atomic<int> shapeValue { 0 };

    double sampleRate = 44100.0;
    double phase = 0.0;
    float currentValue = 0.0f;
};

} // namespace overlay80::mod
