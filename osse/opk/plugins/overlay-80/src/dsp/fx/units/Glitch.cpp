// Glitch FX unit.
#include "../FxRackEngineImpl.h"

namespace overlay80::fxrack
{
void FxRackEngine::Impl::runGlitch (juce::AudioBuffer<float>& b)
{
    const bool bitMode = glMode == 2;
    const bool sliceMode = glMode == 1;

    const int n = b.getNumSamples();
    // The engine is stereo; the scratch arrays below are two-wide.
    const int chans = juce::jmin (2, juce::jmin (numChannels, b.getNumChannels()));

    for (int i = 0; i < n; ++i)
    {
        float wet[2] { 0.0f, 0.0f };
        float dry[2] { 0.0f, 0.0f };

        float env = 1.0f;
        if (glState == GlitchState::replay)
        {
            const int fade = juce::jmin (48, glSliceLen / 4);
            env = juce::jmin (1.0f,
                             (float) glReplayPos / (float) juce::jmax (1, fade),
                             (float) (glSliceLen - glReplayPos) / (float) juce::jmax (1, fade));
        }

        for (int ch = 0; ch < chans; ++ch)
        {
            auto* data = b.getWritePointer (ch);
            auto* slice = glBuf.getWritePointer (ch);
            dry[ch] = data[i];

            if (bitMode)
            {
                auto& crusher = ch == 0 ? crushL : crushR;
                wet[ch] = crusher.process (data[i]);
            }
            else
            {
                switch (glState)
                {
                    case GlitchState::idle:
                        wet[ch] = data[i];
                        break;
                    case GlitchState::record:
                        slice[(size_t) glRecordPos] = data[i];
                        wet[ch] = data[i];
                        break;
                    case GlitchState::replay:
                        wet[ch] = slice[(size_t) juce::jlimit (0, glBuf.getNumSamples() - 1,
                                                              glReplayStart + glReplayPos)] * env;
                        break;
                }
            }
        }

        // Advance the shared state machine once per sample.
        if (! bitMode)
        {
            switch (glState)
            {
                case GlitchState::idle:
                    if (--glCountdown <= 0)
                    {
                        glCountdown = glSliceLen;
                        if (rng.nextFloat() < glProb)
                        {
                            glState = GlitchState::record;
                            glRecordPos = 0;
                        }
                    }
                    break;
                case GlitchState::record:
                    if (++glRecordPos >= glSliceLen)
                    {
                        glState = GlitchState::replay;
                        glReplayPos = 0;
                        glRepeatsLeft = glRepeats;
                        // SLICE shuffles through the captured buffer; RPT replays the slice.
                        glReplayStart = sliceMode
                            ? rng.nextInt (juce::jmax (1, juce::jmin (glBuf.getNumSamples() - glSliceLen - 1,
                                                                      (int) (sr * 2.0))))
                            : 0;
                    }
                    break;
                case GlitchState::replay:
                    if (++glReplayPos >= glSliceLen)
                    {
                        glReplayPos = 0;
                        if (sliceMode)
                            glReplayStart = rng.nextInt (juce::jmax (1, juce::jmin (glBuf.getNumSamples() - glSliceLen - 1,
                                                                                      (int) (sr * 2.0))));
                        if (--glRepeatsLeft <= 0)
                            glState = GlitchState::idle;
                    }
                    break;
            }
        }

        for (int ch = 0; ch < chans; ++ch)
            b.getWritePointer (ch)[i] = lerp (dry[ch], wet[ch], glMix);
    }
}
void FxRackEngine::Impl::setGlitchParams()
{
    // ---- Glitch ----
    {
        glSliceLen = juce::jlimit (64, glBuf.getNumSamples() - 2,
                                   (int) std::lround (beatsForPercent (p.glitch.division, 0.125, 4.0) * 60.0 / bpm * sr));

        // The slice length can change while a slice is recording or
        // replaying; keep the cursors inside the buffer and the window.
        glRecordPos = juce::jmin (glRecordPos, glSliceLen - 1);
        glReplayPos = juce::jmin (glReplayPos, glSliceLen - 1);
        glReplayStart = juce::jlimit (0, juce::jmax (0, glBuf.getNumSamples() - glSliceLen - 1), glReplayStart);

        const float bits = 16.0f - pct01 (p.glitch.crush) * 14.0f;
        const float hold = 1.0f + pct01 (p.glitch.crush) * 8.0f;
        crushL.set (bits, hold);
        crushR.set (bits, hold);
        glMix = pct01 (p.glitch.mix);
        glProb = pct01 (p.glitch.prob);
        glRepeats = 1 + (int) (pct01 (p.glitch.stutter) * 7.0f);
        glMode = p.glitch.mode;
    }
}
} // namespace overlay80::fxrack
