// Delay FX unit.
#include "../FxRackEngineImpl.h"

namespace overlay80::fxrack
{
void FxRackEngine::Impl::runDelay (juce::AudioBuffer<float>& b)
{
    const float fb = pct01 (p.delay.feedback) * 0.9f;
    const float mix = pct01 (p.delay.mix);
    const float cross = (1.0f - pct01 (p.delay.width)) * 0.5f;
    const float duckAmt = pct01 (p.delay.duck);
    const bool pingPong = p.delay.pingPong;
    const float maxDelay = (float) dlyL.getMaximumDelayInSamples() - 2.0f;

    forEachSample (b, [&] (float& l, float& r)
    {
        dlyModPhase += dlyModRateHz / (float) sr;
        if (dlyModPhase >= 1.0f) dlyModPhase -= 1.0f;
        const float mod = std::sin (dlyModPhase * 2.0f * kPi) * dlyModDepthSamples;
        const float dSamples = juce::jlimit (1.0f, maxDelay, (float) dlySamples + mod);

        const float dL = dlyL.popSample (0, dSamples, true);
        const float dR = dlyR.popSample (0, dSamples, true);

        // Feedback band-limiting: hi-cut LP plus low/high shelving.
        dlyLpL = dL + dlyLpCoeff * (dlyLpL - dL);
        dlyLpR = dR + dlyLpCoeff * (dlyLpR - dR);

        const float fbL = dlyFbLpL.process (dlyFbHpL.process (dlyLpL));
        const float fbR = dlyFbLpR.process (dlyFbHpR.process (dlyLpR));

        if (pingPong)
        {
            dlyL.pushSample (0, l + fbR * fb);
            dlyR.pushSample (0, r + fbL * fb);
        }
        else
        {
            dlyL.pushSample (0, l + fbL * fb);
            dlyR.pushSample (0, r + fbR * fb);
        }

        const float wetL = lerp (dL, dR, cross) * dlyOutputGain;
        const float wetR = lerp (dR, dL, cross) * dlyOutputGain;

        // Ducking: echoes pull back while the dry input is loud
        // (fast attack, slow release), the classic ducked-delay move.
        const float inLevel = juce::jmax (std::abs (l), std::abs (r));
        duckEnv = inLevel > duckEnv
            ? inLevel + (duckEnv - inLevel) * 0.9995f
            : inLevel + (duckEnv - inLevel) * 0.99995f;

        const float duckGain = 1.0f - duckAmt * juce::jlimit (0.0f, 1.0f, duckEnv * 2.5f);

        l = lerp (l, wetL * duckGain, mix);
        r = lerp (r, wetR * duckGain, mix);
    });
}
void FxRackEngine::Impl::setDelayParams()
{
    // ---- Delay ----
    {
        const double sec = p.delay.sync
            ? beatsForPercent (p.delay.time, 0.25, 2.0) * 60.0 / bpm
            : (0.03 + pct01 (p.delay.time) * 0.97);
        dlySamples = juce::jlimit (1, dlyL.getMaximumDelayInSamples() - 2, (int) std::lround (sec * sr));

        const float hz = 500.0f * std::pow (36.0f, pct01 (p.delay.hiCut));
        dlyLpCoeff = (float) std::exp (-2.0 * kPi * (double) hz / sr);

        dlyModRateHz = 0.05f + std::pow (pct01 (p.delay.modRate), 2.0f) * 5.0f;
        dlyModDepthSamples = pct01 (p.delay.modDepth) * 0.004f * (float) sr;

        dlyFbHpL.setCutoff (sr, 20.0f * std::pow (50.0f, pct01 (p.delay.fbLow)));
        dlyFbHpR.setCutoff (sr, 20.0f * std::pow (50.0f, pct01 (p.delay.fbLow)));
        dlyFbLpL.setCutoff (sr, 1000.0f * std::pow (20.0f, pct01 (p.delay.fbHigh)));
        dlyFbLpR.setCutoff (sr, 1000.0f * std::pow (20.0f, pct01 (p.delay.fbHigh)));

        dlyOutputGain = dbToGain ((p.delay.output - 50.0f) / 50.0f * 12.0f);
    }
}
} // namespace overlay80::fxrack
