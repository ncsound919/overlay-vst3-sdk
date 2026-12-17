#pragma once
#include "../Compat.h"
#include <array>
#include <vector>
#include <unordered_map>
#include "../State/PresetSchema.h"
#include "../Params/ParamKeys.h"
#include "Lfo.h"
#include "StepLane.h"
#include "ModMatrix.h"

namespace overlay80::mod {

// Central modulation/combinator-adjacent modulation sector.
// - Owns LFO1/LFO2, macro values, MIDI/global sources, automation lanes, routing matrix.
// - Evaluates per audio block.
// - Provides modulated parameter values for synth/FX/combinator consumers.
//
// Threading: the audio thread never takes a lock.
//  - User edits (routings, lanes) are published to the audio thread through a
//    two-bank mailbox. The audio thread copies the newest bank at block start
//    and never waits; if an edit is in progress it keeps the previous bank for
//    one more block. Only the message thread may wait.
//  - LFO numbers and macro values are atomics, so either thread can write them.
//  - The message-thread model (routings, lanes, LFO labels) is touched only by
//    the message thread, so it needs no lock either.
class ModulationEngine
{
public:
    ModulationEngine();

    void prepare (double sampleRate, int maxBlockSize);

    // ---- message-thread API ---------------------------------------------
    void setLfoConfig (const ModSourceConfig& cfg);
    void setMacro (const juce::String& macroId, float value0to100);
    void setMacro (int macroIndex0to3, float value0to100) noexcept;
    void setMacros (const std::vector<MacroControl>& macros);

    void setRoutings (std::vector<ModulationRouting> r);
    void upsertRouting (const ModulationRouting& r);
    void removeRouting (const juce::String& routingId);
    void toggleRoutingEnabled (const juce::String& routingId);

    void setAutomationLanes (std::vector<AutomationLane> lanes);
    void upsertAutomationLane (const AutomationLane& lane);
    void removeAutomationLane (const juce::String& laneId);

    void setModWheel (float value01);
    void setLastVelocity (float value01);
    void setEnv2 (float value01);

    // ---- audio-thread API (no locks, no allocation) ---------------------
    // Copy the newest published user edits. Never waits: if the message thread
    // is publishing, this block keeps the previous configuration.
    void beginAudioBlock() noexcept;

    // LFO numbers from the parameter values. Atomic, safe on either thread.
    void setLfoNumbers (ModSourceId id, float rate0to100, float phase0to100,
                        bool sync, int shapeIndex) noexcept;

    // Per-block evaluation. Call once per processBlock.
    void processBlock (const ModContext& ctx);

    // Query modulated value. baseValue is the APVTS/base value in the same unit/range.
    float getModulatedValue (juce::StringRef targetParamKey,
                             float baseValue,
                             float rangeMin,
                             float rangeMax) const;

    // Convenience for 0..100 UI params.
    float getModulated0to100 (juce::StringRef targetParamKey, float baseValue) const;

    // True when any enabled routing targets a key with this prefix, e.g. "fx.".
    // Reads the audio-thread copy; call it from the audio thread.
    bool hasRoutingTargetPrefix (juce::StringRef prefix) const noexcept;

    // Message-thread views. The audio thread never writes these.
    const ModMatrix& getMatrix() const noexcept { return matrix; }
    const std::vector<AutomationLane>& getLanes() const noexcept { return lanes; }
    std::vector<ModulationRouting> getRoutingsCopy() const;
    std::vector<AutomationLane> getLanesCopy() const;

    // Telemetry (atomics). Safe from the message thread.
    SourceValues getSourceValues() const noexcept;
    float getLfoValue (ModSourceId id) const noexcept;
    int getLaneCurrentStep (const juce::String& laneId) const noexcept;

    const ModSourceConfig& getLfoConfigRef (ModSourceId id) const noexcept;
    ModSourceConfig getLfoConfig (ModSourceId id) const;

    // Maps UI "Add to Preset Automation Lane" / routing interactions.
    static ModulationRouting makeRouting (ModSourceId source,
                                          const juce::String& targetParamKey,
                                          const juce::String& targetLabel,
                                          float depth);

private:
    static constexpr int maxAudioRoutings = 128;
    static constexpr int maxAudioLanes = 16;
    static constexpr int maxKeyLength = 64;
    static constexpr int numTelemetrySources = 10;

    // Audio-thread form of a routing. Fixed size and plain data: no strings, no
    // allocation, so the audio thread can copy a whole list.
    struct AudioRouting
    {
        int source = 0;
        float depth = 0.0f;
        bool enabled = false;
        char key[maxKeyLength] {};
    };

    struct AudioLane
    {
        bool enabled = false;
        int rateDiv = 2;
        std::array<float, 16> steps {};
        char key[maxKeyLength] {};
    };

    struct AudioConfig
    {
        std::array<AudioRouting, maxAudioRoutings> routings {};
        int numRoutings = 0;
        std::array<AudioLane, maxAudioLanes> lanes {};
        int numLanes = 0;
    };

    struct LaneState
    {
        double phaseSamples = 0.0;
        float current = 0.0f;
        int step = -1;
    };

    static float clamp01 (float v) noexcept { return juce::jlimit (0.0f, 1.0f, v); }
    static void setKey (char (&destination)[maxKeyLength], const juce::String& text) noexcept;

    void makeAudioConfig (AudioConfig& destination) const;
    void publishAudioConfig();

    float laneContribution (juce::StringRef targetParamKey, float rangeMin, float rangeMax) const noexcept;
    void storeSourceTelemetry() noexcept;
    SourceValues loadSourceTelemetry() const noexcept;

    double sampleRate = 44100.0;
    int maxBlockSize = 512;

    // Message-thread model.
    Lfo lfo1;
    Lfo lfo2;
    ModMatrix matrix;
    std::vector<AutomationLane> lanes;

    // Atomics shared with the audio thread.
    std::array<std::atomic<float>, 4> macroValues;
    std::array<std::atomic<float>, numTelemetrySources> sourceTelemetry;
    std::array<std::atomic<int>, maxAudioLanes> laneStepTelemetry;

    // Message-thread copy of the last published lane order, for telemetry.
    std::array<juce::String, maxAudioLanes> publishedLaneIds;
    int numPublishedLanes = 0;

    // Two-bank mailbox for user edits. Only the message thread waits.
    std::array<AudioConfig, 2> configBanks {};
    std::atomic<int> publishedConfig { 0 };
    std::atomic<int> publishedVersion { 0 };
    std::atomic<int> configInUse { -1 };
    std::atomic<int> configWriting { -1 };

    // Audio-thread runtime.
    AudioConfig audioConfig;
    int appliedVersion = 0;
    std::array<LaneState, maxAudioLanes> laneStates {};
    SourceValues sources;
};

} // namespace overlay80::mod
