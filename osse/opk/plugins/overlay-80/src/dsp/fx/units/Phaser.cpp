// Phaser FX unit.
#include "../FxRackEngineImpl.h"

namespace overlay80::fxrack
{
void FxRackEngine::Impl::runPhaser (juce::AudioBuffer<float>& b)
{
    const int stages = p.phaser.stages == 0 ? 4 : p.phaser.stages == 1 ? 8 : 12;
    const float centerHz = 200.0f * std::pow (25.0f, pct01 (p.phaser.center));
    const float depth = pct01 (p.phaser.depth) * 2.0f;
    const float fb = pct01 (p.phaser.feedback) * 0.7f;
    const float mix = pct01 (p.phaser.mix);

    forEachSample (b, [&] (float& l, float& r)
    {
        const float mod = phaserLfo.process();
        const float dryL = l, dryR = r;

        if (--phCounter <= 0)
        {
            phCounter = 16;
            const float f = juce::jlimit (30.0f, (float) sr * 0.45f,
                                         centerHz * std::pow (2.0f, mod * depth));
            for (int s = 0; s < 12; ++s)
            {
                const float fs = juce::jlimit (30.0f, (float) sr * 0.45f, f * (1.0f + 0.15f * (float) s));
                phL[(size_t) s].setFrequency (sr, fs);
                phR[(size_t) s].setFrequency (sr, fs);
            }
        }

        float wl = l + phFbL * fb;
        float wr = r + phFbR * fb;
        for (int s = 0; s < stages; ++s)
        {
            wl = phL[(size_t) s].process (wl);
            wr = phR[(size_t) s].process (wr);
        }
        phFbL = wl;
        phFbR = wr;

        l = lerp (dryL, wl, mix);
        r = lerp (dryR, wr, mix);
    });
}
void FxRackEngine::Impl::setPhaserParams()
{
    // ---- Phaser (unchanged) ----
    {
        const float hz = 0.02f + std::pow (pct01 (p.phaser.rate), 2.0f) * 4.0f;
        phaserLfo.setRate (hz);
        phaserLfo.setWave (fx::Lfo::Wave::sine);
    }
}
} // namespace overlay80::fxrack
