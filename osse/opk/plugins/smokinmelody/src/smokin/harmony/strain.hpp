#pragma once

#include "smokin/music/voicing.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace smokin::harmony {

/// The nine genre "strains" Overlay Melody can smoke, alone or blended.
enum class Strain : std::uint8_t {
    trap = 0,
    drill,
    house,
    pop,
    jazz,
    gospel,
    hipHop,
    rnb,
    neoSoul,
};

inline constexpr int strainCount = 9;

[[nodiscard]] auto strainName(Strain strain) noexcept -> std::string_view;
[[nodiscard]] auto strainId(Strain strain) noexcept -> std::string_view;

/// Timing personality shared by the progression and the arranger.
/// `swing` follows the MPC model: 0 = straight, 1 = full triplet (66%).
struct Groove {
    double swing = 0.0;      // 0 straight .. 1 full triplet feel
    double syncopation = 0.5; // 0..1
    double density = 0.5;     // 0..1
    double laidBack = 0.0;    // beats the comping sits behind the grid
    double humanize = 0.25;   // timing/velocity looseness
};

enum class BassStyle : std::uint8_t {
    eight08, // trap/drill 808 root with octave answers
    walk,    // jazz quarter-note walk
    pump,    // house four-on-the-floor octave pump
    subSlide,// drill sliding sub
    slap,    // rnb/gospel/neo-soul syncopated slap
    pedal,   // pop pedal root
    soulPocket, // smooth root-fifth-octave with a chromatic approach
    eighties,   // steady 8ths with octave lifts (80s pop/yacht)
};

enum class AccentStyle : std::uint8_t {
    stabs,
    plucks,
    horns,
    none,
};

/// Probabilities of the harmonic techniques layered over the degree chain.
/// All zero means "plain diatonic".
struct HarmonyTricks {
    double secondaryDominant = 0.0; // retonicise the next chord (V7/x)
    double tritoneSub = 0.0;        // V7 -> bII7 before the tonic
    double chromaticMediant = 0.0;  // swap a chord for a third-related one
    double passingDiminished = 0.0; // a dim7 a semitone under the next root
    double backdoor = 0.0;          // ivm7 - bVII7 - I
    double minorPlagal = 0.0;       // IV -> iv before I
    double muMajor = 0.0;           // plain majors become add9 (mu major)
    double slashBass = 0.0;         // line-cliche bass under repeated roots
    double planing = 0.0;           // chromatically shift a run of chords
    double vamp = 0.0;              // repeat the opening chord pair
};

/// Harmonic personality of one strain. Degree indices are 0-based (0 = I).
struct StrainProfile {
    Strain strain = Strain::trap;
    std::array<std::array<double, 7>, 7> transitions{};
    std::array<double, 7> opening{};
    std::array<double, 7> cadence{};
    double extension = 0.5;  // chance of adding a 7th or richer
    double upperStack = 0.3; // chance of 9/11/13 once extended
    double borrowed = 0.1;   // modal interchange chance
    double sus = 0.12;       // dominant sus chance
    double altered = 0.12;   // dominant altered chance
    Groove groove{};
    BassStyle bass = BassStyle::eight08;
    AccentStyle accent = AccentStyle::stabs;
    HarmonyTricks tricks{};
    music::VoicingStyle voicing = music::VoicingStyle::close;
};

[[nodiscard]] auto strainProfile(Strain strain) noexcept -> const StrainProfile &;

/// The hand-authored profile before corpus calibration (dev/audit use).
[[nodiscard]] auto authoredStrainProfile(Strain strain) noexcept -> const StrainProfile &;

} // namespace smokin::harmony
