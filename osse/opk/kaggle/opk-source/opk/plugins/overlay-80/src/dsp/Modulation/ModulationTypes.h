#pragma once
#include "../Compat.h"
#include <optional>
#include <vector>
#include "../State/PresetSchema.h"

namespace overlay80::mod {

struct ModContext
{
    double sampleRate = 44100.0;
    int blockSize = 0;
    double bpm = 120.0;
    bool isPlaying = false;
    double ppqPosition = 0.0;   // quarter notes
    bool hasTransport = false;

    float modWheel = 0.0f;      // 0..1
    float lastVelocity = 0.8f;  // 0..1
    float env2 = 0.0f;          // 0..1 (hook up from voice/env follower)
};

struct SourceValues
{
    float lfo1 = 0.0f;   // bipolar -1..+1
    float lfo2 = 0.0f;   // bipolar -1..+1
    float macro1 = 0.0f; // 0..1
    float macro2 = 0.0f;
    float macro3 = 0.0f;
    float macro4 = 0.0f;
    float modWheel = 0.0f; // 0..1
    float velocity = 0.0f; // 0..1
    float env2 = 0.0f;     // 0..1
    float step = 0.0f;     // 0..1 (global/selected lane value)
};

inline float sourceValue (const SourceValues& v, ModSourceId id)
{
    switch (id)
    {
        case ModSourceId::LFO1:   return v.lfo1;
        case ModSourceId::LFO2:   return v.lfo2;
        case ModSourceId::STEP:   return v.step;
        case ModSourceId::ENV2:   return v.env2;
        case ModSourceId::VEL:    return v.velocity;
        case ModSourceId::MODWHL: return v.modWheel;
        case ModSourceId::MACRO1: return v.macro1;
        case ModSourceId::MACRO2: return v.macro2;
        case ModSourceId::MACRO3: return v.macro3;
        case ModSourceId::MACRO4: return v.macro4;
    }
    return 0.0f;
}

struct ResolvedRouting
{
    juce::String id;
    ModSourceId source = ModSourceId::LFO1;
    juce::String targetParamKey;
    float depth = 0.0f; // -100..+100
    bool enabled = true;
};

} // namespace overlay80::mod
