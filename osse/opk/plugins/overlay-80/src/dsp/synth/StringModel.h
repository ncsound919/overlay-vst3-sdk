#pragma once
#include "../Compat.h"
#include <vector>
#include "Resonator.h"

namespace overlay80::stringmodel {

// Digital-waveguide string (Karplus-Strong / Jaffe-Smith style) with a
// fractional-delay loop, one-pole damping filter and a small body resonator.
//
// One instance per voice. prepare() allocates; set* and render() are RT-safe.
class StringModel
{
public:
    void prepare (double sampleRate);
    void reset() noexcept;

    void setFrequency (float hz) noexcept;   // target pitch (glided by setGlide)
    void setGlide (float glide01) noexcept;  // 0..1 -> up to ~400 ms portamento
    void setDamping (float damping01) noexcept;
    void setBrightness (float brightness01) noexcept;
    void setBody (float body01) noexcept;
    void setExcite (float excite01) noexcept;
    void setDecay (float decay01) noexcept;
    void setPickPosition (float pos01) noexcept;
    void setBowPressure (float pressure01) noexcept;

    // VL1-style continuous controls: breath pressure drives the exciter (bow
    // force + breath noise), expression swells the radiated level. Both are
    // neutral at breath 0 / expression 1.
    void setBreath (float breath01) noexcept;
    void setExpression (float expression01) noexcept;

    // Per-voice twin string: a second waveguide detuned by this many cents.
    // 0 makes it exactly coincident with the first string.
    void setDetune (float cents) noexcept;

    void pluck (float velocity) noexcept;
    void setBowing (bool shouldBow) noexcept;

    // Renders numSamples into out (mono, overwrite).
    void render (float* out, int numSamples) noexcept;

    float getCurrentFrequency() const noexcept { return currentFrequency; }
    float getDelayLength() const noexcept { return (float) delaySamplesInt; }

private:
    void updateLoopFilter() noexcept;
    void updateTuning() noexcept;
    void computeLoopTuning (double hz, int& delayOut, float& coeffOut) const noexcept;
    void buildBurst (int length) noexcept;
    void writeBurst (std::vector<float>& buffer, int length, int pickDelay,
                     float vel) const noexcept;
    float processOne() noexcept;
    float readDelayed (int samples) const noexcept;
    float readDelayedB (int samples) const noexcept;

    static float bowTable (float v) noexcept;

    double sampleRate = 48000.0;
    std::vector<float> delayBuffer;
    std::vector<float> delayBufferB;
    std::vector<float> burstScratch;
    int maxDelaySamples = 0;
    int writePos = 0;

    int delaySamplesInt = 100;
    float allpassCoeff = 0.0f;
    float apPrevIn = 0.0f;
    float apPrevOut = 0.0f;
    float lpState = 0.0f;
    float dampingCoeff = 0.5f;
    float loopGain = 0.995f;

    // Second string of the pair, detuned from the first.
    int delaySamplesIntB = 100;
    float allpassCoeffB = 0.0f;
    float apPrevInB = 0.0f;
    float apPrevOutB = 0.0f;
    float lpStateB = 0.0f;
    float detuneCents = 0.0f;

    float breath01 = 0.0f;
    float expression01 = 1.0f;
    float breathLp = 0.0f;

    float targetFrequency = 220.0f;
    float currentFrequency = 220.0f;
    float glideTimeSec = 0.0f;

    float damping01 = 0.5f;
    float brightness01 = 0.5f;
    float body01 = 0.3f;
    float excite01 = 0.3f;
    float decay01 = 0.5f;
    float pickPosition = 0.25f;
    float bowPressure = 0.5f;

    bool bowing = false;
    float prevBow = 0.0f;

    Resonator body;
    juce::Random rng { 0x0bad5eed };
};

} // namespace overlay80::stringmodel
