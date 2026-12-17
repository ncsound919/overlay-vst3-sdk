// Reverse FX unit.
#include "../FxRackEngineImpl.h"

namespace overlay80::fxrack
{
void FxRackEngine::Impl::runReverse (juce::AudioBuffer<float>& b)
{
    const int fadeLen = juce::jmax (1, (int) (revSmooth * 0.5f * (float) revWinLen));

    const int n = b.getNumSamples();
    const int chans = juce::jmin (numChannels, b.getNumChannels());

    for (int i = 0; i < n; ++i)
    {
        float fadePos = 0.0f;
        if (revPlayFilled && revPlayPosF >= 0.0f)
        {
            const float edge = juce::jmin (revPlayPosF, (float) revWinLen - 1.0f - revPlayPosF);
            fadePos = juce::jlimit (0.0f, 1.0f, edge / (float) fadeLen);
        }

        // Equal-power crossfade between dry and reversed playback.
        const float wetGain = std::sin (fadePos * kPi * 0.5f);
        const float dryGain = std::cos (fadePos * kPi * 0.5f);

        for (int ch = 0; ch < chans; ++ch)
        {
            const float dry = b.getSample (ch, i);
            float wet = dry;

            if (revRecPos >= 0 && revRecPos < revWinLen)
            {
                const float fb = revPlayFilled && revPlayPosF >= 0.0f
                    ? readInterpolated (revPlay.getReadPointer (ch), revWinLen, revPlayPosF) * reverseFeedback
                    : 0.0f;
                revRec.setSample (ch, revRecPos, dry + fb);
            }

            if (revPlayFilled && revPlayPosF >= 0.0f)
            {
                const float rev = readInterpolated (revPlay.getReadPointer (ch), revWinLen, revPlayPosF);
                wet = rev * wetGain + dry * dryGain;
            }

            b.setSample (ch, i, lerp (dry, wet, reverseMix));
        }

        if (revRecPos < revWinLen)
            ++revRecPos;

        if (revPlayFilled && revPlayPosF >= 0.0f)
            revPlayPosF -= revPlayInc;

        // When the record window is full, swap: what was recorded becomes the
        // buffer to play backwards while we record the next window.
        if (revRecPos >= revWinLen)
        {
            std::swap (revRec, revPlay);
            revPlayFilled = true;
            revRecPos = 0;

            // `window` positions the playback start inside the reversed buffer.
            const int startOffset = (int) (revStartOffsetNorm * 0.5f * (float) (revWinLen - 1));
            revPlayPosF = (float) juce::jmax (0, revWinLen - 1 - startOffset);
        }
    }
}
void FxRackEngine::Impl::setReverseParams()
{
    // ---- Reverse ----
    {
        const double beats = p.reverse.windowSize == 0 ? 1.0 : p.reverse.windowSize == 1 ? 2.0 : 4.0;
        revWinLen = juce::jlimit (256, revRec.getNumSamples() - 2,
                                  (int) std::lround (beats * 60.0 / bpm * sr));
        revPlayInc = 0.5f + pct01 (p.reverse.pitch);   // 0.5x..1.5x
        revStartOffsetNorm = pct01 (p.reverse.window);
        revSmooth = pct01 (p.reverse.smooth);
        // Cap below unity: the record/play swap is an undamped feedback
        // loop, so 100% would never decay.
        reverseFeedback = juce::jmin (0.95f, pct01 (p.reverse.feedback));
        reverseMix = pct01 (p.reverse.mix);
    }
}
} // namespace overlay80::fxrack
