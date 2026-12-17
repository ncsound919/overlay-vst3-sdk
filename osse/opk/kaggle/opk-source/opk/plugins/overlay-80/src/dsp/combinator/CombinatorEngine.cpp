#include "CombinatorEngine.h"
#include <algorithm>

namespace overlay80::combinator {

CombinatorEngine::CombinatorEngine()
{
    for (size_t i = 0; i < state.layers.size(); ++i)
    {
        state.layers[i].id = kSynthIds[i];
        // Default keyzones match the UI default preset.
        state.layers[i].keyLow = 24;
        state.layers[i].keyHigh = 96;
        state.layers[i].level = 80.0f;
        state.layers[i].pan = 50.0f;
        state.layers[i].fxSend = 50.0f;
        state.layers[i].enabled = true;
    }
    update();
}

int CombinatorEngine::indexOf (SynthId id) noexcept
{
    switch (id)
    {
        case SynthId::A: return 0;
        case SynthId::B: return 1;
        case SynthId::C: return 2;
        case SynthId::D: return 3;
    }
    return 0;
}

float CombinatorEngine::clamp (float v, float lo, float hi) noexcept
{
    return juce::jlimit (lo, hi, v);
}

void CombinatorEngine::setLayer (const SynthLayerParams& p)
{
    const juce::ScopedLock sl (lock);
    auto& l = state.layers[(size_t) indexOf (p.id)];
    l.id = p.id;
    l.enabled = p.enabled;
    l.solo = p.solo;
    l.mute = p.mute;
    l.level = p.level;
    l.pan = p.pan;
    l.fxSend = p.fxSend;
    l.keyLow = p.keyLow;
    l.keyHigh = p.keyHigh;
    l.glide = p.glide;
    update();
}

void CombinatorEngine::setMaster (const CombinatorParams& p)
{
    const juce::ScopedLock sl (lock);
    state.params = p;
    update();
}

void CombinatorEngine::setLayerParam (SynthId id, juce::StringRef field, float value)
{
    const juce::ScopedLock sl (lock);
    auto& l = state.layers[(size_t) indexOf (id)];
    const auto f = juce::String (field);
    if (f == "level")        l.level = clamp (value, 0.0f, 100.0f);
    else if (f == "pan")     l.pan = clamp (value, 0.0f, 100.0f);
    else if (f == "fxSend")  l.fxSend = clamp (value, 0.0f, 100.0f);
    else if (f == "keyLow")  l.keyLow = (int) clamp (value, 0.0f, 127.0f);
    else if (f == "keyHigh") l.keyHigh = (int) clamp (value, 0.0f, 127.0f);
    else if (f == "glide")   l.glide = clamp (value, 0.0f, 100.0f);
    update();
}

void CombinatorEngine::setLayerParam (SynthId id, juce::StringRef field, bool value)
{
    const juce::ScopedLock sl (lock);
    auto& l = state.layers[(size_t) indexOf (id)];
    const auto f = juce::String (field);
    if (f == "enabled")      l.enabled = value;
    else if (f == "solo")    l.solo = value;
    else if (f == "mute")    l.mute = value;
    update();
}

void CombinatorEngine::setMasterParam (juce::StringRef field, float value)
{
    const juce::ScopedLock sl (lock);
    const auto f = juce::String (field);
    if (f == "volume" || f == "masterVolume")            state.params.masterVolume = clamp (value, 0.0f, 100.0f);
    else if (f == "transpose" || f == "masterTranspose") state.params.masterTranspose = clamp (value, 0.0f, 100.0f);
    else if (f == "pitch" || f == "masterPitch")         state.params.masterPitch = clamp (value, 0.0f, 100.0f);
    else if (f == "morphX")                              state.params.morphX = clamp (value, 0.0f, 100.0f);
    else if (f == "morphY")                              state.params.morphY = clamp (value, 0.0f, 100.0f);
    update();
}

void CombinatorEngine::update()
{
    const juce::ScopedLock sl (lock);
    computeDerived (state);
}

void CombinatorEngine::computeDerived (CombinatorRuntime& runtime) noexcept
{
    runtime.anySolo = false;
    for (auto& l : runtime.layers)
        runtime.anySolo = runtime.anySolo || l.solo;

    runtime.morph = computeMorphWeightsBilinear (runtime.params.morphX, runtime.params.morphY);
    runtime.masterGainLinear = levelToLinearGain (runtime.params.masterVolume);
    runtime.transposeSemitones = masterTransposeSemitones (runtime.params.masterTranspose);
    runtime.pitchCents = masterPitchCents (runtime.params.masterPitch);

    const float morphById[4] = { runtime.morph.a, runtime.morph.b, runtime.morph.c, runtime.morph.d };

    for (size_t i = 0; i < runtime.layers.size(); ++i)
    {
        auto& l = runtime.layers[i];
        const bool audible = l.enabled && ! l.mute && (! runtime.anySolo || l.solo);

        const float levelGain = levelToLinearGain (l.level);

        // Morph is a combinator blend, but a soloed layer must stay audible even
        // when its morph weight is 0 (mixer solo overrides the morph blend).
        const float morphGain = (runtime.anySolo && l.solo) ? 1.0f : morphById[i];

        // Morph is a combinator blend; level is the channel fader.
        // If you want morph to fully replace level, multiply differently.
        l.appliedGainLinear = audible ? (levelGain * morphGain) : 0.0f;
        l.panL = panToLeftGain (l.pan);
        l.panR = panToRightGain (l.pan);
        l.fxSendLinear = juce::jlimit (0.0f, 1.0f, l.fxSend / 100.0f);

        // Keep keyzone sane.
        if (l.keyLow > l.keyHigh)
            std::swap (l.keyLow, l.keyHigh);
    }
}

const LayerRuntime& CombinatorEngine::getLayer (SynthId id) const noexcept
{
    return state.layers[(size_t) indexOf (id)];
}

bool CombinatorEngine::isLayerAudible (SynthId id) const noexcept
{
    const juce::ScopedLock sl (lock);
    return getLayer (id).appliedGainLinear > 0.00001f;
}

bool CombinatorEngine::shouldLayerReceiveNote (SynthId id, int midiNote) const noexcept
{
    const juce::ScopedLock sl (lock);
    return layerReceivesNote (state, id, midiNote);
}

float CombinatorEngine::getGlobalPitchOffsetSemitones() const noexcept
{
    const juce::ScopedLock sl (lock);
    return globalPitchOffset (state);
}

bool CombinatorEngine::layerReceivesNote (const CombinatorRuntime& runtime,
                                          SynthId id, int midiNote) noexcept
{
    const auto& l = runtime.layers[(size_t) indexOf (id)];
    if (! l.enabled || l.mute) return false;
    if (runtime.anySolo && ! l.solo) return false;
    return midiNote >= l.keyLow && midiNote <= l.keyHigh;
}

float CombinatorEngine::globalPitchOffset (const CombinatorRuntime& runtime) noexcept
{
    return (float) runtime.transposeSemitones + (runtime.pitchCents / 100.0f);
}

void CombinatorEngine::mixLayerToBuses (SynthId id,
                                        juce::AudioBuffer<float>& layerBuffer,
                                        juce::AudioBuffer<float>& masterBus,
                                        juce::AudioBuffer<float>& fxSendBus) const
{
    const juce::ScopedLock sl (lock);
    mixLayer (state, id, layerBuffer, masterBus, fxSendBus);
}

void CombinatorEngine::mixLayer (const CombinatorRuntime& runtime,
                                 SynthId id,
                                 juce::AudioBuffer<float>& layerBuffer,
                                 juce::AudioBuffer<float>& masterBus,
                                 juce::AudioBuffer<float>& fxSendBus)
{
    jassert (layerBuffer.getNumChannels() >= 2);
    jassert (masterBus.getNumChannels() >= 2);

    const auto& l = runtime.layers[(size_t) indexOf (id)];
    if (l.appliedGainLinear <= 0.00001f)
        return;

    const int numSamples = juce::jmin (layerBuffer.getNumSamples(), masterBus.getNumSamples());

    // Apply pan+gain to layer buffer in place, then sum.
    layerBuffer.applyGain (0, 0, numSamples, l.appliedGainLinear * l.panL);
    layerBuffer.applyGain (1, 0, numSamples, l.appliedGainLinear * l.panR);

    for (int ch = 0; ch < 2; ++ch)
        masterBus.addFrom (ch, 0, layerBuffer, ch, 0, numSamples);

    if (fxSendBus.getNumChannels() >= 2 && l.fxSendLinear > 0.00001f)
    {
        const int fxSamples = juce::jmin (numSamples, fxSendBus.getNumSamples());
        for (int ch = 0; ch < 2; ++ch)
            fxSendBus.addFrom (ch, 0, layerBuffer, ch, 0, fxSamples, l.fxSendLinear);
    }
}

void CombinatorEngine::applyMasterToBuffer (juce::AudioBuffer<float>& masterBus) const
{
    const juce::ScopedLock sl (lock);
    applyMasterGain (state, masterBus);
}

void CombinatorEngine::applyMasterGain (const CombinatorRuntime& runtime,
                                        juce::AudioBuffer<float>& masterBus)
{
    masterBus.applyGain (runtime.masterGainLinear);
}

} // namespace overlay80::combinator
