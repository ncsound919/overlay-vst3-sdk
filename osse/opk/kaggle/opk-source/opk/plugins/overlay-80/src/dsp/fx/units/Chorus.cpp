// Chorus FX unit.
#include "../FxRackEngineImpl.h"

namespace overlay80::fxrack
{
void FxRackEngine::Impl::runChorus (juce::AudioBuffer<float>& b)
{
    const float maxSamples = (float) chL.getMaximumDelayInSamples();
    const bool dualVoice = p.chorus.mode != 3; // Juno already has the anti-phase pair

    forEachSample (b, [&] (float& l, float& r)
    {
        const float mL = chLfoL.process();
        const float mR = chLfoR.process();

        const float d1L = juce::jlimit (1.0f, maxSamples, msToSamples (chBaseMs + chDepthMs * (0.5f + 0.5f * mL)));
        const float d1R = juce::jlimit (1.0f, maxSamples, msToSamples (chBaseMs + chDepthMs * (0.5f + 0.5f * mR)));

        float wetL = chL.popSample (0, d1L, true);
        float wetR = chR.popSample (0, d1R, true);

        if (dualVoice)
        {
            // Second voice scans in opposition: a denser ensemble.
            const float d2L = juce::jlimit (1.0f, maxSamples, msToSamples (chBaseMs + chDepthMs * (0.5f - 0.5f * mL)));
            const float d2R = juce::jlimit (1.0f, maxSamples, msToSamples (chBaseMs + chDepthMs * (0.5f - 0.5f * mR)));
            wetL = 0.5f * (wetL + chL.popSample (0, d2L, false));
            wetR = 0.5f * (wetR + chR.popSample (0, d2R, false));
        }

        chL.pushSample (0, l + chFbL * chFeedback);
        chR.pushSample (0, r + chFbR * chFeedback);

        chFbL = chToneL.process (wetL);
        chFbR = chToneR.process (wetR);

        l = lerp (l, chFbL, chMix);
        r = lerp (r, chFbR, chMix);

        // Stereo width (M/S).
        const float mid = 0.5f * (l + r);
        const float side = 0.5f * (l - r) * chWidth;
        l = mid + side;
        r = mid - side;
    });
}
void FxRackEngine::Impl::setChorusParams()
{
    // ---- Chorus: BBD-style, quadrature stereo, damped feedback ----
    {
        const bool juno = p.chorus.mode == 3;

        if (juno)
        {
            // Roland Juno-style chorus: fixed short BBD delay, triangle scan,
            // anti-phase L/R pair (the wide Juno spread), minimal feedback.
            chBaseMs = 6.5f;
            chDepthMs = 2.4f;
            chFeedback = pct01 (p.chorus.feedback) * 0.4f;
            chMix = pct01 (p.chorus.mix);
            chWidth = pct01 (p.chorus.width) * 2.0f;
            chToneL.setCutoff (sr, 5200.0f);
            chToneR.setCutoff (sr, 5200.0f);

            const float hz = 0.25f + pct01 (p.chorus.rate) * 1.0f; // 0.25..1.25 Hz
            chLfoL.setRate (hz);
            chLfoR.setRate (hz * 1.01f);
            chLfoL.setWave (fx::Lfo::Wave::triangle);
            chLfoR.setWave (fx::Lfo::Wave::triangle);
            chLfoR.setPhaseOffset (0.5); // 180 degrees, Juno's anti-phase BBD pair
        }
        else
        {
            chBaseMs = p.chorus.mode == 0 ? 6.0f : p.chorus.mode == 1 ? 14.0f : 10.0f;
            chDepthMs = 0.5f + pct01 (p.chorus.depth) * 6.5f;
            chFeedback = pct01 (p.chorus.feedback) * 0.5f;
            chMix = pct01 (p.chorus.mix);
            chWidth = pct01 (p.chorus.width) * 2.0f;

            const float hz = 0.05f + std::pow (pct01 (p.chorus.rate), 2.0f) * 5.0f;
            chLfoL.setRate (hz);
            chLfoR.setRate (hz);
            chLfoL.setWave (fx::Lfo::Wave::triangle);   // BBD scans triangle-ish
            chLfoR.setWave (fx::Lfo::Wave::triangle);
            chLfoR.setPhaseOffset (0.25 + (double) (pct01 (p.chorus.spread) * 0.25f)); // quadrature..180

            chToneL.setCutoff (sr, p.chorus.mode == 1 ? 4500.0f : 6500.0f);
            chToneR.setCutoff (sr, p.chorus.mode == 1 ? 4500.0f : 6500.0f);
        }
    }
}
} // namespace overlay80::fxrack
