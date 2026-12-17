#pragma once

#include "../Compat.h"
#include <array>
#include <map>
#include <optional>
#include <vector>

namespace overlay80 {

// Mirrors the React UI schema (src/types/synth.ts).
// Keep names/ranges aligned with the UI so the WebView bridge is 1:1.

enum class SynthId { A, B, C, D };
inline constexpr std::array<SynthId, 4> kSynthIds { SynthId::A, SynthId::B, SynthId::C, SynthId::D };

inline juce::String synthIdToString (SynthId id)
{
    switch (id)
    {
        case SynthId::A: return "A";
        case SynthId::B: return "B";
        case SynthId::C: return "C";
        case SynthId::D: return "D";
    }
    return "A";
}

inline std::optional<SynthId> synthIdFromString (juce::StringRef s)
{
    const juce::String str = s;
    if (str == "A") return SynthId::A;
    if (str == "B") return SynthId::B;
    if (str == "C") return SynthId::C;
    if (str == "D") return SynthId::D;
    return std::nullopt;
}

enum class ModSourceId { LFO1, LFO2, STEP, ENV2, VEL, MODWHL, MACRO1, MACRO2, MACRO3, MACRO4 };

inline juce::String toString (ModSourceId s)
{
    switch (s)
    {
        case ModSourceId::LFO1:   return "LFO1";
        case ModSourceId::LFO2:   return "LFO2";
        case ModSourceId::STEP:   return "STEP";
        case ModSourceId::ENV2:   return "ENV2";
        case ModSourceId::VEL:    return "VEL";
        case ModSourceId::MODWHL: return "MODWHL";
        case ModSourceId::MACRO1: return "MACRO1";
        case ModSourceId::MACRO2: return "MACRO2";
        case ModSourceId::MACRO3: return "MACRO3";
        case ModSourceId::MACRO4: return "MACRO4";
    }
    return "LFO1";
}

inline std::optional<ModSourceId> modSourceFromString (juce::StringRef s)
{
    static const std::map<juce::String, ModSourceId> map {
        { "LFO1", ModSourceId::LFO1 }, { "LFO2", ModSourceId::LFO2 },
        { "STEP", ModSourceId::STEP }, { "ENV2", ModSourceId::ENV2 },
        { "VEL", ModSourceId::VEL },   { "MODWHL", ModSourceId::MODWHL },
        { "MACRO1", ModSourceId::MACRO1 }, { "MACRO2", ModSourceId::MACRO2 },
        { "MACRO3", ModSourceId::MACRO3 }, { "MACRO4", ModSourceId::MACRO4 },
    };
    auto it = map.find (juce::String (s));
    if (it != map.end()) return it->second;
    return std::nullopt;
}

enum class LfoShape { Sine, Tri, Saw, Square, SampleHold };

inline juce::String toString (LfoShape s)
{
    switch (s)
    {
        case LfoShape::Sine:       return "SINE";
        case LfoShape::Tri:        return "TRI";
        case LfoShape::Saw:        return "SAW";
        case LfoShape::Square:     return "SQUARE";
        case LfoShape::SampleHold: return "S&H";
    }
    return "SINE";
}

inline LfoShape lfoShapeFromString (juce::StringRef s)
{
    const auto t = juce::String (s).trim().toUpperCase();
    if (t == "TRI") return LfoShape::Tri;
    if (t == "SAW") return LfoShape::Saw;
    if (t == "SQUARE") return LfoShape::Square;
    if (t == "S&H" || t == "SH" || t == "SAMPLEHOLD") return LfoShape::SampleHold;
    return LfoShape::Sine;
}

struct ModSourceConfig
{
    ModSourceId id = ModSourceId::LFO1;
    juce::String label;     // "LFO 1"
    LfoShape shape = LfoShape::Sine;
    float rate = 28.0f;     // 0..100 (UI)
    bool sync = true;
    float phase = 0.0f;     // 0..100 (UI)
};

struct ModulationRouting
{
    juce::String id;
    ModSourceId source = ModSourceId::LFO1;
    juce::String targetParamKey;  // e.g. "synth.A.cutoff"
    juce::String targetLabel;
    float depth = 0.0f;           // -100..+100
    std::optional<int> hostAutomationId;
    bool enabled = true;
};

enum class RateDiv { Div1_4, Div1_8, Div1_16, Div1Bar };

inline juce::String toString (RateDiv d)
{
    switch (d)
    {
        case RateDiv::Div1_4:  return "1/4";
        case RateDiv::Div1_8:  return "1/8";
        case RateDiv::Div1_16: return "1/16";
        case RateDiv::Div1Bar: return "1 BAR";
    }
    return "1/8";
}

inline RateDiv rateDivFromString (juce::StringRef s)
{
    const auto t = juce::String (s).trim().toUpperCase();
    if (t == "1/4") return RateDiv::Div1_4;
    if (t == "1/16") return RateDiv::Div1_16;
    if (t == "1 BAR" || t == "1BAR") return RateDiv::Div1Bar;
    return RateDiv::Div1_8;
}

inline double rateDivToQuarterNotes (RateDiv d)
{
    switch (d)
    {
        case RateDiv::Div1_4:  return 1.0;
        case RateDiv::Div1_8:  return 0.5;
        case RateDiv::Div1_16: return 0.25;
        case RateDiv::Div1Bar: return 4.0;
    }
    return 0.5;
}

struct AutomationLane
{
    juce::String id;
    juce::String paramKey;
    juce::String paramLabel;
    bool enabled = true;
    RateDiv rateDiv = RateDiv::Div1_8;
    std::array<float, 16> steps {}; // 0..100
};

struct MacroControl
{
    juce::String id;   // "MACRO1"..
    juce::String name;
    float value = 0.0f; // 0..100
};

struct SynthLayerParams
{
    SynthId id = SynthId::A;
    juce::String name;
    bool enabled = true;
    bool solo = false;
    bool mute = false;

    float level = 80.0f;   // 0..100
    float pan = 50.0f;     // 0..100 (50 center)
    float fxSend = 50.0f;  // 0..100
    int keyLow = 24;
    int keyHigh = 96;
    float glide = 0.0f;    // 0..100

    // Full synth params exist in UI; add here as the DSP layer expands.
};

struct CombinatorParams
{
    float masterVolume = 78.0f;    // 0..100
    float masterTranspose = 50.0f; // 0..100, 50 = 0st
    float masterPitch = 50.0f;     // 0..100, 50 = 0c
    float morphX = 50.0f;          // 0..100
    float morphY = 50.0f;          // 0..100
};

} // namespace overlay80
