#pragma once

// Minimal, JUCE-free compatibility layer for the stringer DSP headers.
//
// The stringer engine (Engine.h, StringerTools.h) was written against the
// JUCE utility surface, not against JUCE's audio framework: it only uses
// jlimit/jmin/jmax, MathConstants and juce::uint32. This header provides
// exactly those names so the DSP sources stay byte-for-byte recognisable.
// It is not a JUCE replacement and nothing here is copied from JUCE: each
// helper is a one-line re-expression of the standard library operation.
//
// This follows the same pattern as beasty (BeastyPlugin.h) and temporal-delay
// (Csdsp.h) in this workspace.

#include <algorithm>
#include <cstdint>

namespace juce
{
using uint32 = std::uint32_t;

template <typename T>
constexpr T jlimit (T lower, T upper, T value) noexcept
{
    return value < lower ? lower : (value > upper ? upper : value);
}

template <typename T>
constexpr T jmin (T a, T b) noexcept
{
    return b < a ? b : a;
}

template <typename T>
constexpr T jmax (T a, T b) noexcept
{
    return a < b ? b : a;
}

template <typename T>
struct MathConstants;

template <>
struct MathConstants<float>
{
    static constexpr float pi    = 3.14159265358979323846f;
    static constexpr float twoPi = 2.0f * pi;
};

template <>
struct MathConstants<double>
{
    static constexpr double pi    = 3.14159265358979323846;
    static constexpr double twoPi = 2.0 * pi;
};
} // namespace juce
