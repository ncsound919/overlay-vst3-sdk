#include "WavetableVoice.h"

#include <cmath>

namespace overlay80::wt {

namespace {
// 4x: at 2x the wave folder's sidebands above the host Nyquist fold back.
constexpr int kVoiceOversamplingLog2 = 2;

float to01 (float v) noexcept { return juce::jlimit (0.0f, 1.0f, v / 100.0f); }
float square (float x) noexcept { return x * x; }

float midiToHz (float note) noexcept
{
    return 440.0f * std::exp2 ((note - 69.0f) / 12.0f);
}
} // namespace

void WavetableVoice::TptFilter::set (float cutoffHz, float resonance01) noexcept
{
    const auto cutoff = juce::jlimit (10.0f, sr * 0.45f, cutoffHz);
    const auto res = juce::jlimit (0.0f, 0.95f, resonance01);

    const auto g = std::tan (juce::MathConstants<float>::pi * cutoff / sr);
    k = 2.0f - 2.0f * res;

    a1 = 1.0f / (1.0f + g * (g + k));
    a2 = g * a1;
    a3 = g * a2;

    // The first stage of LP24 runs without resonance, so the resonance knob
    // keeps the same strength as in the 12 dB modes instead of doubling.
    b1 = 1.0f / (1.0f + g * (g + 2.0f));
    b2 = g * b1;
    b3 = g * b2;
}

void WavetableVoice::TptFilter::step (float v0, float& low, float& band) noexcept
{
    const auto v3 = v0 - ic2;
    const auto v1 = a1 * ic1 + a2 * v3;
    const auto v2 = ic2 + a2 * ic1 + a3 * v3;

    ic1 = 2.0f * v1 - ic1;
    ic2 = 2.0f * v2 - ic2;

    low = v2;
    band = v1;
}

float WavetableVoice::TptFilter::processLow (float v0) noexcept
{
    float low = 0.0f, band = 0.0f;
    step (v0, low, band);
    return low;
}

float WavetableVoice::TptFilter::processLow24 (float v0) noexcept
{
    const auto v3 = v0 - ic2b;
    const auto v1 = b1 * ic1b + b2 * v3;
    const auto v2 = ic2b + b2 * ic1b + b3 * v3;

    ic1b = 2.0f * v1 - ic1b;
    ic2b = 2.0f * v2 - ic2b;

    return processLow (v2);
}

float WavetableVoice::TptFilter::processBand (float v0) noexcept
{
    float low = 0.0f, band = 0.0f;
    step (v0, low, band);
    return band;
}

float WavetableVoice::TptFilter::processHigh (float v0) noexcept
{
    float low = 0.0f, band = 0.0f;
    step (v0, low, band);
    return v0 - k * band - low;
}

void WavetableVoice::prepare (double newSampleRate, int maximumBlockSize)
{
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;

    processor.prepare (sampleRate, maximumBlockSize, kVoiceOversamplingLog2);
    monoBuffer.setSize (1, juce::jmax (1, maximumBlockSize), false, true, true);
    filter.setSampleRate (sampleRate);
    dcBlocker.setSampleRate (sampleRate);

    reset();
}

void WavetableVoice::reset() noexcept
{
    processor.reset();
    monoBuffer.clear();
    filter.reset();
    dcBlocker.reset();

    midiNote = -1;
    velocity = 0.8f;
    currentFrequency = 440.0f;
    targetFrequency = 440.0f;

    stage = Stage::idle;
    envValue = 0.0f;
    sampleCounter = 0;
    chunkFrequency = 440.0f;

    active = false;
}

void WavetableVoice::setTable (const Wavetable* table) noexcept
{
    processor.setTable (table);
}

void WavetableVoice::noteOn (int note, float velocity01) noexcept
{
    const bool wasSounding = active && stage != Stage::idle;

    midiNote = note;
    velocity = juce::jlimit (0.0f, 1.0f, velocity01);

    if (! wasSounding)
        currentFrequency = midiToHz ((float) note);

    targetFrequency = midiToHz ((float) note);

    processor.reset();
    filter.reset();
    dcBlocker.reset();   // a new note starts from silence, not from the last state

    stage = Stage::attack;
    envValue = 0.0f;
    active = true;
}

void WavetableVoice::noteOff() noexcept
{
    if (stage != Stage::idle)
        stage = Stage::release;
}

float WavetableVoice::nextEnvelope() noexcept
{
    switch (stage)
    {
        case Stage::attack:
            envValue += (1.25f - envValue) * attackCoefficient;
            if (envValue >= 1.0f)
            {
                envValue = 1.0f;
                stage = Stage::decay;
            }
            break;

        case Stage::decay:
            envValue += (envSustain - envValue) * decayCoefficient;
            if (std::abs (envValue - envSustain) < 0.0005f)
            {
                envValue = envSustain;
                stage = Stage::sustain;
            }
            break;

        case Stage::sustain:
            envValue = envSustain;
            break;

        case Stage::release:
            envValue += (0.0f - envValue) * releaseCoefficient;
            if (envValue < 0.0005f)
            {
                envValue = 0.0f;
                stage = Stage::idle;
            }
            break;

        case Stage::idle:
        default:
            envValue = 0.0f;
            break;
    }

    return envValue;
}

void WavetableVoice::render (juce::AudioBuffer<float>& buffer,
                             int startSample,
                             int numSamples,
                             const WavetableVoiceParams& params) noexcept
{
    if (! active || numSamples <= 0 || buffer.getNumChannels() < 1)
        return;

    juce::ScopedNoDenormals noDenormals;

    const auto coefficientFor = [this] (float seconds)
    {
        return 1.0f - std::exp (-1.0f / (juce::jmax (0.001f, seconds) * (float) sampleRate));
    };

    const float a = to01 (params.attack);
    const float d = to01 (params.decay);
    const float r = to01 (params.release);

    attackCoefficient = coefficientFor (0.002f + square (a) * 3.0f);
    decayCoefficient = coefficientFor (0.02f + square (d) * 4.0f);
    releaseCoefficient = coefficientFor (0.01f + square (r) * 6.0f);
    envSustain = 0.02f + 0.98f * to01 (params.sustain);

    targetFrequency = midiToHz ((float) midiNote
                                + std::round (params.octave) * 12.0f
                                + params.transposeSemitones
                                + params.pitchBendSemitones)
                      * std::exp2 (to01 (params.detune) * 20.0f / 1200.0f);

    const float glide01 = to01 (params.glide);
    const float glideCoefficient = glide01 > 0.001f
        ? 1.0f - std::exp (-1.0f / (square (glide01) * 2.0f * (float) sampleRate + 0.00001f))
        : 1.0f;

    if (glideCoefficient >= 1.0f)
        currentFrequency = targetFrequency;

    processor.setFramePosition (to01 (params.framePosition));
    processor.setShape (to01 (params.shape));
    processor.setDrive (to01 (params.drive));
    processor.setLevel (1.0f);

    const float cutoffHz = 45.0f * std::pow (18000.0f / 45.0f, to01 (params.cutoff));
    const float envAmount = (params.envAmount - 50.0f) / 50.0f;
    const float keyTrackOctaves = ((float) midiNote - 60.0f) / 12.0f * to01 (params.keyTrack);
    const float velocityOctaves = velocity * to01 (params.velocityToCutoff) * 3.0f;
    const float trackedCutoffHz = cutoffHz * std::exp2 (keyTrackOctaves + velocityOctaves);
    const float resonance01 = to01 (params.resonance) * 0.95f;

    const int filterType = juce::jlimit (0, 3, params.filterType);

    const float panPosition = to01 (params.pan);
    const float panL = std::sqrt (1.0f - panPosition);
    const float panR = std::sqrt (panPosition);
    const float level = to01 (params.level) * 0.45f * velocity;

    auto* left = buffer.getWritePointer (0, startSample);
    auto* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1, startSample) : nullptr;

    monoBuffer.setSize (1, numSamples, false, false, true);

    // The oscillator runs in short chunks so a glide is heard inside the host
    // block instead of stepping once per block. Chunk and filter update grids
    // follow sampleCounter, so their positions never depend on the block size.
    constexpr int chunkSize = 16;

    int rendered = 0;

    while (rendered < numSamples)
    {
        const int toChunkEnd = chunkSize
                               - (int) (sampleCounter & (juce::uint32) (chunkSize - 1));
        const int n = juce::jmin (toChunkEnd, numSamples - rendered);

        // One oscillator frequency per absolute chunk, even when a host block
        // ends in the middle of that chunk.
        if ((sampleCounter & (juce::uint32) (chunkSize - 1)) == 0)
            chunkFrequency = currentFrequency;

        processor.setFrequency (chunkFrequency);

        float* chunkData = monoBuffer.getWritePointer (0) + rendered;
        juce::AudioBuffer<float> chunk (&chunkData, 1, n);
        chunk.clear();
        processor.process (chunk);
        const float* source = chunk.getReadPointer (0);

        for (int i = 0; i < n; ++i)
        {
            currentFrequency += (targetFrequency - currentFrequency) * glideCoefficient;

            const float env = nextEnvelope();

            // Fixed update grid that continues across render calls, so the
            // cutoff never depends on the host block size.
            if ((sampleCounter & 7u) == 0)
            {
                const float modulatedCutoff = juce::jlimit (
                    20.0f, 18000.0f, trackedCutoffHz * std::exp2 (envAmount * 4.0f * env));
                filter.set (modulatedCutoff, resonance01);
            }
            ++sampleCounter;

            float s = 0.0f;

            switch (filterType)
            {
                case 1:  s = filter.processLow (source[i]); break;
                case 2:  s = filter.processBand (source[i]); break;
                case 3:  s = filter.processHigh (source[i]); break;
                default: s = filter.processLow24 (source[i]); break;
            }

            s *= env * level;            s = dcBlocker.process (s);

            left[rendered + i] += s * panL;

            if (right != nullptr)
                right[rendered + i] += s * panR;
            else
                left[rendered + i] += s * panR;
        }

        rendered += n;
    }

    if (stage == Stage::idle)
    {
        active = false;
        midiNote = -1;
    }
}

} // namespace overlay80::wt
