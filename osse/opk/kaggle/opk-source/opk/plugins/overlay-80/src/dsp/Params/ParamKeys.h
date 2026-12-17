#pragma once

#include "../Compat.h"
#include <optional>
#include "../State/PresetSchema.h"

namespace overlay80::params {

// Canonical UI param keys (must match React UI exactly):
//   synth.{A|B|C|D}.{param}
//   fx.{unit}.{param}
//   macro.{MACRO1..4}
//   mod.{LFO1|LFO2}.{rate|phase|shape|sync}
//   master.{volume|transpose|pitch}
//   morph.{x|y}   (the morph pad keys are not under "master.")

struct ParsedParamKey
{
    juce::String scope;   // synth|fx|macro|mod|master
    juce::String id;      // A/B/C/D, chorus, MACRO1, LFO1, volume...
    juce::String field;   // cutoff, rate, ...
};

inline std::optional<ParsedParamKey> parseParamKey (juce::StringRef key)
{
    auto parts = juce::StringArray::fromTokens (juce::String (key), ".", "");
    parts.trim();
    parts.removeEmptyStrings();

    if (parts.size() >= 3)
    {
        // Field can itself contain dots (e.g. "synth.A.arp.enabled",
        // "fx.delay.routeTo.A").
        juce::String field;
        for (int i = 2; i < parts.size(); ++i)
            field << (i > 2 ? "." : "") << parts[i];
        return ParsedParamKey { parts[0], parts[1], field };
    }

    if (parts.size() == 2)
        return ParsedParamKey { parts[0], parts[1], {} };

    return std::nullopt;
}

inline juce::String synthParamKey (SynthId id, juce::StringRef field)
{
    return "synth." + synthIdToString (id) + "." + field;
}

// ---------------------------------------------------------- audio path keys
// The audio thread reads these keys every block. They are constexpr literals
// because synthParamKey() builds a juce::String and would allocate. This table
// is the single source of truth for the audio path, and the Params tests check
// every entry against the real APVTS layout: a renamed parameter fails a test
// instead of silently disabling its modulation.
namespace audio
{
inline constexpr const char* synthCutoffKey (SynthId id)
{
    switch (id)
    {
        case SynthId::A: return "synth.A.cutoff";
        case SynthId::B: return "synth.B.cutoff";
        case SynthId::C: return "synth.C.cutoff";
        case SynthId::D: return "synth.D.cutoff";
    }
    return "synth.A.cutoff";
}

inline constexpr const char* synthDSubOrIndexKey  = "synth.D.subOrIndex";
inline constexpr const char* synthDShapeOrFoldKey = "synth.D.shapeOrFold";

inline constexpr std::array<const char*, 6> synthModulationKeys {
    synthCutoffKey (SynthId::A),
    synthCutoffKey (SynthId::B),
    synthCutoffKey (SynthId::C),
    synthCutoffKey (SynthId::D),
    synthDSubOrIndexKey,
    synthDShapeOrFoldKey
};
} // namespace audio

inline juce::String fxParamKey (juce::StringRef unit, juce::StringRef field)
{
    return "fx." + unit + "." + field;
}

inline juce::String macroParamKey (int index1to4)
{
    jassert (index1to4 >= 1 && index1to4 <= 4);
    return "macro.MACRO" + juce::String (index1to4);
}

inline juce::String modParamKey (juce::StringRef lfoId, juce::StringRef field)
{
    return "mod." + lfoId + "." + field;
}

inline juce::String masterParamKey (juce::StringRef field)
{
    return "master." + field;
}

// APVTS parameter IDs: keep identical to UI keys for zero-friction bridge.
// (Dots are valid in JUCE String parameter IDs.)
inline juce::String toParamID (juce::StringRef uiKey) { return juce::String (uiKey); }
inline juce::String fromParamID (juce::StringRef paramID) { return juce::String (paramID); }

inline bool isSynthParam (juce::StringRef key)  { return juce::String (key).startsWith ("synth."); }
inline bool isFxParam (juce::StringRef key)     { return juce::String (key).startsWith ("fx."); }
inline bool isMacroParam (juce::StringRef key)  { return juce::String (key).startsWith ("macro."); }
inline bool isMasterParam (juce::StringRef key) { return juce::String (key).startsWith ("master."); }
inline bool isModParam (juce::StringRef key)    { return juce::String (key).startsWith ("mod."); }

} // namespace overlay80::params
