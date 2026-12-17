// FX rack public API and APVTS loading. The DSP implementation is split
// across FxRackEngineImpl.h, ImplCore.cpp and Units/*.cpp.
#include "FxRackEngineImpl.h"

namespace overlay80::fxrack
{
namespace
{
// UI FX rack order, shared by the APVTS loader and its pointer cache.
constexpr std::pair<const char*, FxUnit> kUnitKeys[] = {
    { "chorus", FxUnit::Chorus }, { "phaser", FxUnit::Phaser }, { "flanger", FxUnit::Flanger },
    { "tape", FxUnit::Tape }, { "drift", FxUnit::Drift }, { "delay", FxUnit::Delay },
    { "reverse", FxUnit::Reverse }, { "glitch", FxUnit::Glitch }, { "reverb", FxUnit::Reverb },
    { "filter", FxUnit::Filter }, { "eq", FxUnit::Eq }, { "compressor", FxUnit::Compressor },
};

// Static keys for the 16 filter sequencer parameters. They must outlive the
// parameter cache: cachedParam stores a string_view of the key.
constexpr const char* kSeqStepKeys[16] = {
    "fx.filter.seqStep1",  "fx.filter.seqStep2",  "fx.filter.seqStep3",  "fx.filter.seqStep4",
    "fx.filter.seqStep5",  "fx.filter.seqStep6",  "fx.filter.seqStep7",  "fx.filter.seqStep8",
    "fx.filter.seqStep9",  "fx.filter.seqStep10", "fx.filter.seqStep11", "fx.filter.seqStep12",
    "fx.filter.seqStep13", "fx.filter.seqStep14", "fx.filter.seqStep15", "fx.filter.seqStep16",
};
} // namespace


//==============================================================================
FxRackEngine::FxRackEngine() : impl (std::make_unique<Impl>()) {}
FxRackEngine::~FxRackEngine() = default;

void FxRackEngine::prepare (double sampleRate, int samplesPerBlock, int numChannels)
{
    impl->prepare (sampleRate, samplesPerBlock, numChannels);
}

void FxRackEngine::reset() { impl->reset(); }

void FxRackEngine::setParams (const FxParams& params) { impl->setParams (params); }

void FxRackEngine::setTempo (double bpm)
{
    const double safe = bpm > 1.0 ? bpm : 120.0;
    impl->p.bpm = safe;

    if (impl->bpm == safe)
        return;

    impl->bpm = safe;
    // Tempo-synced lengths (delay, reverse, glitch) are derived in setParams().
    // Flag them dirty so the next block recomputes instead of waiting for an
    // unrelated FX parameter edit.
    impl->tempoDirty = true;
}

void FxRackEngine::setUnitEnabled (FxUnit unit, bool enabled)
{
    impl->units[(size_t) unit].enabled = enabled;
}

void FxRackEngine::setUnitRoute (FxUnit unit, SynthId synth, bool enabled)
{
    auto& r = impl->units[(size_t) unit].routeTo;
    switch (synth)
    {
        case SynthId::A: r.a = enabled; break;
        case SynthId::B: r.b = enabled; break;
        case SynthId::C: r.c = enabled; break;
        case SynthId::D: r.d = enabled; break;
    }
}

bool FxRackEngine::isUnitEnabled (FxUnit unit) const { return impl->units[(size_t) unit].enabled; }

bool FxRackEngine::unitAllowsSource (FxUnit unit, SynthId synth) const
{
    return impl->units[(size_t) unit].routeTo.allows (synth);
}

void FxRackEngine::process (juce::AudioBuffer<float>& wetBus) { impl->process (wetBus); }

}
