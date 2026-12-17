#pragma once
#include "../Compat.h"
#include <array>
#include <cmath>
#include <memory>
#include "EnsembleChorus.h"
#include "PolyBlepOscillator.h"
#include "StringModel.h"

namespace overlay80::stringmodel {

enum class StringMode { Pluck, Bowed, Ensemble };

// UI mapping for SYNTH C "Apollo" (src/components/pages/QuadSynthGrid.tsx):
//   waveform    -> mode: 'string' = Pluck, 'saw' = Bowed, 'tri' = Ensemble
//   subOrIndex  -> damping
//   shapeOrFold -> harmonics (pick position / bow pressure / pulse width)
//   cutoff      -> brightness
//   resonance   -> body
//   drive       -> excite
//   detune      -> chorus depth
//   glide       -> tension (portamento)
//   decay       -> decay
//   level       -> output
struct StringLayerParams
{
    StringMode mode = StringMode::Pluck;
    float damping = 50.0f;
    float harmonics = 50.0f;
    float brightness = 64.0f;
    float body = 20.0f;
    float excite = 10.0f;
    float chorus = 20.0f;
    float tension = 0.0f;
    float decay = 50.0f;
    float level = 80.0f;

    // VL1-style continuous controls (not on the current UI panel; MIDI
    // expression/breath can drive them) and the twin-string detune.
    float breath = 0.0f;      // 0..100
    float expression = 100.0f; // 0..100
    float detuneCents = 3.0f;
};

// One string-model layer: waveguide/ensemble source -> drive ->
// juce::dsp::Oversampling -> gate -> Solina ensemble chorus -> level.
//
// The ensemble source is the Solina register architecture: five upper
// registers (Viola 8', Violin 4', Trumpet 8', Horn 8', and the Humana voice
// that Arturia borrowed from the Polymoog) into a shared formant circuit,
// plus a separate mono bass section (Contrabass 16', Cello 8') that takes over
// below the keyboard split. Mono source; output may be stereo when the buffer
// has two channels (the ensemble spreads it).
//
// prepare() allocates and must run on the message thread; process(), noteOn,
// noteOff and the setters are real-time safe.
class StringLayerProcessor
{
public:
    void prepare (double sampleRate, int maximumBlockSize, int oversamplingLog2 = 1);
    void reset() noexcept;

    void setParams (const StringLayerParams& p) noexcept;
    void setFrequency (float hz) noexcept;

    void noteOn (float velocity = 0.85f) noexcept;
    void noteOff() noexcept;

    // True while the note gate is open or releasing.
    bool isActive() const noexcept { return gateTarget > 0.0f || gateValue > 0.0001f; }

    // Mono or stereo in-place processing (1 or 2 channels).
    void process (juce::AudioBuffer<float>& buffer) noexcept;

    int getLatencySamples() const noexcept;
    double getOversampledRate() const noexcept;

private:
    // RBJ biquad used by the register and formant filters.
    struct Biquad
    {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        float z1 = 0.0f, z2 = 0.0f;

        float process (float x) noexcept
        {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }

        void reset() noexcept { z1 = z2 = 0.0f; }

        void setPeak (float hz, float q, float gainDb, double sampleRate) noexcept
        {
            const float w = juce::MathConstants<float>::twoPi
                            * juce::jmin (hz, (float) sampleRate * 0.45f) / (float) sampleRate;
            const float cosw = std::cos (w);
            const float alpha = std::sin (w) / (2.0f * juce::jmax (0.05f, q));
            const float a = std::pow (10.0f, gainDb / 40.0f);
            const float a0 = 1.0f + alpha / a;

            b0 = (1.0f + alpha * a) / a0;
            b1 = (-2.0f * cosw) / a0;
            b2 = (1.0f - alpha * a) / a0;
            a1 = (-2.0f * cosw) / a0;
            a2 = (1.0f - alpha / a) / a0;
        }

        void setHighPass (float hz, float q, double sampleRate) noexcept
        {
            const float w = juce::MathConstants<float>::twoPi
                            * juce::jmin (hz, (float) sampleRate * 0.45f) / (float) sampleRate;
            const float cosw = std::cos (w);
            const float alpha = std::sin (w) / (2.0f * juce::jmax (0.05f, q));
            const float a0 = 1.0f + alpha;

            b0 = ((1.0f + cosw) * 0.5f) / a0;
            b1 = -(1.0f + cosw) / a0;
            b2 = b0;
            a1 = (-2.0f * cosw) / a0;
            a2 = (1.0f - alpha) / a0;
        }
    };

    // One divide-down register: pulse oscillator -> peaking EQ -> one-pole
    // tilt. The original register tabs gate sawtooth-shaped tone into the
    // shared formant circuit; the centres here approximate each register.
    struct Register
    {
        PolyBlepOscillator osc;
        int semitones = 0;
        float gain = 0.5f;
        float tiltCoeff = 0.5f;
        float tiltState = 0.0f;
        Biquad formant;

        float process (float x) noexcept
        {
            const float y = formant.process (x);
            tiltState += tiltCoeff * (y - tiltState);
            return tiltState;
        }

        void reset() noexcept
        {
            osc.reset();
            tiltState = 0.0f;
            formant.reset();
        }
    };

    void renderEnsemble (float* out, int numSamples) noexcept;

    StringModel stringModel;
    std::array<Register, 5> registers;    // Viola, Violin, Trumpet, Horn, Humana
    std::array<Register, 2> bassRegisters; // Contrabass 16', Cello 8'

    // Shared upper-section formant circuit (after the register mix, before
    // the bass mix). Corners estimated from the service-manual RC values.
    Biquad formantHp, formantMid, formantHigh;

    EnsembleChorus chorus;
    std::unique_ptr<juce::dsp::Oversampling<float>> oversampling;

    StringMode mode = StringMode::Pluck;
    float exciteAmount = 0.0f;
    float brightnessCoeff = 0.5f;
    float ensembleLp = 0.0f;
    float registerSaw = 0.5f; // square(0) .. sawtooth(1) register waveform
    float level = 0.8f;

    float bassSplitHz = 220.0f;
    float bassBlend = 0.0f; // 0 = upper registers, 1 = bass section

    float gateTarget = 0.0f;
    float gateValue = 0.0f;
    float gateAttackCoeff = 0.0f;
    float gateReleaseCoeff = 0.0f;
    float pluckReleaseCoeff = 0.0f;
    float activeReleaseCoeff = 0.0f;

    double baseSampleRate = 48000.0;
    int osLog2 = 1;
};

} // namespace overlay80::stringmodel
