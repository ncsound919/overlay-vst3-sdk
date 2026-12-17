#pragma once

// Temporal-Delay's tape engine, vendored from
// Temporal-Delay/source/temporal-delay/Source/Dsp/DelayEngine.h so Overlay
// Delay stays self-contained. Csdsp.h (next to this header) supplies the
// minimal JUCE surface the engine uses.

#include "Csdsp.h"

namespace temporal
{
    struct Settings
    {
        float timeMs    { 375.0f };
        float feedback  { 0.42f };
        float diffusion { 0.25f };
        float pingPong  { 0.0f };
        float lowCut    { 90.0f };
        float highCut   { 9000.0f };
        float drive     { 0.15f };
        float wow       { 0.12f };
        float flutter   { 0.08f };
        float width     { 1.0f };
        float ducking   { 0.0f };
        float duckSpeed { 120.0f };
        float mix       { 0.3f };
        float outputDb  { 0.0f };
        double bpm      { 120.0 };
        bool  synced    { false };
        int   division  { 6 };

        // Config-relevant compare (everything except bpm, which is read live
        // from the playhead — see PluginProcessor::processBlock).
        bool equalsForConfig (const Settings& o) const noexcept
        {
            auto near = [] (float a, float b) noexcept {
                return std::abs (a - b) < (std::abs (a) > 1.0f ? std::abs (a) * 0.001f : 0.001f);
            };
            return near (timeMs, o.timeMs) && near (feedback, o.feedback)
                && near (diffusion, o.diffusion) && near (pingPong, o.pingPong)
                && near (lowCut, o.lowCut) && near (highCut, o.highCut)
                && near (drive, o.drive) && near (wow, o.wow) && near (flutter, o.flutter)
                && near (width, o.width) && near (ducking, o.ducking)
                && near (duckSpeed, o.duckSpeed) && near (mix, o.mix)
                && near (outputDb, o.outputDb)
                && synced == o.synced && division == o.division;
        }
    };

    // Tape-style stereo delay: fractional read with wow/flutter, diffusion in
    // the feedback path, ping-pong crossfeed, ducking and a mid/side width
    // stage. Delay time is smoothed, so changing it glides like tape.
    class Engine
    {
    public:
        void prepare (double newSampleRate, int maxBlock)
        {
            sampleRate = newSampleRate;
            const int maxSamples = (int) (newSampleRate * 4.0) + 8;

            for (auto& c : channels)
            {
                c.delay.prepare (maxSamples);
                c.ap[0].prepare ((int) (newSampleRate * 0.0047));
                c.ap[1].prepare ((int) (newSampleRate * 0.0073));
                c.ap[2].prepare ((int) (newSampleRate * 0.0111));
                c.ap[3].prepare ((int) (newSampleRate * 0.0173));
                c.smoothed = (float) juce::jlimit (2.0, (double) maxSamples - 4.0, newSampleRate * 0.375);
            }

            duck.set (newSampleRate, 4.0, 120.0);
            lastDuckSpeed = 120.0f;
            blockSize = maxBlock;
            reset();
            lastSettings = {};
            filtersValid = false;
        }

        void reset()
        {
            for (auto& c : channels)
            {
                c.delay.clear();
                c.hp.reset();
                c.lp.reset();
                for (auto& a : c.ap) a.clear();
            }
            duck.reset();
            wowPhase = flutterPhase = 0.0f;
        }

        void process (juce::AudioBuffer<float>& buffer, const Settings& s)
        {
            const int numChannels = juce::jmin (2, buffer.getNumChannels());
            if (numChannels < 1) return;

            updateFilters (s);

            const double beats = divisionBeats (s.division);
            const double seconds = s.synced && s.bpm > 1.0 ? beats * 60.0 / s.bpm : s.timeMs / 1000.0;
            const float maxDelay = (float) channels[0].delay.size() - 4.0f;
            const float target = juce::jlimit (2.0f, maxDelay, (float) (seconds * sampleRate));

            const float smoothCoef = (float) (1.0 - std::exp (-1.0 / (sampleRate * 0.08)));
            const float fb = juce::jlimit (0.0f, 0.97f, s.feedback);
            const float cross = csdsp::clamp01 (s.pingPong);
            const float diffG = 0.62f * csdsp::clamp01 (s.diffusion);
            const float duckAmount = csdsp::clamp01 (s.ducking);
            const float width = juce::jlimit (0.0f, 2.0f, s.width);
            const float mix = csdsp::clamp01 (s.mix);
            const float outGain = csdsp::dbToGain (s.outputDb);

            // Gated: EnvFollower::set does 2x exp per call. Only pay it when
            // the duck speed actually moved (>0.5 ms), same pattern as the
            // filter gate in updateFilters().
            if (std::abs (s.duckSpeed - lastDuckSpeed) > 0.5f)
            {
                duck.set (sampleRate, 4.0, juce::jmax (10.0f, s.duckSpeed));
                lastDuckSpeed = s.duckSpeed;
            }

            const float wowInc = (float) (2.0 * juce::MathConstants<double>::pi * 0.45 / sampleRate);
            const float flutterInc = (float) (2.0 * juce::MathConstants<double>::pi * 6.1 / sampleRate);
            const float wowDepth = csdsp::clamp01 (s.wow) * 0.0025f;
            const float flutterDepth = csdsp::clamp01 (s.flutter) * 0.0006f;

            float* left = buffer.getWritePointer (0);
            float* right = numChannels > 1 ? buffer.getWritePointer (1) : nullptr;

            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                const float inL = left[i];
                const float inR = right != nullptr ? right[i] : inL;

                const float env = duck.process ((inL + inR) * 0.5f);

                for (auto& c : channels) c.smoothed += smoothCoef * (target - c.smoothed);

                wowPhase += wowInc;
                if (wowPhase > juce::MathConstants<float>::twoPi) wowPhase -= juce::MathConstants<float>::twoPi;
                flutterPhase += flutterInc;
                if (flutterPhase > juce::MathConstants<float>::twoPi) flutterPhase -= juce::MathConstants<float>::twoPi;

                const float mod = 1.0f + wowDepth * std::sin (wowPhase) + flutterDepth * std::sin (flutterPhase);

                float tapL = channels[0].delay.readFrac (channels[0].smoothed * mod);
                float tapR = channels[1].delay.readFrac (channels[1].smoothed * mod);

                float fbL = tapL * (1.0f - cross) + tapR * cross;
                float fbR = tapR * (1.0f - cross) + tapL * cross;

                fbL = channels[0].hp.process (fbL);
                fbR = channels[1].hp.process (fbR);
                fbL = channels[0].lp.process (fbL);
                fbR = channels[1].lp.process (fbR);

                if (diffG > 0.001f)
                {
                    for (auto& a : channels[0].ap) fbL = a.process (fbL, diffG);
                    for (auto& a : channels[1].ap) fbR = a.process (fbR, diffG);
                }

                fbL = csdsp::softClip (fbL, csdsp::clamp01 (s.drive), csdsp::Drive::tanh);
                fbR = csdsp::softClip (fbR, csdsp::clamp01 (s.drive), csdsp::Drive::tanh);

                channels[0].delay.write (inL + fbL * fb);
                channels[1].delay.write (inR + fbR * fb);

                float wetL = tapL, wetR = tapR;
                const float duckGain = 1.0f - duckAmount * juce::jlimit (0.0f, 1.0f, env * 2.5f);
                wetL *= duckGain;
                wetR *= duckGain;

                const float mid = (wetL + wetR) * 0.5f;
                const float side = (wetL - wetR) * 0.5f * width;
                wetL = mid + side;
                wetR = mid - side;

                left[i] = (inL * (1.0f - mix) + wetL * mix) * outGain;
                if (right != nullptr)
                    right[i] = (inR * (1.0f - mix) + wetR * mix) * outGain;
            }
        }

        static double divisionBeats (int division)
        {
            static const double beats[] = { 0.125, 1.0 / 6.0, 0.25, 1.0 / 3.0, 0.5, 2.0 / 3.0, 1.0, 2.0, 4.0 };
            return beats[juce::jlimit (0, 8, division)];
        }

    private:
        void updateFilters (const Settings& s)
        {
            if (filtersValid
                && std::abs (s.lowCut - lastSettings.lowCut) < 0.01f
                && std::abs (s.highCut - lastSettings.highCut) < 0.01f)
                return;

            for (auto& c : channels)
            {
                c.hp.set (csdsp::Biquad::Type::highpass, sampleRate, s.lowCut, 0.707);
                c.lp.set (csdsp::Biquad::Type::lowpass, sampleRate, s.highCut, 0.707);
            }

            lastSettings.lowCut = s.lowCut;
            lastSettings.highCut = s.highCut;
            filtersValid = true;
        }

        struct Channel
        {
            csdsp::DelayLine delay;
            csdsp::Biquad hp, lp;
            csdsp::Allpass ap[4];
            float smoothed { 1000.0f };
        };

        double sampleRate { 0.0 };   // set by prepare()
        int blockSize { 512 };
        Channel channels[2];
        csdsp::EnvFollower duck;
        Settings lastSettings {};
        bool filtersValid { false };
        float lastDuckSpeed { 120.0f };
        float wowPhase { 0.0f }, flutterPhase { 0.0f };
    };
}
