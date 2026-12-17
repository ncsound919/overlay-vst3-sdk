// Flanger FX unit.
#include "../FxRackEngineImpl.h"

namespace overlay80::fxrack
{
void FxRackEngine::Impl::runFlanger (juce::AudioBuffer<float>& b)
{
    const float maxSamples = (float) flL.getMaximumDelayInSamples();

    forEachSample (b, [&] (float& l, float& r)
    {
        const float mL = flangerLfo.process();
        const float mR = flangerLfoR.process();

        // Delay sweeps down towards ~0 for TZF (the "through zero" moment).
        const float dL = juce::jlimit (1.0f, maxSamples, msToSamples (flBaseMs + flDepthMs * mL));
        const float dR = juce::jlimit (1.0f, maxSamples, msToSamples (flBaseMs + flDepthMs * mR));

        const float wetL = flL.popSample (0, dL, true);
        const float wetR = flR.popSample (0, dR, true);

        flL.pushSample (0, l + flFbL * flFeedback);
        flR.pushSample (0, r + flFbR * flFeedback);

        flFbL = flToneL.process (wetL);
        flFbR = flToneR.process (wetR);

        l = lerp (l, flFbL * flPolarity, flMix);
        r = lerp (r, flFbR * flPolarity, flMix);
    });
}
void FxRackEngine::Impl::setFlangerParams()
{
    // ---- Flanger: through-zero capable ----
    {
        flBaseMs = 0.5f + pct01 (p.flanger.manual) * 3.0f;
        const float range = flBaseMs * (0.4f + pct01 (p.flanger.depth) * 0.8f);
        flDepthMs = p.flanger.polarity == 1 ? juce::jmin (flBaseMs * 0.98f, range) : range;
        flFeedback = pct01 (p.flanger.resonance) * 0.9f;
        flMix = pct01 (p.flanger.mix);
        flPolarity = p.flanger.polarity == 0 ? 1.0f : -1.0f; // NEG/TZF inverted

        const float hz = 0.02f + std::pow (pct01 (p.flanger.rate), 2.0f) * 5.0f;
        flangerLfo.setRate (hz);
        flangerLfoR.setRate (hz);
        flangerLfo.setWave (fx::Lfo::Wave::triangle);
        flangerLfoR.setWave (fx::Lfo::Wave::triangle);
        flangerLfoR.setPhaseOffset (0.25); // quadrature stereo, like a stereo flanger
    }
}
} // namespace overlay80::fxrack
