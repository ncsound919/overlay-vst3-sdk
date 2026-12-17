#pragma once
#include "../Compat.h"
#include <array>
#include <atomic>
#include "../State/PresetSchema.h"
#include "Morph.h"

namespace overlay80::combinator {

struct LayerRuntime
{
    SynthId id = SynthId::A;
    bool enabled = true;
    bool solo = false;
    bool mute = false;

    float level = 80.0f;   // 0..100
    float pan = 50.0f;     // 0..100
    float fxSend = 50.0f;  // 0..100
    int keyLow = 24;       // MIDI note
    int keyHigh = 96;      // MIDI note
    float glide = 0.0f;    // 0..100

    // Computed (per block)
    float appliedGainLinear = 1.0f; // includes level * morph * solo/mute/enabled
    float panL = 1.0f;
    float panR = 1.0f;
    float fxSendLinear = 0.5f;
};

struct CombinatorRuntime
{
    CombinatorParams params;
    std::array<LayerRuntime, 4> layers {};

    MorphWeights morph;
    bool anySolo = false;
    float masterGainLinear = 1.0f;
    int transposeSemitones = 0;
    float pitchCents = 0.0f;
};

class CombinatorEngine
{
public:
    CombinatorEngine();

    void setLayer (const SynthLayerParams& p);
    void setMaster (const CombinatorParams& p);

    void setLayerParam (SynthId id, juce::StringRef field, float value);
    void setLayerParam (SynthId id, juce::StringRef field, bool value);
    void setMasterParam (juce::StringRef field, float value);

    // Call when any param changes (or once per block before rendering).
    void update();

    // ---- lock-free audio-thread API -------------------------------------
    // The audio thread keeps its own CombinatorRuntime, fills the raw fields
    // from the parameter values and calls computeDerived() once per block. The
    // helpers below only touch that caller-owned copy: no lock, no shared state.
    static void computeDerived (CombinatorRuntime& runtime) noexcept;

    static bool layerReceivesNote (const CombinatorRuntime& runtime,
                                   SynthId id, int midiNote) noexcept;
    static float globalPitchOffset (const CombinatorRuntime& runtime) noexcept;

    static void mixLayer (const CombinatorRuntime& runtime,
                          SynthId id,
                          juce::AudioBuffer<float>& layerBuffer,
                          juce::AudioBuffer<float>& masterBus,
                          juce::AudioBuffer<float>& fxSendBus);

    static void applyMasterGain (const CombinatorRuntime& runtime,
                                 juce::AudioBuffer<float>& masterBus);

    const CombinatorRuntime& getState() const noexcept { return state; }
    const LayerRuntime& getLayer (SynthId id) const noexcept;

    bool isLayerAudible (SynthId id) const noexcept;
    bool shouldLayerReceiveNote (SynthId id, int midiNote) const noexcept;

    // Utility for MIDI dispatch: transpose/pitch in semitones (cents converted).
    float getGlobalPitchOffsetSemitones() const noexcept;

    // Apply combinator mixing to a layer stereo buffer (in place) and add to master/fx buses.
    // layerBuffer must be stereo.
    void mixLayerToBuses (SynthId id,
                          juce::AudioBuffer<float>& layerBuffer,
                          juce::AudioBuffer<float>& masterBus,
                          juce::AudioBuffer<float>& fxSendBus) const;

    // Master bus post gain (call after summing layers/FX returns).
    void applyMasterToBuffer (juce::AudioBuffer<float>& masterBus) const;

private:
    static int indexOf (SynthId id) noexcept;
    static float clamp (float v, float lo, float hi) noexcept;

    // The UI bridge mutates this engine from the message thread while the
    // audio thread processes. CriticalSection is re-entrant, so nested calls
    // (setLayer -> update) are safe.
    mutable juce::CriticalSection lock;

    CombinatorRuntime state;
};

} // namespace overlay80::combinator
