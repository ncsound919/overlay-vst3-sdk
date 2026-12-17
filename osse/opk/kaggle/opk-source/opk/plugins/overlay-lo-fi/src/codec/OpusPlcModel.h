#pragma once

#include <vector>
#include <cmath>
#include <algorithm>
#include <cstdint>

namespace overlay::retrocolor::dsp
{
    // Real Opus-style PLC (Packet Loss Concealment) model.
    //
    // Models the core concealment behavior used in Opus/SILK PLC:
    //  - Maintains a history buffer of recent decoded audio.
    //  - On packet loss, estimates pitch period via normalized autocorrelation.
    //  - Repeats the last pitch period(s) with overlap-add and exponential
    //    attenuation (fade-out), matching real PLC concealment behavior.
    //  - On recovery, crossfades from concealed signal back to real audio.
    //
    // RT-safe after prepare(): no allocations in process().
    class OpusPlcModel
    {
    public:
        void prepare (double sampleRate)
        {
            sr = sampleRate > 0.0 ? sampleRate : 44100.0;
            // History: 120ms is enough for pitch detection down to ~80Hz
            historySize = (int) std::ceil (sr * 0.120);
            history.assign ((size_t) historySize, 0.0f);
            historyWrite = 0;
            historyCount = 0;

            concealBuf.assign ((size_t) historySize, 0.0f);
            concealPos = 0;
            concealLen = 0;
            lossSamples = 0;
            totalLossSamples = 0;
            recoverySamples = 0;
            pitchPeriod = (int) (sr * 0.01); // 10ms default
            lastGoodEnergy = 0.0f;
            fadeGain = 1.0f;
            ltpGain = 0.98f;
            inLoss = false;
            justRecovered = false;
        }

        void reset()
        {
            std::fill (history.begin(), history.end(), 0.0f);
            historyWrite = 0;
            historyCount = 0;
            concealPos = 0;
            concealLen = 0;
            lossSamples = 0;
            totalLossSamples = 0;
            recoverySamples = 0;
            fadeGain = 1.0f;
            inLoss = false;
            justRecovered = false;
            lastGoodEnergy = 0.0f;
        }

        // Push a good (received) sample into history.
        void pushGood (float sample)
        {
            if (history.empty()) return;
            history[(size_t) historyWrite] = sample;
            historyWrite = (historyWrite + 1) % historySize;
            if (historyCount < historySize) ++historyCount;

            // Track recent energy for PLC scaling
            lastGoodEnergy = lastGoodEnergy * 0.999f + sample * sample * 0.001f;
        }

        // Begin a loss burst. Estimates pitch and prepares concealment waveform.
        void beginLoss()
        {
            if (inLoss) return;
            inLoss = true;
            lossSamples = 0;
            totalLossSamples = 0;
            fadeGain = 1.0f;
            estimatePitch();
            prepareConcealment();
        }

        // End a loss burst; next samples will crossfade from concealment.
        void endLoss()
        {
            if (! inLoss) return;
            inLoss = false;
            justRecovered = true;
            recoverySamples = 0;
        }

        bool isInLoss() const noexcept { return inLoss; }

        // Generate one concealed sample. Call during loss.
        float concealSample()
        {
            if (concealBuf.empty() || concealLen <= 0)
                return 0.0f;

            ++lossSamples;
            ++totalLossSamples;

            // Exponential fade-out: Opus PLC fades energy over loss duration.
            // ~20ms to start fading noticeably, significant by 60ms, near-silent by 120ms.
            const float lossMs = (float) totalLossSamples / (float) sr * 1000.0f;
            if (lossMs > 20.0f)
            {
                // Decay rate increases with loss duration
                const float decayPerSample = std::exp (-1.0f / (float) (sr * (0.08f + 0.04f * std::max (0.0f, 1.0f - lossMs / 120.0f))));
                fadeGain *= decayPerSample;
            }
            fadeGain = std::max (0.0f, fadeGain);

            // Read from concealment buffer with wrap (pitch period repetition)
            const float s = concealBuf[(size_t) concealPos] * fadeGain;
            concealPos = (concealPos + 1) % concealLen;

            // As loss continues, periodically refresh concealment with attenuated copy
            // to avoid exact repetition artifacts (Opus adds noise/evolves)
            if (concealPos == 0 && fadeGain > 0.001f)
            {
                // Attenuate the concealment buffer slightly each cycle (LTP gain decay)
                const float cycleDecay = std::max (0.85f, ltpGain - lossMs * 0.001f);
                for (int i = 0; i < concealLen; ++i)
                    concealBuf[(size_t) i] *= cycleDecay;
            }

            return s;
        }

        // Process one sample through the PLC state machine.
        // lost=true means this sample is missing/lost.
        // goodSample is the real input sample (used when not lost, and for recovery crossfade).
        // Returns the output sample.
        float process (float goodSample, bool lost)
        {
            if (lost)
            {
                if (! inLoss) beginLoss();
                return concealSample();
            }

            // Good sample
            if (inLoss)
                endLoss();

            if (justRecovered)
            {
                // Crossfade from concealment tail to real signal over ~5ms
                const int xfadeLen = std::max (1, (int) (sr * 0.005));
                const float concealed = concealSample(); // keep fade/pos advancing
                const float t = (float) recoverySamples / (float) xfadeLen;
                ++recoverySamples;
                if (recoverySamples >= xfadeLen)
                {
                    justRecovered = false;
                    fadeGain = 1.0f;
                }
                pushGood (goodSample);
                return concealed * (1.0f - t) + goodSample * t;
            }

            pushGood (goodSample);
            return goodSample;
        }

    private:
        float getHistorySample (int samplesAgo) const
        {
            // samplesAgo=1 means most recently written
            if (historyCount <= 0) return 0.0f;
            const int ago = std::clamp (samplesAgo, 1, historyCount);
            int idx = historyWrite - ago;
            while (idx < 0) idx += historySize;
            return history[(size_t) (idx % historySize)];
        }

        void estimatePitch()
        {
            // Normalized autocorrelation pitch detection over 80Hz-400Hz range.
            // This is the core of Opus/SILK PLC pitch estimation.
            const int minPeriod = std::max (1, (int) (sr / 400.0)); // 400Hz
            const int maxPeriod = std::min (historyCount - 1, (int) (sr / 80.0)); // 80Hz
            if (maxPeriod <= minPeriod || historyCount < maxPeriod + 1)
            {
                pitchPeriod = std::max (1, (int) (sr * 0.01));
                ltpGain = 0.9f;
                return;
            }

            const int corrLen = std::min (maxPeriod, (int) (sr * 0.02)); // 20ms correlation window
            float bestCorr = -1.0f;
            int bestPeriod = minPeriod;

            // Energy of reference segment
            float refEnergy = 0.0f;
            for (int i = 0; i < corrLen; ++i)
            {
                const float s = getHistorySample (i + 1);
                refEnergy += s * s;
            }
            if (refEnergy < 1.0e-12f)
            {
                pitchPeriod = std::max (1, (int) (sr * 0.01));
                ltpGain = 0.8f;
                return;
            }

            for (int period = minPeriod; period <= maxPeriod; ++period)
            {
                float corr = 0.0f;
                float energy = 0.0f;
                for (int i = 0; i < corrLen; ++i)
                {
                    const float a = getHistorySample (i + 1);
                    const float b = getHistorySample (i + 1 + period);
                    corr += a * b;
                    energy += b * b;
                }
                const float norm = std::sqrt (refEnergy * energy + 1.0e-12f);
                const float ncorr = corr / norm;
                if (ncorr > bestCorr)
                {
                    bestCorr = ncorr;
                    bestPeriod = period;
                }
            }

            pitchPeriod = std::clamp (bestPeriod, minPeriod, std::max (minPeriod, maxPeriod));
            // LTP gain from correlation strength, clamped like Opus
            ltpGain = std::clamp (bestCorr, 0.7f, 0.995f);
            if (bestCorr < 0.3f)
            {
                // Unvoiced/noisy: use shorter period and faster decay
                pitchPeriod = std::max (minPeriod, (int) (sr * 0.005));
                ltpGain = 0.85f;
            }
        }

        void prepareConcealment()
        {
            // Copy last pitchPeriod samples into concealment buffer.
            concealLen = std::clamp (pitchPeriod, 1, historyCount);
            concealLen = std::clamp (concealLen, 1, (int) concealBuf.size());
            for (int i = 0; i < concealLen; ++i)
            {
                // Copy in chronological order: oldest of the period first
                const int ago = concealLen - i;
                concealBuf[(size_t) i] = getHistorySample (ago);
            }

            // Apply a small triangular overlap at boundaries to reduce clicks
            const int olaLen = std::min (concealLen / 4, std::max (1, (int) (sr * 0.002)));
            if (olaLen > 1 && concealLen > olaLen * 2)
            {
                for (int i = 0; i < olaLen; ++i)
                {
                    const float t = (float) i / (float) olaLen;
                    const float a = concealBuf[(size_t) i];
                    const float b = concealBuf[(size_t) (concealLen - olaLen + i)];
                    const float mixed = a * t + b * (1.0f - t);
                    concealBuf[(size_t) i] = mixed;
                    concealBuf[(size_t) (concealLen - olaLen + i)] = mixed;
                }
            }

            concealPos = 0;
        }

        double sr { 44100.0 };
        std::vector<float> history;
        int historySize { 0 };
        int historyWrite { 0 };
        int historyCount { 0 };

        std::vector<float> concealBuf;
        int concealPos { 0 };
        int concealLen { 0 };
        int lossSamples { 0 };
        int totalLossSamples { 0 };
        int recoverySamples { 0 };
        int pitchPeriod { 441 };
        float lastGoodEnergy { 0.0f };
        float fadeGain { 1.0f };
        float ltpGain { 0.98f };
        bool inLoss { false };
        bool justRecovered { false };
    };
}
