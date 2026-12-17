#pragma once
#include "Compat.h"
#include "Compat.h"
#include <algorithm>
#include <cmath>
#include <memory>

namespace overlay80::dsp
{
/** Parameters consumed by the CS-80-inspired voice.

    Values are already in DSP units (Hz, seconds, 0..1). The processor maps the
    APVTS parameters in src/types/synth.ts onto this struct.
*/
struct Cs80VoiceParams
{
    // Oscillator mix. The CS-80 generates saw and pulse simultaneously and has
    // a separately mixed sine, so these are levels rather than a mode switch.
    float sawLevel = 0.7f;
    float pulseLevel = 0.3f;
    float triLevel = 0.0f;
    float sineLevel = 0.0f;
    float noiseLevel = 0.0f;
    float pulseWidth = 0.5f;

    // Pulse-width modulation (the CS-80 has its own PWM speed per layer).
    float pwmRateHz = 0.6f;
    float pwmDepth = 0.25f;
    float pressureToPwm = 0.5f;

    // Filter section: resonant HPF followed by resonant LPF (12 dB/oct each).
    float drive = 1.0f;
    float hpCutoffHz = 20.0f;
    float lpCutoffHz = 8000.0f;
    float resonance = 0.2f;
    float filterEnvOctaves = 3.0f;
    float filterAttack = 0.01f;
    float filterDecay = 0.4f;
    float filterRelease = 0.3f;
    float filterInitialLevel = 0.0f;
    float filterAttackLevel = 1.0f;
    float keyTrack = 0.35f;       // 0 = no keyboard tracking, 1 = full

    // VCA envelope.
    float ampAttack = 0.005f;
    float ampDecay = 0.3f;
    float ampSustain = 0.7f;
    float ampRelease = 0.5f;

    // Ring modulator: the CS-80 has its own oscillator whose pitch is swept by
    // an envelope. Amount is a dry/ring crossfade.
    float ringModAmount = 0.0f;
    float ringModFreqHz = 220.0f;
    float ringModEnvOctaves = 2.0f;
    float ringModDecay = 0.4f;

    // Velocity-triggered pitch envelope (a CS-80 performance feature).
    float pitchEnvSemitones = 0.0f;
    float pitchEnvDecay = 0.15f;

    float level = 0.8f;
    float pan = 0.0f;            // -1 .. 1
    float detuneCents = 0.0f;
    float octaveSemitones = 0.0f;
    float pitchBendSemitones = 0.0f;
    float glideSeconds = 0.0f;

    float vcaSaturation = 1.2f;  // output stage soft clipping

    // Expression routing (CS-80: velocity and poly aftertouch to amp/filter).
    float velocityToAmp = 0.8f;
    float velocityToFilter = 0.4f;
    float pressureToAmp = 0.3f;
    float pressureToFilter = 0.8f;
};

/** Band-limited (PolyBLEP) saw/pulse/triangle/sine core.

    This is the digital equivalent of the CS-80 VCO's capacitor core plus
    comparator: a phase accumulator is the integrator, and PolyBLEP removes the
    aliasing produced by the reset/comparator edges. Non-idealities (drift,
    detune) are applied by the voice, not here.
*/
class Cs80Vco
{
public:
    void setSampleRate (double newSampleRate) noexcept
    {
        sampleRate = (float) newSampleRate;
    }

    void reset (float startPhase = 0.0f) noexcept
    {
        phase = startPhase;
    }

    void setFrequency (float hz) noexcept
    {
        frequency = std::clamp (hz, 0.01f, sampleRate * 0.45f);
        increment = frequency / sampleRate;
    }

    void setPulseWidth (float pw) noexcept
    {
        pulseWidth = std::clamp (pw, 0.03f, 0.97f);
    }

    /** Advances the phase and returns the phase value at the start of the step. */
    float tick() noexcept
    {
        const auto t = phase;
        phase += increment;
        if (phase >= 1.0f)
            phase -= 1.0f;
        return t;
    }

    float saw (float t) const noexcept
    {
        // Falling ramp (+1 -> -1). This polarity reinforces the fundamental
        // when mixed with the pulse, matching the full CS-80 oscillator mix.
        return 1.0f - 2.0f * t + polyBlep (t, increment);
    }

    float pulse (float t) const noexcept
    {
        float value = t < pulseWidth ? 1.0f : -1.0f;
        value += polyBlep (t, increment);

        auto t2 = t - pulseWidth;
        if (t2 < 0.0f)
            t2 += 1.0f;

        value -= polyBlep (t2, increment);
        return value;
    }

    float triangle (float t) const noexcept
    {
        return 1.0f - 4.0f * std::abs (t - 0.5f);
    }

    float sine (float t) const noexcept
    {
        return std::sin (juce::MathConstants<float>::twoPi * t);
    }

private:
    static float polyBlep (float t, float dt) noexcept
    {
        if (dt <= 0.0f)
            return 0.0f;

        if (t < dt)
        {
            t /= dt;
            return t + t - t * t - 1.0f;
        }

        if (t > 1.0f - dt)
        {
            t = (t - 1.0f) / dt;
            return t * t + t + t + 1.0f;
        }

        return 0.0f;
    }

    float sampleRate = 48000.0f;
    float phase = 0.0f;
    float increment = 0.0f;
    float frequency = 440.0f;
    float pulseWidth = 0.5f;
};

/** Topology-preserving (ZDF/TPT) state variable filter.

    One instance is used for the HPF and one for the LPF, mirroring the CS-80's
    series high-pass / low-pass pair. The tanh in the voice's drive stage models
    the OTA input compression.
*/
class TptSvf
{
public:
    void setSampleRate (double newSampleRate) noexcept
    {
        sampleRate = (float) newSampleRate;
    }

    void reset() noexcept
    {
        ic1 = ic2 = 0.0f;
    }

    void set (float cutoffHz, float resonance01) noexcept
    {
        const auto cutoff = std::clamp (cutoffHz, 10.0f, sampleRate * 0.45f);
        const auto res = std::clamp (resonance01, 0.0f, 0.98f);

        const auto g = std::tan (juce::MathConstants<float>::pi * cutoff / sampleRate);
        k = 2.0f - 2.0f * res;

        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    void process (float v0, float& low, float& band, float& high) noexcept
    {
        const auto v3 = v0 - ic2;
        const auto v1 = a1 * ic1 + a2 * v3;
        const auto v2 = ic2 + a2 * ic1 + a3 * v3;

        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;

        low = v2;
        band = v1;
        high = v0 - k * v1 - v2;
    }

private:
    float sampleRate = 48000.0f;
    float k = 2.0f;
    float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
    float ic1 = 0.0f, ic2 = 0.0f;
};

/** Exponentially curved analog-style contour.

    Used twice per voice:
    - VCA: initial 0, peak 1, decay target = sustain (classic ADSR).
    - Filter: initial = IL, peak = AL, decay target = 0 (the CS-80's filter
      contour returns to the steady cutoff set by the HPF/LPF sliders, as
      documented in the owner's manual).
*/
class AnalogContour
{
public:
    void prepare (double newSampleRate) noexcept
    {
        sampleRate = (float) newSampleRate;
    }

    void setTimes (float attackSec, float decaySec, float releaseSec) noexcept
    {
        attackCoef = coefficientFor (attackSec);
        decayCoef = coefficientFor (decaySec);
        releaseCoef = coefficientFor (releaseSec);
    }

    void setLevels (float initial, float peak, float newDecayTarget) noexcept
    {
        initialLevel = initial;
        peakLevel = peak;
        decayTarget = newDecayTarget;
    }

    void noteOn() noexcept
    {
        value = initialLevel;
        stage = Stage::attack;
    }

    void noteOff() noexcept
    {
        if (stage != Stage::idle)
            stage = Stage::release;
    }

    bool isActive() const noexcept
    {
        return stage != Stage::idle;
    }

    float next() noexcept
    {
        switch (stage)
        {
            case Stage::attack:
                value += ((peakLevel + 0.25f) - value) * attackCoef;
                if (value >= peakLevel)
                {
                    value = peakLevel;
                    stage = Stage::decay;
                }
                break;

            case Stage::decay:
                value += (decayTarget - value) * decayCoef;
                if (std::abs (value - decayTarget) < 0.0005f)
                {
                    value = decayTarget;
                    stage = Stage::sustain;
                }
                break;

            case Stage::sustain:
                value = decayTarget;
                break;

            case Stage::release:
                value += (0.0f - value) * releaseCoef;
                if (value < 0.0005f)
                {
                    value = 0.0f;
                    stage = Stage::idle;
                }
                break;

            case Stage::idle:
            default:
                value = 0.0f;
                break;
        }

        return value;
    }

private:
    enum class Stage { idle, attack, decay, sustain, release };

    float coefficientFor (float seconds) const noexcept
    {
        seconds = std::max (seconds, 0.0005f);
        return 1.0f - std::exp (-1.0f / (seconds * sampleRate));
    }

    float sampleRate = 48000.0f;
    float attackCoef = 0.01f, decayCoef = 0.001f, releaseCoef = 0.001f;
    float initialLevel = 0.0f, peakLevel = 1.0f, decayTarget = 0.0f;
    float value = 0.0f;
    Stage stage = Stage::idle;
};

/** One CS-80-inspired voice for layer A.

    Signal path: VCO (saw + pulse + tri/sine + noise) -> asymmetric OTA drive ->
    HPF -> LPF -> ring modulator -> VCA. The filter contour follows the CS-80
    Initial Level / Attack Level behaviour; the VCA uses a conventional ADSR.

    The drive and VCA saturations run at 2x the host rate and the voice output
    is downsampled, so the drive harmonics above Nyquist do not fold back as
    false low tones. prepare() allocates; render() is real-time safe.
*/
class Cs80Voice
{
public:
    void prepare (double newSampleRate, int maximumBlockSize = 4096)
    {
        maxBlockSize = juce::jlimit (1, 65536, maximumBlockSize);

        oversampling = std::make_unique<juce::dsp::Oversampling<float>> (
            1, 1,
            juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR,
            true, false);
        oversampling->initProcessing ((size_t) maxBlockSize);
        oversampling->reset();

        upInput.setSize (1, maxBlockSize);
        upInput.clear();
        downBuffer.setSize (1, maxBlockSize);
        downBuffer.clear();

        // Everything below runs at the internal 2x rate.
        sr = (newSampleRate > 0.0 ? newSampleRate : 48000.0) * 2.0;
        vco.setSampleRate (sr);
        hpf.setSampleRate (sr);
        lpf.setSampleRate (sr);
        ampContour.prepare (sr);
        filterContour.prepare (sr);
        reset();
    }

    // Latency of the 2x oversampling filters, for host delay compensation.
    int getLatencySamples() const noexcept
    {
        return oversampling != nullptr ? juce::roundToInt (oversampling->getLatencyInSamples()) : 0;
    }

    void reset()
    {
        if (oversampling != nullptr)
            oversampling->reset();

        upInput.clear();
        downBuffer.clear();

        active = false;
        midiNote = -1;
        pressure = 0.0f;
        vco.reset (0.0f);
        hpf.reset();
        lpf.reset();
        pwmPhase = 0.0f;
        ringPhase = 0.0f;
        ringEnv = 0.0f;
        pitchEnv = 0.0f;
        currentFrequency = 440.0f;
        hasFrequency = false;
    }

    void noteOn (int note, float velocity01)
    {
        midiNote = note;
        velocity = std::clamp (velocity01, 0.0f, 1.0f);
        pressure = 0.0f;
        active = true;

        vco.reset (0.0f);
        hpf.reset();
        lpf.reset();

        if (oversampling != nullptr)
            oversampling->reset();

        ampContour.noteOn();
        filterContour.noteOn();

        staticDriftCents = (nextRandom() - 0.5f) * 6.0f;
        driftPhase = nextRandom() * 10.0f;

        pwmPhase = nextRandom();
        ringPhase = 0.0f;
        ringEnv = 1.0f;
        pitchEnv = 1.0f;
    }

    void noteOff()
    {
        ampContour.noteOff();
        filterContour.noteOff();
    }

    void setPressure (float pressure01)
    {
        pressure = std::clamp (pressure01, 0.0f, 1.0f);
    }

    bool isActive() const noexcept { return active; }
    int getNote() const noexcept { return midiNote; }

    void render (juce::AudioBuffer<float>& buffer,
                 int startSample,
                 int numSamples,
                 const Cs80VoiceParams& params)
    {
        if (! active || numSamples <= 0 || buffer.getNumChannels() < 1)
            return;

        const auto noteHz = 440.0f * std::exp2 (((float) midiNote + params.octaveSemitones - 69.0f
                                                + params.pitchBendSemitones)
                                               / 12.0f);

        driftPhase += (float) numSamples * 2.0f / (float) sr * 0.05f;
        if (driftPhase >= 1.0f)
            driftPhase -= std::floor (driftPhase);

        const auto driftCents = staticDriftCents
                                + std::sin (driftPhase * juce::MathConstants<float>::twoPi) * 1.5f;

        const auto targetHz = noteHz * std::exp2 ((params.detuneCents + driftCents) / 1200.0f);

        if (! hasFrequency)
        {
            currentFrequency = targetHz;
            hasFrequency = true;
        }

        const auto glideCoef = params.glideSeconds > 0.0001f
            ? 1.0f - std::exp (-1.0f / (params.glideSeconds * (float) sr))
            : 1.0f;
        const auto ringDecayCoef = 1.0f - std::exp (-1.0f / (std::max (0.001f, params.ringModDecay) * (float) sr));
        const auto pitchEnvCoef = 1.0f - std::exp (-1.0f / (std::max (0.001f, params.pitchEnvDecay) * (float) sr));

        ampContour.setTimes (params.ampAttack, params.ampDecay, params.ampRelease);
        ampContour.setLevels (0.0f, 1.0f, params.ampSustain);

        filterContour.setTimes (params.filterAttack, params.filterDecay, params.filterRelease);
        filterContour.setLevels (params.filterInitialLevel, params.filterAttackLevel, 0.0f);

        const auto velAmp = 1.0f - params.velocityToAmp + params.velocityToAmp * velocity;
        const auto pressAmp = 1.0f + params.pressureToAmp * pressure;
        const auto velFilter = params.velocityToFilter * velocity;
        const auto pressFilter = params.pressureToFilter * pressure;

        const auto panGain = 0.5f * (params.pan + 1.0f);
        const auto leftGain = std::sqrt (1.0f - panGain);
        const auto rightGain = std::sqrt (panGain);

        const auto keyTrackOctaves = ((float) midiNote - 60.0f) / 12.0f * params.keyTrack;
        const auto ringAmount = std::clamp (params.ringModAmount, 0.0f, 1.0f);
        const auto vcaSat = std::max (0.1f, params.vcaSaturation);

        auto* left = buffer.getWritePointer (0, startSample);
        auto* right = buffer.getNumChannels() > 1
                         ? buffer.getWritePointer (1, startSample) : nullptr;

        int rendered = 0;

        while (rendered < numSamples)
        {
            const int n = juce::jmin (maxBlockSize, numSamples - rendered);

            // The voice is a generator, so the upsampler gets silence. The
            // generated samples replace it and the downsampler band-limits the
            // result back to the host rate. The up-filter pass is wasted work,
            // but it is short and keeps the code simple.
            auto inputBlock = juce::dsp::AudioBlock<const float> (upInput)
                                  .getSubBlock (0, (size_t) n);
            auto upBlock = oversampling->processSamplesUp (inputBlock);
            float* up = upBlock.getChannelPointer (0);
            const int upSamples = (int) upBlock.getNumSamples();

            for (int i = 0; i < upSamples; ++i)
            {
                // Pitch envelope + portamento.
                pitchEnv += (0.0f - pitchEnv) * pitchEnvCoef;
                const auto pitchEnvSemis = params.pitchEnvSemitones * pitchEnv;
                const auto targetWithEnv = targetHz * std::exp2 (pitchEnvSemis / 12.0f);
                currentFrequency += (targetWithEnv - currentFrequency) * glideCoef;
                vco.setFrequency (currentFrequency);

                // PWM: triangle-ish LFO + aftertouch, around the panel pulse width.
                pwmPhase += params.pwmRateHz / (float) sr;
                if (pwmPhase >= 1.0f)
                    pwmPhase -= 1.0f;

                const auto pwm = 0.5f + 0.5f * std::sin (juce::MathConstants<float>::twoPi * pwmPhase);
                const auto pw = std::clamp (params.pulseWidth
                                                + (pwm - 0.5f) * params.pwmDepth
                                                + pressure * params.pressureToPwm * 0.25f,
                                            0.03f, 0.97f);
                vco.setPulseWidth (pw);

                const auto t = vco.tick();

                auto osc = params.sawLevel * vco.saw (t)
                           + params.pulseLevel * vco.pulse (t)
                           + params.triLevel * vco.triangle (t)
                           + params.sineLevel * vco.sine (t)
                           + params.noiseLevel * nextNoise();

                osc *= velAmp;

                // Asymmetric OTA-style input compression (even + odd harmonics).
                const auto driven = std::tanh (osc * params.drive + 0.08f) - std::tanh (0.08f);

                const auto fenv = filterContour.next();
                const auto cutoffOctaves = params.filterEnvOctaves
                                           * (0.5f + velFilter + pressFilter);
                const auto lpHz = params.lpCutoffHz
                                  * std::exp2 (fenv * cutoffOctaves + keyTrackOctaves);

                hpf.set (params.hpCutoffHz * std::exp2 (keyTrackOctaves), params.resonance * 0.5f);
                lpf.set (lpHz, params.resonance);

                float hpLow, hpBand, hpHigh;
                hpf.process (driven, hpLow, hpBand, hpHigh);

                float lpLow, lpBand, lpHigh;
                lpf.process (hpHigh * (1.0f - 0.2f * params.resonance), lpLow, lpBand, lpHigh);

                // Ring modulator with its own oscillator and decaying pitch envelope.
                ringEnv += (0.0f - ringEnv) * ringDecayCoef;
                const auto ringFreq = params.ringModFreqHz * std::exp2 (ringEnv * params.ringModEnvOctaves);
                ringPhase += ringFreq / (float) sr;
                if (ringPhase >= 1.0f)
                    ringPhase -= 1.0f;

                const auto ring = std::sin (juce::MathConstants<float>::twoPi * ringPhase);
                const auto ringed = lpLow * ((1.0f - ringAmount) + ringAmount * ring);

                const auto amp = ampContour.next() * params.level * pressAmp * 0.18f;
                up[i] = std::tanh (ringed * amp * vcaSat) / vcaSat;
            }

            auto outBlock = juce::dsp::AudioBlock<float> (downBuffer)
                                .getSubBlock (0, (size_t) n);
            oversampling->processSamplesDown (outBlock);

            const float* down = downBuffer.getReadPointer (0);

            for (int i = 0; i < n; ++i)
            {
                if (right != nullptr)
                {
                    left[rendered + i] += down[i] * leftGain;
                    right[rendered + i] += down[i] * rightGain;
                }
                else
                {
                    // Mono host bus: keep the old voice level, not the sum of
                    // both pan gains (which would be +3 dB at centre).
                    left[rendered + i] += down[i];
                }
            }

            rendered += n;
        }

        if (! ampContour.isActive())
        {
            active = false;
            midiNote = -1;
        }
    }

private:
    float nextRandom()
    {
        rngState = rngState * 1664525u + 1013904223u;
        return (float) (rngState >> 8) / (float) (1u << 24);
    }

    float nextNoise()
    {
        return nextRandom() * 2.0f - 1.0f;
    }

    double sr = 48000.0;
    Cs80Vco vco;
    TptSvf hpf, lpf;
    AnalogContour ampContour, filterContour;

    int midiNote = -1;
    float velocity = 0.0f;
    float pressure = 0.0f;
    bool active = false;

    float driftPhase = 0.0f;
    float staticDriftCents = 0.0f;

    float pwmPhase = 0.0f;
    float ringPhase = 0.0f;
    float ringEnv = 0.0f;
    float pitchEnv = 0.0f;
    float currentFrequency = 440.0f;
    bool hasFrequency = false;

    std::unique_ptr<juce::dsp::Oversampling<float>> oversampling;
    juce::AudioBuffer<float> upInput, downBuffer;
    int maxBlockSize = 4096;

    juce::uint32 rngState = 0x1234567u;
};
} // namespace overlay80::dsp
