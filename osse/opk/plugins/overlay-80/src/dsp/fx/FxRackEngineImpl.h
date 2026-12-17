#pragma once

// Internal header for the FX rack implementation split across multiple
// translation units. Not part of the plugin interface: only FxRackEngine.cpp,
// ImplCore.cpp and Units/*.cpp include it.

#include "FxRackEngine.h"

#include "../Shared/fx/Lfo.h"
#include "../Shared/fx/ModDelay.h"
#include "../Shared/fx/Biquad.h"
#include "../Shared/fx/Compressor.h"
#include "../Shared/fx/Saturator.h"
#include "../Shared/csdsp/Csdsp.h"
#include "../Modulation/ModulationEngine.h"
#include "../Compat.h"
#include <algorithm>
#include <cmath>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace overlay80::fxrack
{
inline constexpr float kPi = 3.14159265358979f;

inline float pct01 (float v) noexcept { return juce::jlimit (0.0f, 1.0f, v / 100.0f); }
inline float lerp (float a, float b, float t) noexcept { return a + (b - a) * t; }
inline float dbToGain (float db) noexcept { return std::pow (10.0f, db / 20.0f); }

// 0..100 -> musical beat length (for tempo-synced units).
inline double beatsForPercent (float v, double minBeats, double maxBeats) noexcept
{
    const double t = juce::jlimit (0.0, 1.0, (double) v / 100.0);
    return minBeats * std::pow (maxBeats / minBeats, t);
}

// One-pole low-pass (used for BBD tone, tape HF loss, delay hi-cut...).
struct OnePole
{
    void setCutoff (double sr, float hz) noexcept
    {
        a = std::exp (-2.0f * kPi * juce::jmax (1.0f, hz) / (float) sr);
    }

    float process (float x) noexcept
    {
        z = x + a * (z - x);
        return z;
    }

    void reset() noexcept { z = 0.0f; }

    float z = 0.0f, a = 0.0f;
};

// TPT / ZDF state-variable filter (Zavalishin, Cytomic formulation).
// Stable under fast cutoff modulation, unlike a direct-form biquad.
struct TptSvf
{
    enum Type { lowPass = 0, bandPass = 1, highPass = 2, notch = 3 };

    void setParams (float cutoffHz, float q, double sr) noexcept
    {
        const float fc = juce::jlimit (5.0f, (float) sr * 0.49f, cutoffHz);
        g = std::tan (kPi * fc / (float) sr);
        k = 1.0f / juce::jmax (0.05f, q);
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    void reset() noexcept { s1 = s2 = 0.0f; }

    float process (float v0, Type type) noexcept
    {
        const float v3 = v0 - s2;
        const float v1 = a1 * s1 + a2 * v3;      // band-pass
        const float v2 = s2 + a2 * s1 + a3 * v3; // low-pass
        s1 = 2.0f * v1 - s1;
        s2 = 2.0f * v2 - s2;

        switch (type)
        {
            case bandPass: return v1;
            case highPass: return v0 - k * v1 - v2;
            case notch:    return v0 - k * v1;
            case lowPass:
            default:       return v2;
        }
    }

    float s1 = 0.0f, s2 = 0.0f;
    float g = 0.0f, k = 1.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
};

// Linear-interpolated read from a plain float buffer.
inline float readInterpolated (const float* data, int size, float pos) noexcept
{
    if (size <= 1) return 0.0f;
    pos = juce::jlimit (0.0f, (float) size - 1.001f, pos);
    const int i0 = (int) pos;
    const int i1 = juce::jmin (size - 1, i0 + 1);
    const float frac = pos - (float) i0;
    return data[i0] + frac * (data[i1] - data[i0]);
}

// Chebyshev T2/T3 harmonic blend (same curve as fx::Saturator::addHarmonics).
inline float addHarmonics (float y, float h2, float h3) noexcept
{
    if (h2 <= 0.0f && h3 <= 0.0f)
        return y;

    float out = y;
    if (h2 > 0.0f) out += h2 * 0.25f * (2.0f * y * y - 1.0f);
    if (h3 > 0.0f) out -= h3 * 0.125f * (4.0f * y * y * y - 3.0f * y);

    out = juce::jlimit (-1.5f, 1.5f, out);
    return out / (1.0f + 0.35f * (h2 + h3));
}

// Maps the UI LFO shape index to the shared LFO waveform.
inline fx::Lfo::Wave mapLfoShape (int shape) noexcept
{
    switch (shape)
    {
        case 1: return fx::Lfo::Wave::triangle;
        case 2: return fx::Lfo::Wave::sawUp;
        case 3: return fx::Lfo::Wave::square;
        case 4: return fx::Lfo::Wave::sampleHold;
        case 0:
        default: return fx::Lfo::Wave::sine;
    }
}

// Four-pole Moog-style ladder with zero-delay-feedback solve and a saturated
// resonance path.
struct MoogLadder
{
    void setParams (float cutoffHz, float resonance, double sr) noexcept
    {
        const float fc = juce::jlimit (10.0f, (float) sr * 0.45f, cutoffHz);
        const float g = std::tan (kPi * fc / (float) sr);
        G = g / (1.0f + g);
        k = juce::jlimit (0.0f, 4.3f, resonance);
        inputComp = 1.0f + k * 0.25f;
        outputComp = 1.0f / (1.0f + k * 0.18f);
    }

    void reset() noexcept { s1 = s2 = s3 = s4 = 0.0f; }

    float process (float x) noexcept
    {
        x *= inputComp;

        const float G2 = G * G, G3 = G2 * G, G4 = G3 * G;
        const float S = (1.0f - G) * (G3 * s1 + G2 * s2 + G * s3 + s4);

        float y4 = (G4 * x + S) / (1.0f + k * G4);
        y4 = std::tanh (y4);           // bounded resonance / self-oscillation
        const float u = x - k * y4;

        float v = G * (u - s1);  const float y1 = v + s1;  s1 = 2.0f * y1 - s1;
        v = G * (y1 - s2);       const float y2 = v + s2;  s2 = 2.0f * y2 - s2;
        v = G * (y2 - s3);       const float y3 = v + s3;  s3 = 2.0f * y3 - s3;
        v = G * (y3 - s4);       const float y4o = v + s4; s4 = 2.0f * y4o - s4;

        return y4o * outputComp;
    }

    float s1 = 0.0f, s2 = 0.0f, s3 = 0.0f, s4 = 0.0f;
    float G = 0.0f, k = 0.0f, inputComp = 1.0f, outputComp = 1.0f;
};

// CEM-style 4-pole (Oberheim Matrix-12 / Xpander): smoother resonance than
// the ladder, with input compensation so the low end survives high resonance.
struct Matrix12Filter
{
    void setParams (float cutoffHz, float resonance, double sr) noexcept
    {
        const float fc = juce::jlimit (10.0f, (float) sr * 0.45f, cutoffHz);
        const float g = std::tan (kPi * fc / (float) sr);
        G = g / (1.0f + g);
        k = juce::jlimit (0.0f, 3.8f, resonance);
        comp = 1.0f + k * 0.38f;
    }

    void reset() noexcept { s[0] = s[1] = s[2] = s[3] = 0.0f; }

    float process (float x) noexcept
    {
        x *= comp;

        const float fb = std::tanh (s[3] * 0.9f);
        float u = x - k * fb;

        for (int i = 0; i < 4; ++i)
        {
            const float v = G * (u - s[i]);
            const float y = v + s[i];
            s[i] = 2.0f * y - s[i];
            u = y;
        }

        return u * 0.55f;
    }

    float s[4] {};
    float G = 0.0f, k = 0.0f, comp = 1.0f;
};

// Fractional allpass used by the plate tank.
struct PlateAllpass
{
    float process (float x, float delaySamples, float g) noexcept
    {
        const float d = line.readFrac (delaySamples);
        const float w = x + g * d;
        line.write (w);
        return d - g * w;
    }

    csdsp::DelayLine line;
};


//==============================================================================
struct FxRackEngine::Impl
{
    Impl() = default;

    double sr = 44100.0;
    int blockSize = 512;
    int numChannels = 2;
    double bpm = 120.0;
    bool tempoDirty = false;

    std::array<FxUnitState, (size_t) FxUnit::Count> units {};
    FxParams p;

    float msToSamples (float ms) const noexcept { return (float) (ms * 0.001 * sr); }

    // --- Chorus (BBD-style, own delay lines for damped feedback + tone) ---
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear> chL, chR;
    fx::Lfo chLfoL, chLfoR;
    OnePole chToneL, chToneR;
    float chFbL = 0.0f, chFbR = 0.0f;
    float chBaseMs = 9.0f, chDepthMs = 4.0f, chMix = 0.5f, chFeedback = 0.12f;
    float chWidth = 1.0f;

    // --- Phaser (kept) ---
    std::array<fx::AllPass1, 12> phL, phR;
    fx::Lfo phaserLfo;
    float phFbL = 0.0f, phFbR = 0.0f;
    int phCounter = 0;

    // --- Flanger (through-zero capable) ---
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear> flL, flR;
    fx::Lfo flangerLfo, flangerLfoR;
    OnePole flToneL, flToneR;
    float flFbL = 0.0f, flFbR = 0.0f;
    float flBaseMs = 2.0f, flDepthMs = 1.5f, flMix = 0.4f, flFeedback = 0.4f, flPolarity = -1.0f;

    // --- Tape (wow + flutter + head bump + HF loss + saturation) ---
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear> tapeL, tapeR;
    fx::Saturator tapeSat;
    fx::Lfo wowLfo, flutterLfo;
    OnePole tapeHfL, tapeHfR, tapeBumpL, tapeBumpR;
    float wowDepthMs = 0.4f, flutterDepthMs = 0.15f, tapeBumpAmt = 0.15f;
    float tapeEnv = 0.0f;
    float tapeWidth = 1.0f, tapeNoiseAmt = 0.0f, tapeWearAmt = 0.0f;
    float tapeSpeedTarget = 1.0f, tapeSpeedSmoothed = 1.0f;
    float tapeBaseDelay = 88.0f, tapeReadDelay = 88.0f;
    float tapeDropout = 1.0f, tapeDropoutTarget = 1.0f;
    int tapeDropoutCounter = 0;
    OnePole tapeHissLp;
    juce::Random tapeRng { 0x7a11 };

    // Tape record/playback emphasis (NAB / IEC).
    fx::StereoBand tapePreEmph, tapePostEmph, tapeEmphLow;
    int tapeEmphasis = 0;

    // --- Drift (smoothed random walk) ---
    fx::ModDelay driftDelay;
    fx::Lfo driftLfoL, driftLfoR;
    float driftSmoothL = 0.0f, driftSmoothR = 0.0f, driftSmoothCoeff = 0.999f;
    float driftGainAmt = 0.0f;

    // --- Delay (kept) ---
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear> dlyL, dlyR;
    float dlyLpL = 0.0f, dlyLpR = 0.0f;
    float dlyLpCoeff = 0.5f;
    int dlySamples = 1000;
    float duckEnv = 0.0f;
    float dlyModPhase = 0.0f, dlyModRateHz = 0.5f, dlyModDepthSamples = 0.0f;
    OnePole dlyFbHpL, dlyFbHpR, dlyFbLpL, dlyFbLpR;
    float dlyOutputGain = 1.0f;

    // --- Reverse (fractional playback, window position, equal-power fade) ---
    juce::AudioBuffer<float> revRec, revPlay;
    int revWinLen = 4096, revRecPos = 0;
    float revPlayPosF = -1.0f;
    float revPlayInc = 1.0f;
    bool revPlayFilled = false;
    float revStartOffsetNorm = 0.0f;
    float revSmooth = 0.44f, reverseMix = 0.38f, reverseFeedback = 0.34f;

    // --- Glitch (click-free slice repeat / shuffle / bitcrush) ---
    juce::AudioBuffer<float> glBuf;
    int glSliceLen = 4410, glCountdown = 4410;
    int glRecordPos = 0, glReplayPos = 0, glReplayStart = 0, glRepeatsLeft = 0;
    enum class GlitchState { idle, record, replay } glState = GlitchState::idle;
    juce::Random rng { 0x80 };
    csdsp::BitCrusher crushL, crushR;
    float glMix = 0.32f, glProb = 0.35f;
    int glRepeats = 2;
    int glMode = 0;

    // --- Reverb (Freeverb: 8 damped combs + 4 allpasses per channel) ---
    static constexpr int numCombs = 8;
    static constexpr int numAllpasses = 4;
    static constexpr int stereoSpread = 23;

    csdsp::DelayLine preL, preR;
    csdsp::DelayLine combL[numCombs], combR[numCombs];
    float combDampL[numCombs] {}, combDampR[numCombs] {};
    csdsp::Allpass apL[numAllpasses], apR[numAllpasses];

    float revSizeScale = 1.0f, revFeedback = 0.84f, revDamp = 0.4f, revMix = 0.44f;
    int revPreSamples = 0;
    int revMode = 0;
    float shimmerPhase = 0.0f;

    // --- Plate reverb (Dattorro-style diffused tank), used for mode PLATE ---
    PlateAllpass plateDiffL[4], plateDiffR[4];
    PlateAllpass plateModApL, plateModApR;
    csdsp::DelayLine plateDelayL, plateDelayR;
    PlateAllpass plateApL, plateApR;
    OnePole plateBwL, plateBwR;
    float plateDampStateL = 0.0f, plateDampStateR = 0.0f;
    float plateFbL = 0.0f, plateFbR = 0.0f;
    float plateModPhase = 0.0f;
    float plateDecay = 0.6f, plateDampCoeff = 0.5f;

    // Reverb tone/output section (Arturia PLATE-140 / Overlay Reverb style).
    fx::Saturator revSat;
    fx::StereoBand revHp, revLp, revTiltLow, revTiltHigh, revEqLow, revEqHigh;
    float revWidth = 1.0f;
    float revOutputGain = 1.0f;
    float revModRateHz = 0.5f, revModDepthSamples = 16.0f;
    bool revModPost = true, revEqOn = true;

    // --- Filter (TPT SVF x2 stages + drive + env) ---
    TptSvf fltL1, fltL2, fltR1, fltR2;
    MoogLadder moogL, moogR;
    Matrix12Filter m12L, m12R;
    csdsp::EnvFollower fltEnv;
    float fltCutoffTarget = 1000.0f, fltCutoffSmoothed = 1000.0f;
    float fltQ = 1.0f, fltDrive = 0.0f, fltEnvAmt = 0.0f, fltMix = 1.0f;
    float fltH2 = 0.0f, fltH3 = 0.0f;
    TptSvf::Type fltType1 = TptSvf::lowPass, fltType2 = TptSvf::lowPass;
    bool fltUse2 = true;
    bool fltIsLadder = false, fltIsM12 = false;
    int fltCounter = 16;

    // Filter LFO + 16-step sequencer.
    fx::Lfo fltLfo;
    float fltSeqPhase = 0.0f, fltSeqSmoothed = 0.0f;
    int fltSeqStep = 0;
    float fltSeqRateHz = 4.0f, fltSeqSmoothCoeff = 1.0f, fltSeqCutoffAmt = 0.0f;
    float fltLfoCutoffAmt = 0.0f, fltLfoResoAmt = 0.0f;

    // --- EQ (6 bands + character voicing) ---
    fx::StereoBand eqLow, eqLowMid, eqHighMid, eqHigh;
    fx::StereoBand eqBand5, eqBand6;
    fx::StereoBand eqHp, eqLp;
    fx::Saturator eqSat;
    float eqOutputGain = 1.0f;
    int eqCharacter = 0;
    bool eqMsMode = false, eqHpfOn = false, eqLpfOn = false;

    // --- Compressor (kept) ---
    fx::Compressor comp;

    //==============================================================================
    // Defined in ImplCore.cpp.
    void prepare (double sampleRate, int samplesPerBlock, int channels);
    void reset();
    void setParams (const FxParams& params);
    void process (juce::AudioBuffer<float>& buffer);

    template <typename Fn>
    void forEachSample (juce::AudioBuffer<float>& buffer, Fn&& fn)
    {
        const int n = buffer.getNumSamples();
        auto* l = buffer.getWritePointer (0);
        auto* r = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : l;

        for (int i = 0; i < n; ++i)
        {
            float xl = l[i], xr = r[i];
            fn (xl, xr);
            l[i] = xl;
            if (buffer.getNumChannels() > 1) r[i] = xr;
        }
    }

    // One DSP runner per FX unit, defined in Units/.
    void runChorus (juce::AudioBuffer<float>& b);
    void runPhaser (juce::AudioBuffer<float>& b);
    void runFlanger (juce::AudioBuffer<float>& b);
    void runTape (juce::AudioBuffer<float>& b);
    void runDrift (juce::AudioBuffer<float>& b);
    void runDelay (juce::AudioBuffer<float>& b);
    void runReverse (juce::AudioBuffer<float>& b);
    void runGlitch (juce::AudioBuffer<float>& b);
    void runPlate (float inL, float inR, float modBase, float& outL, float& outR);
    void runReverb (juce::AudioBuffer<float>& b);
    void runFilter (juce::AudioBuffer<float>& b);
    void runEq (juce::AudioBuffer<float>& b);
    void runCompressor (juce::AudioBuffer<float>& b);

    // One parameter block per FX unit, called from setParams().
    void setChorusParams();
    void setPhaserParams();
    void setFlangerParams();
    void setTapeParams();
    void setDriftParams();
    void setDelayParams();
    void setReverseParams();
    void setGlitchParams();
    void setReverbParams();
    void setFilterParams();
    void setEqParams();
    void setCompressorParams();
};
} // namespace overlay80::fxrack
