// Compressor FX unit.
#include "../FxRackEngineImpl.h"

namespace overlay80::fxrack
{
void FxRackEngine::Impl::runCompressor (juce::AudioBuffer<float>& b)
{
    forEachSample (b, [&] (float& l, float& r)
    {
        comp.process (l, r);
    });
}
void FxRackEngine::Impl::setCompressorParams()
{
    // ---- Compressor ----
    {
        fx::Compressor::Params cp;
        cp.thresholdDb = -60.0f + pct01 (p.compressor.threshold) * 60.0f;
        cp.ratio = 1.0f + pct01 (p.compressor.ratio) * 19.0f;
        cp.attackMs = 0.1f + std::pow (pct01 (p.compressor.attack), 2.0f) * 99.9f;
        cp.releaseMs = 10.0f + std::pow (pct01 (p.compressor.release), 2.0f) * 990.0f;
        cp.makeupDb = pct01 (p.compressor.makeup) * 24.0f;
        cp.kneeDb = pct01 (p.compressor.knee) * 24.0f;
        cp.mix = pct01 (p.compressor.mix);
        cp.sidechainHpfHz = 20.0f + pct01 (p.compressor.scHpf) * 480.0f;
        cp.type = fx::Compressor::Type::vca;
        comp.setParams (cp);
    }
}
} // namespace overlay80::fxrack
