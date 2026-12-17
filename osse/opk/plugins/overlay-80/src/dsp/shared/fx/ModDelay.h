#pragma once
#include "../../Compat.h"
#include <algorithm>
#include <cmath>

namespace fx
{
    // Stereo modulated delay used for chorus and flanger, with feedback.
    class ModDelay
    {
    public:
        void prepare (double sampleRate, float maxDelayMs)
        {
            sr = sampleRate > 0.0 ? sampleRate : 48000.0;
            const int maxSamples = (int) (maxDelayMs * 0.001 * sr) + 8;
            line.setMaximumDelayInSamples (maxSamples);
            line.prepare ({ sr, 512, 2 });
            reset();
        }

        void reset() { line.reset(); sinceReset = 0; }

        // A modulated delay has no history at the start of playback, so the wet
        // path is silent for its first base+depth samples and then jumps to the
        // signal. With this set, the output stays dry until the line has filled
        // and then crossfades the wet path in over `ms`: continuous from sample
        // 0, no added latency, and the wet content is real audio by then.
        // 0 disables the handoff (chorus/flanger keep their behaviour).
        void setStartupFadeMs (float ms) noexcept { fadeSamples = juce::jmax (0, (int) (ms * 0.001f * (float) sr)); }

        void setTimeMs (float baseMs, float depthMs) noexcept
        {
            baseSamples = baseMs * 0.001f * (float) sr;
            depthSamples = depthMs * 0.001f * (float) sr;
        }

        void setFeedback (float fb) noexcept { feedback = juce::jlimit (-0.95f, 0.95f, fb); }
        void setMix (float m) noexcept { mix = juce::jlimit (0.0f, 1.0f, m); }

        // modL / modR are LFO values in [-1, 1].
        void process (float& l, float& r, float modL, float modR) noexcept
        {
            const auto dL = juce::jmax (1.0f, baseSamples + depthSamples * modL);
            const auto dR = juce::jmax (1.0f, baseSamples + depthSamples * modR);

            float wetGain = 1.0f;
            if (fadeSamples > 0)
            {
                // Real signal only reaches the read position after this many
                // written samples; before that the wet path is the zeroed line.
                const int filled = (int) std::ceil (baseSamples + depthSamples) + 2;
                if (sinceReset < filled)
                    wetGain = 0.0f;
                else if (sinceReset < filled + fadeSamples)
                    wetGain = (float) (sinceReset - filled) / (float) fadeSamples;
            }

            const auto wetL = line.popSample (0, dL, true);
            const auto wetR = line.popSample (1, dR, true);

            line.pushSample (0, l + wetL * feedback);
            line.pushSample (1, r + wetR * feedback);

            const auto wetMix = mix * wetGain;
            l = l * (1.0f - wetMix) + wetL * wetMix;
            r = r * (1.0f - wetMix) + wetR * wetMix;

            if (sinceReset < 0x40000000) ++sinceReset;
        }

    private:
        juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear> line;
        double sr { 48000.0 };
        float baseSamples { 0.0f }, depthSamples { 0.0f };
        float feedback { 0.0f }, mix { 0.0f };
        int fadeSamples { 0 }, sinceReset { 0 };
    };
}
