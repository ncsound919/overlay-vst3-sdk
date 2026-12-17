#include "WavetableLayerProcessor.h"

#include <cmath>

namespace overlay80::wt {

void WavetableLayerProcessor::prepare (double sampleRate, int maximumBlockSize, int oversamplingLog2)
{
    baseSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    osLog2 = juce::jlimit (0, 3, oversamplingLog2);

    // Polyphase IIR half-band: low CPU/latency, fine for a synth voice.
    oversampling = std::make_unique<juce::dsp::Oversampling<float>> (
        1,
        (size_t) osLog2,
        juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR,
        true,
        false);

    oversampling->initProcessing ((size_t) juce::jmax (1, maximumBlockSize));
    oversampling->reset();

    oscillator.prepare (baseSampleRate * (double) (1 << osLog2));
    oscillator.reset();
}

void WavetableLayerProcessor::reset() noexcept
{
    if (oversampling != nullptr)
        oversampling->reset();
    oscillator.reset();
}

void WavetableLayerProcessor::setTable (const Wavetable* table) noexcept
{
    oscillator.setTable (table);
}

void WavetableLayerProcessor::setFrequency (float hz) noexcept
{
    oscillator.setFrequency (hz);
}

void WavetableLayerProcessor::setFramePosition (float pos01) noexcept
{
    oscillator.setFramePosition (pos01);
}

void WavetableLayerProcessor::setShape (float shape01) noexcept
{
    const float s = juce::jlimit (0.0f, 1.0f, shape01);

    // Centre is neutral: left half = phase warp, right half = wave folding.
    warpAmount = s < 0.5f ? (s * 2.0f - 1.0f) : 0.0f;
    foldAmount = s > 0.5f ? (s * 2.0f - 1.0f) : 0.0f;
    oscillator.setWarp (warpAmount);
}

void WavetableLayerProcessor::setDrive (float drive01) noexcept
{
    driveAmount = juce::jlimit (0.0f, 1.0f, drive01);
}

void WavetableLayerProcessor::setLevel (float level01) noexcept
{
    level = juce::jlimit (0.0f, 1.0f, level01);
}

float WavetableLayerProcessor::foldSample (float x, float amount) noexcept
{
    // Sine folder with a dry crossfade so amount 0 is exactly transparent.
    const float gain = 1.0f + 5.0f * amount;
    const float folded = std::sin (x * gain * juce::MathConstants<float>::halfPi);
    return x + amount * (folded - x);
}

void WavetableLayerProcessor::process (juce::AudioBuffer<float>& buffer) noexcept
{
    if (oversampling == nullptr || buffer.getNumChannels() < 1 || buffer.getNumSamples() <= 0)
        return;

    jassert (buffer.getNumChannels() == 1);

    juce::ScopedNoDenormals noDenormals;

    juce::dsp::AudioBlock<float> block (buffer.getArrayOfWritePointers(),
                                       1,
                                       0,
                                       (size_t) buffer.getNumSamples());

    auto upBlock = oversampling->processSamplesUp (block);
    float* data = upBlock.getChannelPointer (0);
    const size_t n = upBlock.getNumSamples();

    for (size_t i = 0; i < n; ++i)
    {
        float s = oscillator.getNextSample();

        if (foldAmount > 0.0f)
            s = foldSample (s, foldAmount);

        if (driveAmount > 0.0f)
        {
            const float gain = 1.0f + 5.0f * driveAmount;
            const float sat = std::tanh (s * gain);
            s += driveAmount * (sat - s);
        }

        data[i] = s * level;
    }

    oversampling->processSamplesDown (block);
}

int WavetableLayerProcessor::getLatencySamples() const noexcept
{
    return oversampling != nullptr ? juce::roundToInt (oversampling->getLatencyInSamples()) : 0;
}

double WavetableLayerProcessor::getOversampledRate() const noexcept
{
    return baseSampleRate * (double) (1 << osLog2);
}

} // namespace overlay80::wt
