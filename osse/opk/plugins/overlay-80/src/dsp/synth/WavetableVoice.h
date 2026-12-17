#pragma once
#include "../Compat.h"
#include <cmath>

#include "Wavetable.h"
#include "WavetableLayerProcessor.h"

namespace overlay80::wt {

/** UI contract for SYNTH B "Athena" (src/components/pages/QuadSynthGrid.tsx):
      subOrIndex  -> wavetable frame position
      shapeOrFold -> phase warp (< 50) / wave folding (> 50)
      detune      -> unison detune
      filterType  -> VCF mode: 0 LP24, 1 LP12, 2 BP12, 3 HP12
      cutoff/resonance/envAmount -> morph VCF
      keyTrack/velocityToCutoff   -> VCF tracking of the played note and velocity
      drive       -> oscillator drive
      attack/decay/sustain/release -> amplitude envelope
      octave, glide, pitch bend, transpose
*/
struct WavetableVoiceParams
{
    float framePosition = 56.0f;
    float shape = 48.0f;
    float detune = 24.0f;
    int filterType = 0;              // index into the layer filter list
    float cutoff = 70.0f;
    float resonance = 20.0f;
    float envAmount = 50.0f;
    float keyTrack = 50.0f;          // percent: 100 = cutoff follows the note 1:1
    float velocityToCutoff = 30.0f;  // percent: 100 = full velocity adds 3 octaves
    float drive = 20.0f;

    float attack = 5.0f;
    float decay = 40.0f;
    float sustain = 70.0f;
    float release = 40.0f;

    float glide = 0.0f;
    float octave = 0.0f;
    float pitchBendSemitones = 0.0f;
    float transposeSemitones = 0.0f;

    float level = 100.0f;
    float pan = 50.0f;
};

/** One Athena wavetable voice: band-limited wavetable oscillator (warp/fold/
    drive/oversampling in WavetableLayerProcessor) -> TPT state-variable
    filter -> ADSR/level -> DC blocker -> stereo pan. prepare() allocates;
    everything else is real-time safe. */
class WavetableVoice
{
public:
    void prepare (double sampleRate, int maximumBlockSize);
    void reset() noexcept;

    void setTable (const Wavetable* table) noexcept;
    void noteOn (int midiNote, float velocity01) noexcept;
    void noteOff() noexcept;

    bool isActive() const noexcept { return active; }
    int getNote() const noexcept { return midiNote; }
    int getLatencySamples() const noexcept { return processor.getLatencySamples(); }

    void render (juce::AudioBuffer<float>& buffer,
                 int startSample,
                 int numSamples,
                 const WavetableVoiceParams& params) noexcept;

private:
    struct TptFilter
    {
        void setSampleRate (double newSampleRate) noexcept { sr = (float) newSampleRate; }
        void set (float cutoffHz, float resonance01) noexcept;
        void reset() noexcept { ic1 = ic2 = ic1b = ic2b = 0.0f; }
        float processLow (float v0) noexcept;
        float processLow24 (float v0) noexcept;
        float processBand (float v0) noexcept;
        float processHigh (float v0) noexcept;

    private:
        void step (float v0, float& low, float& band) noexcept;

        float sr = 48000.0f;
        float k = 2.0f;
        float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
        float b1 = 0.0f, b2 = 0.0f, b3 = 0.0f; // first stage of LP24, no resonance
        float ic1 = 0.0f, ic2 = 0.0f;
        float ic1b = 0.0f, ic2b = 0.0f;
    };

    // One-pole high pass at 10 Hz. The shape warp is not symmetric, so it adds
    // a DC offset to the table output. This removes it without touching the
    // audible band (about 0.03 dB down at 131 Hz).
    struct DcBlocker
    {
        void setSampleRate (double newSampleRate) noexcept
        {
            const auto r = std::exp (-juce::MathConstants<float>::twoPi * 10.0f
                                     / juce::jmax (1000.0f, (float) newSampleRate));
            coefficient = juce::jlimit (0.9f, 0.99999f, r);
        }

        void reset() noexcept { lastInput = lastOutput = 0.0f; }

        float process (float x) noexcept
        {
            const auto y = x - lastInput + coefficient * lastOutput;
            lastInput = x;
            lastOutput = y;
            return y;
        }

    private:
        float coefficient = 0.99869f;   // 10 Hz at 48 kHz
        float lastInput = 0.0f, lastOutput = 0.0f;
    };

    enum class Stage { idle, attack, decay, sustain, release };

    float nextEnvelope() noexcept;

    WavetableLayerProcessor processor;
    juce::AudioBuffer<float> monoBuffer;

    double sampleRate = 48000.0;
    int midiNote = -1;
    float velocity = 0.8f;

    float currentFrequency = 440.0f;
    float targetFrequency = 440.0f;

    Stage stage = Stage::idle;
    float envValue = 0.0f;
    float envSustain = 0.7f;
    float attackCoefficient = 0.01f;
    float decayCoefficient = 0.001f;
    float releaseCoefficient = 0.001f;

    TptFilter filter;
    DcBlocker dcBlocker;

    // Samples since note start: drives the oscillator chunk grid and the
    // filter coefficient grid, so both stay independent of the host block size.
    juce::uint32 sampleCounter = 0;
    float chunkFrequency = 440.0f;

    bool active = false;
};

} // namespace overlay80::wt
