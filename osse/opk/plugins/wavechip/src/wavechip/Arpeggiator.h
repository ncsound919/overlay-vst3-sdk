#pragma once

// ============================================================================
//  VectorWaves — Arpeggiator
//  Pure C++20, header-only. No JUCE, no allocation, no locks.
//
//  Modes:
//    0 = Up
//    1 = Down
//    2 = Up/Down (pendulum)
//    3 = Random (deterministic LCG)
//    4 = Chord (retriggers all held notes together)
// ============================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace VectorWaves {

class Arpeggiator {
public:
    static constexpr int kMaxHeldNotes = 16;

    Arpeggiator() noexcept = default;

    void prepare(double sampleRate) noexcept {
        sr_ = sampleRate > 8000.0 ? sampleRate : 44100.0;
        reset();
    }

    void reset() noexcept {
        heldCount_    = 0;
        activeCount_  = 0;
        stepIdx_      = 0;
        pendulumDir_  = 1;
        phase_        = 0.0;
        gateOpen_     = false;
    }

    void setParams(bool enabled, int mode, float rateHz, float gate, int octaves) noexcept {
        enabled_ = enabled;
        mode_    = std::clamp(mode, 0, 4);
        rateHz_  = std::clamp(rateHz, 0.5f, 30.0f);
        gate_    = std::clamp(gate, 0.1f, 1.0f);
        octaves_ = std::clamp(octaves, 1, 4);
    }

    [[nodiscard]] bool isEnabled() const noexcept { return enabled_; }
    [[nodiscard]] int heldCount() const noexcept { return heldCount_; }

    void noteOn(int midiNote, float velocity) noexcept {
        midiNote = std::clamp(midiNote, 0, 127);
        velocity = std::clamp(velocity, 0.0f, 1.0f);

        // Update velocity if already held
        for (int i = 0; i < heldCount_; ++i) {
            if (heldNotes_[i] == midiNote) {
                heldVels_[i] = velocity;
                return;
            }
        }
        if (heldCount_ >= kMaxHeldNotes) return;

        // Insert sorted ascending by MIDI note
        int pos = heldCount_;
        while (pos > 0 && heldNotes_[pos - 1] > midiNote) {
            heldNotes_[pos] = heldNotes_[pos - 1];
            heldVels_[pos]  = heldVels_[pos - 1];
            --pos;
        }
        heldNotes_[pos] = midiNote;
        heldVels_[pos]  = velocity;
        ++heldCount_;

        if (heldCount_ == 1) {
            stepIdx_     = 0;
            pendulumDir_ = 1;
            phase_       = 1.0; // trigger immediately on first note
            gateOpen_    = false;
        }
    }

    template <typename OffFn>
    void noteOff(int midiNote, OffFn&& onNoteOff) noexcept {
        int found = -1;
        for (int i = 0; i < heldCount_; ++i) {
            if (heldNotes_[i] == midiNote) { found = i; break; }
        }
        if (found >= 0) {
            for (int i = found; i < heldCount_ - 1; ++i) {
                heldNotes_[i] = heldNotes_[i + 1];
                heldVels_[i]  = heldVels_[i + 1];
            }
            --heldCount_;
        }
        if (heldCount_ == 0) {
            flushActiveNotes(onNoteOff);
            stepIdx_     = 0;
            pendulumDir_ = 1;
            phase_       = 0.0;
        }
    }

    template <typename OffFn>
    void flushActiveNotes(OffFn&& onNoteOff) noexcept {
        for (int i = 0; i < activeCount_; ++i)
            onNoteOff(activeNotes_[i]);
        activeCount_ = 0;
        gateOpen_    = false;
    }

    template <typename OnFn, typename OffFn>
    void process(int numSamples, OnFn&& onNoteOn, OffFn&& onNoteOff) noexcept {
        if (!enabled_ || heldCount_ == 0) {
            if (activeCount_ > 0)
                flushActiveNotes(onNoteOff);
            return;
        }

        const double phaseInc = static_cast<double>(rateHz_) / sr_;
        const int totalSteps  = heldCount_ * octaves_;

        for (int s = 0; s < numSamples; ++s) {
            if (phase_ >= 1.0) {
                phase_ -= 1.0;
                flushActiveNotes(onNoteOff);

                if (mode_ == 4) {
                    // Chord mode: retrigger all held notes
                    for (int i = 0; i < heldCount_; ++i) {
                        const int n = heldNotes_[i];
                        onNoteOn(n, heldVels_[i]);
                        if (activeCount_ < kMaxHeldNotes)
                            activeNotes_[activeCount_++] = n;
                    }
                } else {
                    const int idx = nextStepIndex(totalSteps);
                    const int noteIdx = idx % heldCount_;
                    const int octIdx  = idx / heldCount_;
                    const int n = std::clamp(heldNotes_[noteIdx] + octIdx * 12, 0, 127);
                    onNoteOn(n, heldVels_[noteIdx]);
                    activeNotes_[0] = n;
                    activeCount_    = 1;
                }
                gateOpen_ = true;
            }

            if (gateOpen_ && phase_ >= static_cast<double>(gate_)) {
                flushActiveNotes(onNoteOff);
            }

            phase_ += phaseInc;
        }
    }

private:
    int nextStepIndex(int totalSteps) noexcept {
        if (totalSteps <= 1) return 0;
        stepIdx_ = std::clamp(stepIdx_, 0, totalSteps - 1);
        const int current = stepIdx_;

        switch (mode_) {
            case 0: // Up
                stepIdx_ = (stepIdx_ + 1) % totalSteps;
                return current;

            case 1: { // Down
                const int downIdx = (totalSteps - 1) - current;
                stepIdx_ = (stepIdx_ + 1) % totalSteps;
                return downIdx;
            }

            case 2: { // UpDown
                stepIdx_ += pendulumDir_;
                if (stepIdx_ >= totalSteps) {
                    stepIdx_     = std::max(0, totalSteps - 2);
                    pendulumDir_ = -1;
                } else if (stepIdx_ < 0) {
                    stepIdx_     = std::min(totalSteps - 1, 1);
                    pendulumDir_ = 1;
                }
                return current;
            }

            case 3: { // Random (deterministic LCG)
                rng_ = rng_ * 1664525u + 1013904223u;
                return static_cast<int>((rng_ >> 16) % static_cast<uint32_t>(totalSteps));
            }

            default:
                return 0;
        }
    }

    double sr_       { 44100.0 };
    bool   enabled_  { false };
    int    mode_     { 0 };
    float  rateHz_   { 6.0f };
    float  gate_     { 0.65f };
    int    octaves_  { 1 };

    std::array<int, kMaxHeldNotes>   heldNotes_   {};
    std::array<float, kMaxHeldNotes> heldVels_    {};
    int                              heldCount_   { 0 };

    std::array<int, kMaxHeldNotes>   activeNotes_ {};
    int                              activeCount_ { 0 };

    int      stepIdx_     { 0 };
    int      pendulumDir_ { 1 };
    double   phase_       { 0.0 };
    bool     gateOpen_    { false };
    uint32_t rng_         { 0x12345678u };
};

} // namespace VectorWaves
