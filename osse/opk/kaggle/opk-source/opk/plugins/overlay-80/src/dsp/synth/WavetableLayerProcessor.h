#pragma once
#include "../Compat.h"
#include <memory>
#include "WavetableOscillator.h"

namespace overlay80::wt {

// One wavetable layer (SYNTH B "Athena" in the UI):
//   oscillator -> warp / wave folder / tanh drive -> juce::dsp::Oversampling -> level
//
// UI mapping (src/components/pages/QuadSynthGrid.tsx):
//   subOrIndex  -> setFramePosition (0..100 -> frame #01..#64)
//   shapeOrFold -> setShape (0..100: warp below 50, fold above 50)
//   drive       -> setDrive
//   level       -> setLevel
//
// Processing is mono: the combinator handles pan/stereo afterwards.
// prepare() allocates and must be called from the message thread; process()
// and the setters are real-time safe.
class WavetableLayerProcessor
{
public:
    void prepare (double sampleRate, int maximumBlockSize, int oversamplingLog2 = 1);
    void reset() noexcept;

    void setTable (const Wavetable* table) noexcept;
    void setFrequency (float hz) noexcept;
    void setFramePosition (float pos01) noexcept;
    void setShape (float shape01) noexcept;
    void setDrive (float drive01) noexcept;
    void setLevel (float level01) noexcept;

    // Off reproduces the original PPG oscillator's aliasing (mip 0 only).
    void setBandLimitEnabled (bool enabled) noexcept { oscillator.setBandLimitEnabled (enabled); }
    bool isBandLimitEnabled() const noexcept { return oscillator.isBandLimitEnabled(); }

    // Mono in-place processing. Buffer must hold exactly 1 channel.
    void process (juce::AudioBuffer<float>& buffer) noexcept;

    int getLatencySamples() const noexcept;
    double getOversampledRate() const noexcept;

private:
    static float foldSample (float x, float amount) noexcept;

    WavetableOscillator oscillator;
    std::unique_ptr<juce::dsp::Oversampling<float>> oversampling;
    double baseSampleRate = 48000.0;
    int osLog2 = 1;
    float warpAmount = 0.0f;
    float foldAmount = 0.0f;
    float driveAmount = 0.0f;
    float level = 1.0f;
};

} // namespace overlay80::wt
