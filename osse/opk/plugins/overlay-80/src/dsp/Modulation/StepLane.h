#pragma once
#include "../Compat.h"
#include <array>
#include <cmath>
#include "../State/PresetSchema.h"
#include "ModulationTypes.h"

namespace overlay80::mod {

class StepLanePlayer
{
public:
    void setLane (AutomationLane l)
    {
        lane = std::move (l);
    }

    const AutomationLane& getLane() const noexcept { return lane; }
    AutomationLane& getLane() noexcept { return lane; }

    // Returns normalized 0..1 value for current block.
    float processBlock (const ModContext& ctx) noexcept
    {
        if (! lane.enabled)
        {
            current = 0.0f;
            currentStep = -1;
            return current;
        }

        const int stepCount = 16;
        int step = 0;

        if (ctx.hasTransport)
        {
            const double qnPerStep = rateDivToQuarterNotes (lane.rateDiv);
            const double pos = juce::jmax (0.0, ctx.ppqPosition);
            step = ((int) std::floor (pos / juce::jmax (0.001, qnPerStep))) % stepCount;
        }
        else
        {
            // Free-running fallback when transport is unavailable.
            phaseSamples += (double) juce::jmax (1, ctx.blockSize);
            const double secondsPerStep = secondsPerStepFree (lane.rateDiv, ctx.bpm);
            const double samplesPerStep = juce::jmax (1.0, secondsPerStep * sampleRate);
            step = ((int) std::floor (phaseSamples / samplesPerStep)) % stepCount;
        }

        currentStep = (step + stepCount) % stepCount;
        const float raw = lane.steps[(size_t) currentStep];
        current = juce::jlimit (0.0f, 1.0f, raw / 100.0f);
        return current;
    }

    void setSampleRate (double sr) noexcept { sampleRate = sr > 0.0 ? sr : 44100.0; }
    void reset() noexcept { phaseSamples = 0.0; currentStep = -1; current = 0.0f; }

    float getCurrentValue() const noexcept { return current; } // 0..1
    int getCurrentStep() const noexcept { return currentStep; }

private:
    static double secondsPerStepFree (RateDiv div, double bpm) noexcept
    {
        const double beatsPerSec = juce::jmax (1.0, bpm) / 60.0;
        const double qn = rateDivToQuarterNotes (div);
        return qn / beatsPerSec;
    }

    AutomationLane lane;
    double sampleRate = 44100.0;
    double phaseSamples = 0.0;
    float current = 0.0f;
    int currentStep = -1;
};

} // namespace overlay80::mod
