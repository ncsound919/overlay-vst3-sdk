#pragma once

// ============================================================================
//  VectorWaves — Filter (module M1)
//  Pure C++20, header-only. No JUCE, no allocation.
//
//  Module: Filter — one-pole and one two-pole filters.
//    OnePoleLP      — classic one-pole low-pass: y += a*(x - y)
//    OnePoleHiShelf — high-shelf for analog saturation coloring
//    TwoPoleFilter  — TPT state-variable low-pass (voice-board filter)
//
//  Coefficient rule: setCoeff() / setHiShelf() / TwoPoleFilter::setCoeff()
//  must be called at CONTROL RATE only (every kControlPeriod samples), never
//  inside the sample loop.
// ============================================================================

#include <algorithm>
#include <cmath>
#include <numbers>

namespace VectorWaves {

// ---------------------------------------------------------------------------
//  OnePoleLP — classic one-pole low-pass
// ---------------------------------------------------------------------------
class OnePoleLP {
public:
    OnePoleLP() = default;

    /// Compute coefficient from cutoff frequency and sample rate.
    /// Call at control rate only — not inside the sample loop.
    void setCoeff(float fc, float sr) noexcept {
        const float fcClamped = std::max(1.0f, std::min(fc, sr * 0.4999f));
        a_ = 1.0f - std::exp(-2.0f * static_cast<float>(std::numbers::pi_v<float>) * fcClamped / sr);
    }

    /// Process one sample. Call from the sample loop.
    [[nodiscard]] inline float process(float x) noexcept {
        y_ += a_ * (x - y_);
        return y_;
    }

    /// Reset state (e.g. on voice steal / silence).
    void reset() noexcept { y_ = 0.0f; }

    /// Current output (without advancing).
    [[nodiscard]] float output() const noexcept { return y_; }

    /// Current coefficient (for diagnostics).
    [[nodiscard]] float coeff() const noexcept { return a_; }

private:
    float a_ = 1.0f; // coefficient; 1.0 = bypass (all-pass trivially)
    float y_ = 0.0f; // filter state
};

// ---------------------------------------------------------------------------
//  OnePoleHiShelf — high-frequency shelf boost/cut
// ---------------------------------------------------------------------------
class OnePoleHiShelf {
public:
    OnePoleHiShelf() = default;

    /// Set shelf frequency and gain (in dB, positive = boost).
    /// Call at control rate only.
    void setHiShelf(float shelfHz, float gainDb, float sr) noexcept {
        const float fcClamped = std::max(1.0f, std::min(shelfHz, sr * 0.4999f));
        a_   = 1.0f - std::exp(-2.0f * static_cast<float>(std::numbers::pi_v<float>) * fcClamped / sr);
        gain_ = std::pow(10.0f, gainDb / 20.0f);
    }

    /// Process one sample.
    [[nodiscard]] inline float process(float x) noexcept {
        // LP state
        lpY_ += a_ * (x - lpY_);
        // HP = x - LP; shelf = LP + gain*HP = gain*x + (1-gain)*LP
        return gain_ * x + (1.0f - gain_) * lpY_;
    }

    void reset() noexcept { lpY_ = 0.0f; }

private:
    float a_    = 1.0f;  // LP coeff
    float gain_ = 1.0f;  // linear shelf gain
    float lpY_  = 0.0f;  // LP state
};

// ---------------------------------------------------------------------------
//  TwoPoleFilter — TPT (zero-delay-feedback) state-variable low-pass.
//
//  The M0 voice used a one-pole LPF, which has no feedback path and therefore
//  no resonance: there is nothing for component tolerance or a thermal cutoff
//  offset to act on, and the voice could only sound like a table lookup
//  followed by a gentle smoothing. This is the same topology ChipCore already
//  uses for the chip filter (stable for any g > 0), with Q held low so the
//  voice filter is a filter, not an oscillator.
//
//  resonance 0..1 maps to damping k = 2 .. 0.15 (Q 0.5 .. 3.3). The voice
//  board runs at a fixed, mild Q; tolerance trims it per unit.
//
//  Bilinear-transform coefficients are exact at any host rate and the topology
//  is unconditionally stable, so 44.1/48/96/192 kHz all behave.
// ---------------------------------------------------------------------------
class TwoPoleFilter {
public:
    TwoPoleFilter() = default;

    void setCoeff(float fc, float resonance, float sr) noexcept {
        const float nyquistLimit = sr * 0.45f;
        const float f = std::max(10.0f, std::min(fc, nyquistLimit));
        g_  = std::tan(static_cast<float>(std::numbers::pi_v<float>) * f / std::max(8000.0f, sr));
        const float res = std::max(0.0f, std::min(resonance, 1.0f));
        k_  = 2.0f - 1.85f * res;
        a1_ = 1.0f / (1.0f + g_ * (g_ + k_));
        a2_ = g_ * a1_;
    }

    [[nodiscard]] inline float process(float x) noexcept {
        return processMode(x, 0);
    }

    /// mode: 0=LP, 1=BP, 2=HP, 3=Notch
    [[nodiscard]] inline float processMode(float x, int mode) noexcept {
        const float v3 = x - ic2_;
        const float v1 = a1_ * ic1_ + a2_ * v3;
        const float v2 = ic2_ + g_ * v1;
        ic1_ = 2.0f * v1 - ic1_;
        ic2_ = 2.0f * v2 - ic2_;

        // Denormal guard: the integrator states decay toward zero forever and
        // a long release leaves them in the subnormal range.
        if (std::abs(ic1_) < 1.0e-20f) ic1_ = 0.0f;
        if (std::abs(ic2_) < 1.0e-20f) ic2_ = 0.0f;

        switch (mode) {
            case 1:  return v1;                  // Band-pass
            case 2:  return x - k_ * v1 - v2;    // High-pass
            case 3:  return x - k_ * v1;         // Notch
            default: return v2;                  // Low-pass
        }
    }

    void reset() noexcept { ic1_ = ic2_ = 0.0f; }

    [[nodiscard]] float coeffG() const noexcept { return g_; }
    [[nodiscard]] float damping() const noexcept { return k_; }

private:
    float g_  { 0.1f };    // tan(pi * fc / fs)
    float k_  { 2.0f };    // 2R damping
    float a1_ { 0.1f };
    float a2_ { 0.01f };
    float ic1_ { 0.0f };   // integrator state 1 (bandpass)
    float ic2_ { 0.0f };   // integrator state 2 (lowpass)
};

} // namespace VectorWaves
