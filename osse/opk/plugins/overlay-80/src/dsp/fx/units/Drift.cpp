// Drift FX unit.
#include "../FxRackEngineImpl.h"

namespace overlay80::fxrack
{
void FxRackEngine::Impl::runDrift (juce::AudioBuffer<float>& b)
{
    forEachSample (b, [&] (float& l, float& r)
    {
        const float rawL = driftLfoL.process();
        const float rawR = driftLfoR.process();

        // Random-walk targets smoothed by a one-pole: analog drift, not a
        // stepped S&H.
        driftSmoothL = rawL + driftSmoothCoeff * (driftSmoothL - rawL);
        driftSmoothR = rawR + driftSmoothCoeff * (driftSmoothR - rawR);

        driftDelay.process (l, r, driftSmoothL, driftSmoothR);

        l *= 1.0f + driftSmoothL * driftGainAmt;
        r *= 1.0f + driftSmoothR * driftGainAmt;
    });
}
void FxRackEngine::Impl::setDriftParams()
{
    // ---- Drift: smoothed random walk, rougher with age ----
    {
        driftDelay.setTimeMs (7.0f, 1.0f + pct01 (p.drift.wobble) * 4.0f);
        driftDelay.setFeedback (0.1f);
        driftDelay.setMix (pct01 (p.drift.mix));

        const float hz = 0.02f + std::pow (pct01 (p.drift.rate), 2.0f) * 1.5f;
        driftLfoL.setRate (hz);
        driftLfoR.setRate (hz * 1.017f);
        driftLfoL.setWave (fx::Lfo::Wave::sampleHold);
        driftLfoR.setWave (fx::Lfo::Wave::sampleHold);
        driftLfoR.setPhaseOffset ((double) (pct01 (p.drift.stereo) * 0.5f));

        driftSmoothCoeff = 0.995f + pct01 (p.drift.age) * 0.0045f; // older = smoother
        driftGainAmt = 0.01f + pct01 (p.drift.age) * 0.03f;
    }
}
} // namespace overlay80::fxrack
