#pragma once
#include "../Compat.h"
#include <array>
#include "SolinaPhaseGenerator.h"

namespace overlay80::stringmodel {

// Solina-style BBD ensemble, modelled at circuit level:
//
//   input -> 12 kHz anti-alias filter -> three TCA350-style BBD lines
//   BBD clocks modulated by two 3-phase generators (slow chorus + fast
//   vibrato, 0/120/240 degrees each, summed per line and diode-bent)
//   -> tap mixing (1+2 left, 2+3 right on the hardware output stage)
//
// The BBD is modelled as a clocked bucket brigade: the delay is set by the
// clock (stages / (2 * clock)), the output is held between clock edges, the
// bucket input saturates softly (charge transfer) and a small clock noise and
// clock-feedthrough floor is added. Mono in, mono or stereo out.
//
// prepare() allocates; the rest is RT-safe.
class EnsembleChorus
{
public:
    void prepare (double sampleRate);
    void reset() noexcept;

    void setDepth (float depth01) noexcept { depth = juce::jlimit (0.0f, 1.0f, depth01); }
    void setMix (float mix01) noexcept { mix = juce::jlimit (0.0f, 1.0f, mix01); }
    void setWidth (float width01) noexcept { width = juce::jlimit (0.0f, 1.0f, width01); }

    void setRates (float chorusHz, float vibratoHz) noexcept
    {
        chorusRate = juce::jlimit (0.01f, 20.0f, chorusHz);
        vibratoRate = juce::jlimit (0.01f, 20.0f, vibratoHz);
        chorusGen.setRate (chorusRate);
        vibratoGen.setRate (vibratoRate);
    }

    // Centre BBD delay. The original TCA350 (185 stages) implies a clock in
    // the 20-40 kHz area for a few milliseconds of delay.
    void setCentreDelayMs (float ms) noexcept { centreDelayMs = juce::jlimit (1.0f, 12.0f, ms); }
    void setBbdStages (int stages) noexcept { bbdStages = juce::jlimit (64, 4096, stages); }

    // Mono in/out.
    void process (float* data, int numSamples) noexcept;

    // Mono input is taken from `left`; both channels are written as output.
    void process (float* left, float* right, int numSamples) noexcept;

private:
    // Sized for the maximum centre delay (12 ms) plus modulation at high
    // sample rates: 12 ms + 1.65 ms at 384 kHz is ~5250 samples.
    static constexpr int kBufferSize = 8192;

    struct BbdLine
    {
        float hold = 0.0f;
        float clockPhase = 0.0f;
        float noise = 0.0f;
        float clockBleed = 0.0f;
    };

    void processImpl (float* left, float* right, int numSamples) noexcept;
    float readLine (int line, float delaySamples) const noexcept;
    void updateInputFilter() noexcept;
    float processInputFilter (float x) noexcept;

    std::array<std::array<float, kBufferSize>, 3> lines {};
    std::array<BbdLine, 3> bbd {};
    SolinaPhaseGenerator chorusGen, vibratoGen;

    // 12 kHz 2nd-order Butterworth anti-alias filter (pre-BBD stage).
    float ifB0 = 1.0f, ifB1 = 0.0f, ifB2 = 0.0f, ifA1 = 0.0f, ifA2 = 0.0f;
    float ifZ1 = 0.0f, ifZ2 = 0.0f;

    int writePos = 0;
    double sampleRate = 48000.0;
    float depth = 0.5f;
    float mix = 1.0f;
    float width = 1.0f;
    float chorusRate = 0.6f;
    float vibratoRate = 6.0f;
    float centreDelayMs = 3.5f;
    int bbdStages = 185;
    juce::Random rng { 0x50c0ffee };
};

} // namespace overlay80::stringmodel
