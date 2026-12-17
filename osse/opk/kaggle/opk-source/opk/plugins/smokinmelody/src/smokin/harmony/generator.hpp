#pragma once

#include "smokin/harmony/blend.hpp"
#include "smokin/music/key.hpp"
#include "smokin/music/progression.hpp"

#include <cstdint>
#include <vector>

namespace smokin::harmony {

struct GenerateOptions {
    music::Key key{music::PitchClass::c, music::Mode::major};
    Blend blend = single(Strain::trap);
    int bars = 4; // 2, 4 or 8 in the UI; the engine accepts 1..32
    std::uint64_t seed = 1;
    /// Multipliers on the blended colour probabilities (UI "complexity").
    double extensionScale = 1.0;
    double upperStackScale = 1.0;
    /// Lower bound on the groove swing (UI "swing" slider).
    double swingFloor = 0.0;
};

struct Generated {
    music::Progression progression;
    BlendedProfile profile;
    std::vector<int> degrees; // 0-based scale degree per bar
};

/// Generates a seeded chord progression from the blended strain profile.
/// Deterministic: the same options always produce the same progression.
[[nodiscard]] auto generateProgression(const GenerateOptions &options) -> Generated;

/// One chord for a scale degree, with strain-weighted extension/borrow colour.
[[nodiscard]] auto colourChord(const GenerateOptions &options, const BlendedProfile &profile,
                               int degree, std::uint64_t barSeed) -> music::Chord;

/// Applies the strain's harmonic techniques (mu majors, vamp, chromatic
/// mediant, passing diminished, planing, secondary dominants, minor plagal,
/// tritone substitution, backdoor cadence, line-cliche bass) to a diatonic
/// chord sequence. Deterministic from `seed`.
[[nodiscard]] auto applyHarmonyTricks(const GenerateOptions &options,
                                      const BlendedProfile &profile,
                                      std::vector<music::Chord> chords, std::uint64_t seed)
    -> std::vector<music::Chord>;

} // namespace smokin::harmony
