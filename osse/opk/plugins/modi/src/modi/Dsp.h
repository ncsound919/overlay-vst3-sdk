// Dsp.h - Enhanced JUCE-free analog synth core (std only) for offline testing & production plugin.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "AnalogCore.hpp"
#include "synth_foundation/SynthFoundation.h"   // shared analog-circuit character primitives

namespace ms
{
constexpr int kNumVoices   = 8;
constexpr int kControlRate = 16;               // samples between coefficient updates
constexpr float kPi        = 3.14159265358979323846f;

enum Wave { Triangle = 0, Saw, Square, Pulse };

struct Params
{
    int   octave[3]   { 0, 0, 0 };             // -2..+2  (32' .. 2')
    int   wave[3]     { Saw, Saw, Square };
    float fineCents[3]{ 0.f, 0.f, 0.f };
    float level[3]    { 0.8f, 0.6f, 0.5f };
    float noise       = 0.f;
    bool  oscSync     = false;                 // Jupiter-style: OSC1 hard-syncs to OSC2
    float crossMod    = 0.f;                   // Jupiter-style: OSC2 modulates OSC1 frequency

    float cutoffHz = 1800.f, resonance = 0.25f, drive = 0.3f, envAmount = 0.5f, keyTrack = 0.5f;
    int   filterType = 0;                                            // 0 Ladder LP (legacy), 1 LP12, 2 BP12, 3 HP12
    float hpfCutoffHz = 20.f;                                        // Jupiter-style voice HPF
    float fA = 0.005f, fD = 0.4f, fS = 0.3f, fR = 0.3f;     // filter envelope (seconds / level)
    float aA = 0.005f, aD = 0.3f, aS = 0.8f, aR = 0.25f;    // amp envelope
    float drift = 0.3f, master = 0.7f;
    float bendSemis = 0.f;
    float bendRange = 2.f;

    // ---- Voice / Articulation ----
    float transpose = 0.f;
    int   voiceCount = 8;
    float pitchOffset = 0.f;
    float fineTune = 0.f;
    float legato = 0.25f;
    float glideTime = 0.04f;

    // ---- LFOs ----
    float lfo1Rate = 2.2f,  lfo2Rate = 0.45f;
    int   lfo1Wave = 0,     lfo2Wave = 1;
    float lfo1Depth = 1.0f, lfo2Depth = 1.0f;

    // ---- Mod Matrix (8 slots) ----
    // Extensibility: slots carry offset/lock; src/dst ranges are validated at sync time so
    // future schema versions can add sources/destinations without breaking old states.
    struct ModSlot { int src = 0, dst = 0; float amt = 0.f; float offset = 0.f; bool locked = false; };
    static constexpr int kModSlots = 8;
    static constexpr int kModSrcCount = 17;   // 0 Off, 1-8 legacy, 9-16 macros
    static constexpr int kModDstCount = 11;   // 0 Off, 1-7 voice, 8-10 FX
    ModSlot mod[kModSlots];

    // ---- Macro bank (host-automatable, also exposed as mod sources) ----
    float macro[8] { 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f };

    // ---- FX Delay ----
    bool  fxDelayOn = false;
    float fxDelayMix = 0.28f, fxDelayTime = 0.34f, fxDelayFb = 0.44f, fxDelayTone = 0.62f;

    // ---- FX Reverb ----
    bool  fxReverbOn = false;
    float fxReverbMix = 0.3f, fxReverbSize = 0.55f, fxReverbDamp = 0.55f;

    // ---- FX Phaser ----
    bool  fxPhaserOn = false;
    float fxPhaserMix = 0.45f, fxPhaserRate = 0.65f, fxPhaserDepth = 0.7f, fxPhaserFb = 0.35f;

    // ---- FX Flanger ----
    bool  fxFlangerOn = false;
    float fxFlangerMix = 0.42f, fxFlangerDepth = 0.5f, fxFlangerRate = 0.35f, fxFlangerFb = 0.42f;

    // ---- FX Chorus ----
    bool  fxChorusOn = false;
    float fxChorusMix = 0.35f, fxChorusRate = 0.8f, fxChorusDepth = 0.45f, fxChorusTone = 0.6f;

    // ---- FX Saturation ----
    bool  fxSatOn = false;
    float fxSatDrive = 0.42f, fxSatTone = 0.65f, fxSatMix = 0.85f;
    int   fxSatMode = 0;

    // ---- FX Filter ----
    bool  fxFilterOn = false;
    int   fxFilterType = 0;
    float fxFilterCutoff = 2600.f, fxFilterLp = 14000.f, fxFilterHp = 28.f;
    float fxFilterRes = 0.36f, fxFilterDrive = 0.25f, fxFilterMix = 1.f;

    // ---- Synthesis engine -------------------------------------------------
    // 0 Analog (3 osc + noise), 1 FM (2-op), 2 Additive (harmonic stack),
    // 3 Wavefold (sine folder), 4 Unison (detuned oscillator stack).
    int   synthMode = 0;
    float fmRatio = 2.f, fmIndex = 0.35f;
    int   harmCount = 6;
    float harmTilt = 0.45f;
    float foldAmount = 0.35f;
    int   uniVoices = 3;
    float uniDetune = 0.3f;

    // ---- per-engine signature controls -------------------------------------
    float anaSpread = 0.5f;          // analog voice pan width
    float fmFeed    = 0.f;           // FM operator feedback
    float harmOdd   = 0.f;           // additive odd/even balance
    float foldBias  = 0.f;           // wavefolder asymmetry
    float uniSub    = 0.f;           // unison sub oscillator
    float anaPwm    = 0.f;           // analog pulse width (0 = 50% duty)
    int   fmAlgo    = 0;             // 0 2-OP, 1 3-OP stack, 2 parallel
    float harmStretch = 0.f;         // additive inharmonic stretch
    int   foldStages = 3;            // wavefolder stages, 1..4
    float uniPhase  = 0.f;           // unison copy phase spread

    // ---- Combinator: a second layer of the same engine --------------------
    bool  combOn = false;
    int   combMode = 0;              // 0 Layer, 1 Ring, 2 Fold, 3 Split
    float combBalance = 0.5f, combDetune = 0.25f, combSpread = 0.4f;

    // ---- XY macro pad -----------------------------------------------------
    float xyX = 0.5f, xyY = 0.5f;
    int   xyXDst = 1, xyYDst = 0;
    float xyXAmt = 0.5f, xyYAmt = 0.5f;

    // ---- Arpeggiator ------------------------------------------------------
    bool  arpOn = false;
    int   arpMode = 0;               // Up, Down, Up-Down, Random, As Played, Chord
    int   arpRate = 3;               // index into kArpBeats
    int   arpOctaves = 1;
    int   arpSteps = 8;
    float arpGate = 0.6f, arpSwing = 0.5f, arpProb = 1.f, arpAccent = 0.35f;
    bool  arpLatch = false;
    float arpBpm = 120.f;
};

//==============================================================================
struct Rng
{
    uint32_t s = 0x9E3779B9u;
    void seed (uint32_t v) { s = v ? v : 1u; }
    float next01() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float) (s >> 8) * (1.0f / 16777216.0f); }
    float nextBi() { return next01() * 2.f - 1.f; }
};

// 3-pole 1/f Pink Noise Drift generator with multi-scale physical thermal wander
struct Drift
{
    float v = 0.f, target = 0.f, coef = 0.f;
    float b0 = 0.f, b1 = 0.f, b2 = 0.f;
    int count = 0, period = 1;
    float last = 0.f;

    void prepare (float fs, float seconds, Rng& r)
    {
        period = std::max (1, (int) (fs * seconds / kControlRate));
        coef   = 1.f - std::exp (-1.f / (0.5f * (float) period));
        v = target = r.nextBi();
        count = 0;
        b0 = b1 = b2 = 0.f;
    }

    float tick (Rng& r)                       // call once per control block
    {
        if (--count <= 0) { target = r.nextBi(); count = period; }
        v += (target - v) * coef;

        // 3-pole 1/f pink noise filter for physical thermal fluctuation
        const float white = r.nextBi();
        b0 = 0.99765f * b0 + white * 0.0990460f;
        b1 = 0.96300f * b1 + white * 0.2965164f;
        b2 = 0.57000f * b2 + white * 1.0526913f;
        const float pink = (b0 + b1 + b2 + white * 0.1848f) * 0.28f;

        // Combine slow thermal Brownian walk (70%) with 1/f pink noise (30%)
        last = std::clamp (v * 0.7f + pink * 0.3f, -1.f, 1.f);
        return last;
    }
};

//==============================================================================
struct Lfo
{
    float phase = 0.f, shVal = 0.f;
    Rng rng { 0x517cc1b7u };

    float tick (float rateHz, int wave, float dt)
    {
        phase += std::max (0.01f, rateHz) * dt;
        if (phase >= 1.f) { phase -= std::floor (phase); shVal = rng.nextBi(); }
        const float p = phase;
        switch (wave)
        {
            case 0:  return std::sin (p * 2.f * kPi);
            case 1:  return p < .25f ? p * 4.f : p < .75f ? 2.f - p * 4.f : p * 4.f - 4.f;
            case 2:  return p * 2.f - 1.f;
            case 3:  return p < .5f ? 1.f : -1.f;
            default: return shVal;
        }
    }
};

//==============================================================================
// PolyBLEP anti-aliasing residual for bandlimited analog step transitions
inline float polyBlep (float t, float dt)
{
    if (t < dt)         { t /= dt;            return t + t - t * t - 1.f; }
    if (t > 1.f - dt)   { t = (t - 1.f) / dt; return t * t + t + t + 1.f; }
    return 0.f;
}

struct Osc
{
    float phase = 0.f, tri = 0.f;
    // Non-ideal core controls. edgeSoft rounds the switching edge (reset RC),
    // droop sags the ramp top as the charging current falls.
    float edgeSoft = 0.35f, droop = 0.5f;
    float dcZ = 0.f;             // VCO DC servo state

    void reset (float startPhase)
    {
        phase = startPhase;
        tri = phase < 0.5f ? -1.f + 4.f * phase : 3.f - 4.f * phase;   // matches integrated square
    }

    static float wrap (float p) { return p - std::floor (p); }

    // Band-limit-free waveform eval at an arbitrary phase (used by FM, additive
    // and unison modes, which need to read a waveform off the current phase).
    static float eval (float t, int wave) noexcept
    {
        t -= std::floor (t);
        switch (wave)
        {
            case Saw:      return 2.f * t - 1.f;
            case Square:   return t < 0.5f ? 1.f : -1.f;
            case Triangle: return t < 0.5f ? -1.f + 4.f * t : 3.f - 4.f * t;
            default:       return t < 0.25f ? 1.f : -1.f;
        }
    }

    // Variable-width pulse (PWM). Band-limited edges, DC removed.
    float nextPulse (float dt, float duty)
    {
        const float w = std::clamp (duty, 0.06f, 0.94f);
        const float t = phase;
        float out = t < w ? 1.f : -1.f;
        out += polyBlep (t, dt) - polyBlep (wrap (t + 1.f - w), dt);
        out -= (2.f * w - 1.f);
        out *= 0.8f;
        phase += dt;
        if (phase >= 1.f) phase -= 1.f;
        return out;
    }

    float next (float dt, int wave, bool bandLimited = true)
    {
        float out = 0.f;
        const float t = phase;
        switch (wave)
        {
            case Saw:
            {
                out = 2.f * t - 1.f;
                if (bandLimited) out -= polyBlep (t, dt);
                // Non-ideal reset: the discharge switch has a finite RC, so the
                // falling edge is rounded, and the ramp top droops because the
                // charging current is not constant.
                // Charging-current droop: the top of the ramp sags with t^2.
                // The mean is removed so the cycle stays DC-free.
                out -= droop * 0.10f * (t * t - 0.3333333f);
                if (edgeSoft > 0.001f)
                {
                    const float w = 0.02f + 0.09f * edgeSoft;
                    const float d = (1.f - t) / w;
                    if (d < 1.f) out = out * d - (1.f - d);   // crossfade into the reset
                }
                // DC servo: real VCOs are servoed to zero mean so the reset
                // asymmetry does not offset the following stage.
                dcZ += 1.5e-4f * (out - dcZ);
                out -= dcZ;
                break;
            }
            case Square:
            case Triangle:
            {
                float sq = t < 0.5f ? 1.f : -1.f;
                if (bandLimited) sq += polyBlep (t, dt) - polyBlep (wrap (t + 0.5f), dt);
                if (wave == Square)
                {
                    // Subtle analog exponential decay settling response per half cycle
                    const float hp = t < 0.5f ? t : t - 0.5f;
                    sq = (sq - 0.02f * (hp * 4.f - 1.f)) * (1.f / 1.02f);
                    out = sq;
                    break;
                }

                // Analog leaky integrator with silky diode-rounding at apexes
                tri = tri * 0.9999f + 4.f * dt * sq;
                out = tri;
                break;
            }
            case Pulse:
            {
                constexpr float w = 0.25f;
                out = t < w ? 1.f : -1.f;
                if (bandLimited) out += polyBlep (t, dt) - polyBlep (wrap (t + 1.f - w), dt);
                out -= (2.f * w - 1.f);                                 // remove DC
                out *= (2.f / 3.f);                                     // peak back to +/-1
                break;
            }
        }
        phase += dt;
        if (phase >= 1.f) phase -= 1.f;
        return out;
    }
};

//==============================================================================
// 4-pole transistor-ladder style filter (Huovilainen-flavoured), tanh per stage,
// internally 4x oversampled with linear-interpolated input and averaged output.
// Features asymmetric thermal non-linearity when driven to produce even-harmonic bloom.
struct Ladder
{
    float s[4] {}, t[4] {}, prevIn = 0.f, g = 0.1f, k = 0.f, drv = 1.f, makeup = 1.f;
    float thermal = 0.f;         // cutoff scale from rail sag / thermal drift

    void reset() { for (int i = 0; i < 4; ++i) s[i] = t[i] = 0.f; prevIn = 0.f; }

    void set (float cutoffHz, float res, float drive, float fs)
    {
        const float fc = std::min (cutoffHz * (1.f + thermal), 0.45f * fs);
        g   = 1.f - std::exp (-2.f * kPi * fc / (4.f * fs));
        k   = 4.3f * std::clamp (res, 0.f, 1.f);          // >4 so max resonance self-oscillates (tanh bounds it)
        drv = 1.f + 5.f * std::clamp (drive, 0.f, 1.f);
        makeup = (1.f + 0.6f * k) / std::sqrt (drv);           // partial bass-loss compensation
    }

    float process (float x)
    {
        float acc = 0.f;
        const float asym = (drv > 1.05f) ? (drv - 1.f) * 0.035f : 0.f;
        for (int i = 0; i < 4; ++i)
        {
            const float alpha = (float) (i + 1) * 0.25f;
            const float u = prevIn + alpha * (x - prevIn);
            const float inSignal = drv * u - k * s[3];
            // Differential transistor saturation with subtle even-harmonic bloom when driven
            const float x0 = std::tanh (inSignal) + asym * (inSignal * inSignal / (1.f + inSignal * inSignal));
            s[0] += g * (x0   - t[0]); t[0] = std::tanh (s[0]);
            s[1] += g * (t[0] - t[1]); t[1] = std::tanh (s[1]);
            s[2] += g * (t[1] - t[2]); t[2] = std::tanh (s[2]);
            s[3] += g * (t[2] - t[3]); t[3] = std::tanh (s[3]);
            acc += s[3];
        }
        prevIn = x;
        return 0.25f * acc * makeup;
    }
};

//==============================================================================
struct EnvCoefs { float atk = 0.9f, dec = 0.9f, rel = 0.9f, sus = 0.f; };

inline EnvCoefs makeEnv (float a, float d, float s, float r, float fs)
{
    auto sec = [] (float x) { return std::max (x, 0.001f); };
    EnvCoefs c;
    // Snappy analog capacitor charging curve toward +12V rail clamped at +5V
    c.atk = std::exp (-1.79f / (sec (a) * fs));
    c.dec = std::exp (-3.0f  / (sec (d) * fs));
    c.rel = std::exp (-3.0f  / (sec (r) * fs));
    c.sus = std::clamp (s, 0.f, 1.f);
    return c;
}

struct Env
{
    enum Stage { Idle, Attack, Decay, Sustain, Release };
    Stage stage = Idle; float lvl = 0.f;

    void gateOn()  { stage = Attack; }
    void gateOff() { if (stage != Idle) stage = Release; }
    bool idle() const { return stage == Idle; }

    float tick (const EnvCoefs& c, float atkCoef)
    {
        switch (stage)
        {
            case Idle:    lvl = 0.f; break;
            case Attack:
                // Linear CV ramp into the exponential VCA (classic analog
                // envelope): the dB rise is exponential, which is why analog
                // attacks feel snappy instead of swelly.
                lvl += 1.2f * (1.f - atkCoef);
                if (lvl >= 1.f) { lvl = 1.f; stage = Decay; }
                break;
            case Decay:   lvl = c.sus + (lvl - c.sus) * c.dec;   if (lvl - c.sus < 1e-4f) { lvl = c.sus; stage = Sustain; } break;
            case Sustain: lvl = c.sus; break;
            case Release: lvl *= c.rel; if (lvl < 1e-4f) { lvl = 0.f; stage = Idle; } break;
        }
        return lvl;
    }
};

//==============================================================================
struct Voice
{
    bool active = false, gate = false, held = false;
    int note = 60; float curNote = 60.f; float vel = 1.f; uint64_t age = 0;
    Osc osc[3]; Drift pitchDrift[3], cutDrift; Env fenv, aenv; Ladder lad; Rng rng;
    Osc comb[3];                 // combinator B layer
    Osc uni[7];                  // unison stack copies of oscillator 1
    float combDt = 0.f;          // B layer phase increment (detuned)
    float uniDt[7] {};           // per-copy detuned increments
    Ladder ladB;                 // second ladder, only used by the Split combinator mode
    // Simple per-voice TPT SVF for non-ladder main filter modes (1=LP12,2=BP12,3=HP12).
    float svf1 = 0.f, svf2 = 0.f, svf1B = 0.f, svf2B = 0.f;
    float staticCents[3] {}, staticCut = 0.f, atkScale = 1.f, fAtk = 0.9f, aAtk = 0.9f, panL = 1.f, panR = 1.f;
    float basePan = 0.f;
    float dt[3] {}, fenvVal = 0.f, aenvVal = 0.f;
    float fmFb = 0.f;            // FM feedback memory

    // ---- analog voice hardware ----
    analog::Tolerance tol;       // per-voice component spread
    analog::AnalogVca vca;       // exponential VCA + CV feedthrough
    float resTrim = 1.f;         // resonance peak height trim
    float dcX = 0.f, dcY = 0.f;  // output coupling capacitor (DC blocker)
    float dcX2 = 0.f, dcY2 = 0.f; // second coupling cap (combinator split path)
    float hpfX = 0.f, hpfY = 0.f; // Jupiter-style voice HPF

    void start (int n, float startNote, float v, uint64_t a, const Params& p, const EnvCoefs& fc, const EnvCoefs& ac, float fs, uint32_t seed, bool legatoRetrigger)
    {
        note = n; vel = v; age = a;
        if (legatoRetrigger && active)
        {
            gate = true; held = false;
            return;
        }
        rng.seed (seed);
        active = true; gate = true; held = false; curNote = startNote;

        // Component spread: every voice is the same circuit built from parts
        // that are a few percent apart. drift = 0 gives a matched instrument.
        tol = analog::Tolerance::forVoice (seed, 0.30f + 0.70f * std::clamp (p.drift, 0.f, 1.f));
        vca.reset();
        dcX = dcY = 0.f;
        hpfX = hpfY = 0.f;

        for (int i = 0; i < 3; ++i)
        {
            osc[i].reset (rng.next01());
            comb[i].reset (rng.next01());
            pitchDrift[i].prepare (fs, 0.6f + 0.8f * rng.next01(), rng);
            staticCents[i] = rng.nextBi() * (1.f + 5.f * p.drift) + tol.pitchCents;
            // Reset-edge RC and ramp droop also vary a little unit to unit.
            osc[i].edgeSoft = 0.22f + 0.30f * std::clamp (p.drift, 0.f, 1.f) + 0.10f * rng.nextBi();
            osc[i].droop    = 0.35f + 0.35f * std::clamp (p.drift, 0.f, 1.f);
        }
        const float phSpread = std::clamp (p.uniPhase, 0.f, 1.f);
        for (int i = 0; i < 6; ++i)
            uni[i].reset (i == 0 ? rng.next01() : (float) i / 6.f * phSpread);
        uni[6].reset (0.f);
        for (int i = 0; i < 7; ++i) uniDt[i] = 0.f;
        combDt = 0.f; ladB.reset();
        cutDrift.prepare (fs, 1.2f, rng);
        staticCut = rng.nextBi() * (3.f + 25.f * p.drift) + tol.cutoffPct * 1700.f;
        atkScale  = (1.f + rng.nextBi() * 0.25f * p.drift) * tol.envPct;   // unit-to-unit envelope spread
        resTrim   = tol.resPct;
        fAtk = std::exp (std::log (fc.atk) / atkScale);
        aAtk = std::exp (std::log (ac.atk) / atkScale);
        basePan = rng.nextBi() * 0.6f * p.drift + tol.panOffset;         // voice spread widens with drift
        panL = std::cos ((basePan * 0.5f + 0.5f) * kPi * 0.5f) * 1.414f;
        panR = std::sin ((basePan * 0.5f + 0.5f) * kPi * 0.5f) * 1.414f;
        fenv = {}; aenv = {}; fenvVal = 0.f; aenvVal = 0.f; fmFb = 0.f;
        svf1 = svf2 = svf1B = svf2B = 0.f;
        fenv.gateOn(); aenv.gateOn(); lad.reset();
    }

    void release() { gate = false; held = false; fenv.gateOff(); aenv.gateOff(); }
};

//==============================================================================
//==============================================================================
// Simple one-pole lowpass filter for FX damping & summing bus smoothing
struct OnePole
{
    float z = 0.f;
    float process (float in, float coeff) { z += coeff * (in - z); return z; }
};

inline float hermite4 (float y0, float y1, float y2, float y3, float frac)
{
    const float c0 = y1;
    const float c1 = 0.5f * (y2 - y0);
    const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * frac + c2) * frac + c1) * frac + c0;
}

// 1. Stereo Classic-Filter FX: two cascaded TPT (ZDF) SVF stages, configured per model.
//    The five CLASSIC_FILTER_LABELS models are actually implemented here; previously the
//    type index only picked generic LP/HP/BP/notch responses, so four of the five names
//    did the wrong thing.
struct FxFilter
{
    float s1[2] {}, s2[2] {};        // stage A integrators (L, R)
    float s1b[2] {}, s2b[2] {};      // stage B integrators (L, R)
    OnePole guardHpL, guardHpR, guardLpL, guardLpR;

    void reset()
    {
        for (int ch = 0; ch < 2; ++ch) { s1[ch] = s2[ch] = s1b[ch] = s2b[ch] = 0.f; }
        guardHpL = guardHpR = guardLpL = guardLpR = {};
    }

    // One TPT SVF stage. Returns the lowpass; hpOut receives the highpass.
    static float stage (float x, float& s1v, float& s2v, float g, float k, float& hpOut) noexcept
    {
        const float a1 = 1.f / (1.f + g * (g + k));
        const float bp = a1 * (s1v + g * (x - s2v));
        const float lp = s2v + g * bp;
        hpOut = x - k * bp - lp;
        s1v = 2.f * bp - s1v;
        s2v = 2.f * lp - s2v;
        return lp;
    }

    void process (float inL, float inR, int type, float cutoff, float lpGuard, float hpGuard,
                  float res, float drive, float mix, float fs, float& outL, float& outR)
    {
        // Guardband filtering
        const float hpCoeff = std::clamp (2.f * kPi * hpGuard / fs, 0.0001f, 0.45f);
        const float lpCoeff = std::clamp (2.f * kPi * lpGuard / fs, 0.001f, 0.95f);
        float xL = inL - guardHpL.process (inL, hpCoeff);
        float xR = inR - guardHpR.process (inR, hpCoeff);
        xL = guardLpL.process (xL, lpCoeff);
        xR = guardLpR.process (xR, lpCoeff);

        // Drive stage with soft analog saturation
        const float drv = 1.f + 4.f * std::clamp (drive, 0.f, 1.f);
        xL = std::tanh (xL * drv);
        xR = std::tanh (xR * drv);

        const float resN = std::clamp (res, 0.f, 1.f);
        auto gOf = [fs] (float hz) { return std::tan (kPi * std::clamp (hz, 20.f, 0.45f * fs) / fs); };

        float gA = 0.f, kA = 2.f, gB = 0.f, kB = 1.4f;
        bool  hpA = false, hpB = false, useB = false;

        switch (type)
        {
            case 1:  // TB-303 Acid — single hot 12 dB lowpass with an aggressive peak
                gA = gOf (cutoff);
                kA = 2.f * (1.f - 0.96f * std::min (1.f, resN * 1.12f));
                break;

            case 2:  // SEM StateVar — smooth 12 dB lowpass, softer resonance
                gA = gOf (cutoff * 0.85f);
                kA = 2.f - 1.6f * resN;
                break;

            case 3:  // MS-20 Scream — highpass into a screaming lowpass
                gA = gOf (cutoff * 0.22f); kA = 0.9f + resN * 0.6f; hpA = true;
                gB = gOf (cutoff);         kB = std::max (0.12f, 1.2f - resN * 1.1f); useB = true;
                break;

            case 4:  // Juno HPF — cascaded 12 dB highpass
                gA = gOf (cutoff);       kA = 2.f - 1.6f * resN; hpA = true;
                gB = gOf (cutoff * 0.9f); kB = 1.4f; hpB = true; useB = true;
                break;

            case 0:  // Beasty 24 dB — cascaded lowpass ladder
            default:
                gA = gOf (cutoff);        kA = 2.f - 1.5f * resN;
                gB = gOf (cutoff * 1.03f); kB = 2.f - 1.1f * resN; useB = true;
                break;
        }

        auto run = [&] (float x, int ch) -> float
        {
            float hp = 0.f;
            float y = stage (x, s1[ch], s2[ch], gA, kA, hp);
            if (hpA) y = hp;

            if (useB)
            {
                float hp2 = 0.f;
                const float z = stage (y, s1b[ch], s2b[ch], gB, kB, hp2);
                y = hpB ? hp2 : z;
            }
            return y;
        };

        const float wetL = run (xL, 0);
        const float wetR = run (xR, 1);

        outL = inL * (1.f - mix) + wetL * mix;
        outR = inR * (1.f - mix) + wetR * mix;
    }
};

// 2. Multi-Mode Analog Saturator with Active Tone Tilt
struct FxSaturation
{
    OnePole toneL, toneR;

    void process (float inL, float inR, float drive, float tone, float mix, int mode, float fs, float& outL, float& outR)
    {
        // The curve order follows the UI's SAT_MODE_LABELS: 0 Tape, 1 Tube, 2 Fuzz, 3 Overdrive.
        // Each curve is normalised by its own full-scale value (tanh of its drive gain) so that
        // switching mode does not jump the output level — the selector changes character only.
        const float d = std::clamp (drive, 0.f, 1.f);

        auto satSample = [&](float x) -> float
        {
            switch (mode)
            {
                case 1: // Tube — asymmetric triode with 2nd-harmonic bloom
                {
                    const float k = 1.f + d * 16.f;
                    const float xd = x * k;
                    const float pos = (xd > 0.f) ? std::tanh (xd) : std::tanh (xd * 1.25f) * 0.82f;
                    return (pos + 0.07f * (xd * xd) / (1.f + xd * xd)) / std::tanh (k);
                }
                case 2: // Fuzz — class-A bias offset into a hard tanh knee
                {
                    const float k = 1.f + d * 22.f;
                    const float b = (x + 0.12f * d) * k * 1.5f;
                    return (std::tanh (b) - 0.08f * d) / std::tanh (k * 1.5f);
                }
                case 3: // Overdrive — hard knee clipper (strong odd harmonics)
                {
                    const float k = 1.f + d * 12.f;
                    const float xd = x * k;
                    const float ax = std::fabs (xd);
                    const float knee = 0.55f;
                    const float y = (ax <= knee)
                        ? xd
                        : (xd > 0.f ? 1.f : -1.f) * (knee + (1.f - knee) * std::tanh ((ax - knee) / (1.f - knee)));
                    return y / std::tanh (k);
                }
                case 0: // Tape — symmetric magnetic saturation
                default:
                {
                    const float k = 1.f + d * 10.f;
                    const float xd = x * k;
                    return (xd / std::sqrt (1.f + xd * xd)) / std::tanh (k);
                }
            }
        };

        float wetL = satSample (inL);
        float wetR = satSample (inR);

        // Tone filter: 1-pole tilt
        const float toneFreq = 800.f * std::pow (15.f, std::clamp (tone, 0.f, 1.f));
        const float toneCoeff = std::clamp (2.f * kPi * toneFreq / fs, 0.01f, 0.95f);
        wetL = toneL.process (wetL, toneCoeff);
        wetR = toneR.process (wetR, toneCoeff);

        outL = inL * (1.f - mix) + wetL * mix;
        outR = inR * (1.f - mix) + wetR * mix;
    }
};

// 3. 6-stage Stereo Analog JFET / Optical Phaser with Quadrature Stereo LFO & Nonlinear Feedback
struct FxPhaser
{
    float apL[6] {}, apR[6] {};
    float lfoPhase = 0.f;

    void reset()
    {
        for (int i = 0; i < 6; ++i) apL[i] = apR[i] = 0.f;
        lfoPhase = 0.f;
    }

    void process (float inL, float inR, float rateHz, float depth, float fb, float mix, float fs, float& outL, float& outR)
    {
        lfoPhase += rateHz / fs;
        if (lfoPhase >= 1.f) lfoPhase -= 1.f;

        // Quadrature stereo LFO: L is sine, R is cosine (90 deg phase offset)
        const float lfoL = std::sin (lfoPhase * 2.f * kPi);
        const float lfoR = std::cos (lfoPhase * 2.f * kPi);

        const float minF = 180.f, maxF = 4200.f;
        const float fL = std::clamp (minF * std::pow (maxF / minF, 0.5f + 0.5f * lfoL * depth), minF, 0.45f * fs);
        const float fR = std::clamp (minF * std::pow (maxF / minF, 0.5f + 0.5f * lfoR * depth), minF, 0.45f * fs);

        const float tL = std::tan (kPi * fL / fs);
        const float a1L = (tL - 1.f) / (tL + 1.f);
        const float tR = std::tan (kPi * fR / fs);
        const float a1R = (tR - 1.f) / (tR + 1.f);

        // Feedback with soft analog saturation
        const float fbClamped = std::clamp (fb, -0.92f, 0.92f);
        float xL = inL + std::tanh (apL[5] * fbClamped);
        float xR = inR + std::tanh (apR[5] * fbClamped);

        for (int i = 0; i < 6; ++i)
        {
            const float yL = a1L * xL + apL[i]; apL[i] = xL - a1L * yL; xL = yL;
            const float yR = a1R * xR + apR[i]; apR[i] = xR - a1R * yR; xR = yR;
        }

        outL = inL * (1.f - mix * 0.5f) + xL * mix;
        outR = inR * (1.f - mix * 0.5f) + xR * mix;
    }
};

// 4. True BBD (Bucket-Brigade Device) Stereo Chorus / Flanger with Hermite Interpolation
struct FxFlanger
{
    std::vector<float> bufL, bufR;
    size_t writePos = 0;
    float lfoPhase = 0.f;
    OnePole bbdLpL, bbdLpR;

    void prepare (float fs)
    {
        const size_t maxS = (size_t) (fs * 0.05f) + 16; // 50ms buffer
        bufL.assign (maxS, 0.f);
        bufR.assign (maxS, 0.f);
        writePos = 0;
        lfoPhase = 0.f;
        bbdLpL = bbdLpR = {};
    }

    void process (float inL, float inR, float rateHz, float depth, float fb, float mix, float fs, float& outL, float& outR)
    {
        if (bufL.empty()) { outL = inL; outR = inR; return; }
        const size_t len = bufL.size();

        lfoPhase += rateHz / fs;
        if (lfoPhase >= 1.f) lfoPhase -= 1.f;

        // Inverted stereo LFO for wide spatial movement
        const float lfoL = std::sin (lfoPhase * 2.f * kPi);
        const float lfoR = -lfoL;

        // Delay sweep between 0.8ms and 7.0ms
        const float baseSec = 0.0028f;
        const float modSec  = 0.0022f * depth;
        const float dL = std::clamp ((baseSec + modSec * lfoL) * fs, 2.f, (float)(len - 5));
        const float dR = std::clamp ((baseSec + modSec * lfoR) * fs, 2.f, (float)(len - 5));

        auto readHermite = [&](const std::vector<float>& buf, float delay) -> float
        {
            const int dInt = (int) delay;
            const float frac = delay - (float) dInt;
            const size_t p1 = (writePos + len - (size_t) dInt) % len;
            const size_t p0 = (p1 + len - 1) % len;
            const size_t p2 = (p1 + 1) % len;
            const size_t p3 = (p1 + 2) % len;
            return hermite4 (buf[p0], buf[p1], buf[p2], buf[p3], frac);
        };

        float wetL = readHermite (bufL, dL);
        float wetR = readHermite (bufR, dR);

        // BBD reconstruction filter (~7 kHz lowpass)
        const float bbdCoeff = std::clamp (2.f * kPi * 7000.f / fs, 0.1f, 0.85f);
        wetL = bbdLpL.process (wetL, bbdCoeff);
        wetR = bbdLpR.process (wetR, bbdCoeff);

        // Feedback with soft tape saturation
        const float fbClamped = std::clamp (fb, -0.92f, 0.92f);
        bufL[writePos] = std::tanh (inL + wetL * fbClamped);
        bufR[writePos] = std::tanh (inR + wetR * fbClamped);
        writePos = (writePos + 1) % len;

        outL = inL * (1.f - mix * 0.5f) + wetL * mix;
        outR = inR * (1.f - mix * 0.5f) + wetR * mix;
    }
};

// 4b. Stereo BBD Chorus (compact, modulation-focused; no feedback, wide stereo LFO)
struct FxChorus
{
    std::vector<float> bufL, bufR;
    size_t writePos = 0;
    float lfoPhase = 0.f;
    OnePole toneL, toneR, lpL, lpR;

    void prepare (float fs)
    {
        const size_t maxS = (size_t) (fs * 0.06f) + 16; // 60ms buffer
        bufL.assign (maxS, 0.f);
        bufR.assign (maxS, 0.f);
        writePos = 0;
        lfoPhase = 0.f;
        toneL = toneR = lpL = lpR = {};
    }

    void reset()
    {
        std::fill (bufL.begin(), bufL.end(), 0.f);
        std::fill (bufR.begin(), bufR.end(), 0.f);
        writePos = 0; lfoPhase = 0.f;
        toneL = toneR = lpL = lpR = {};
    }

    void process (float inL, float inR, float rateHz, float depth, float tone, float mix, float fs, float& outL, float& outR)
    {
        if (bufL.empty()) { outL = inL; outR = inR; return; }
        const size_t len = bufL.size();

        lfoPhase += std::max (0.01f, rateHz) / fs;
        if (lfoPhase >= 1.f) lfoPhase -= std::floor (lfoPhase);

        // Quadrature/inverted LFO for stereo width
        const float lfoL = std::sin (lfoPhase * 2.f * kPi);
        const float lfoR = std::cos (lfoPhase * 2.f * kPi);

        const float baseSec = 0.012f;
        const float modSec  = 0.008f * std::clamp (depth, 0.f, 1.f);
        const float dL = std::clamp ((baseSec + modSec * lfoL) * fs, 2.f, (float) (len - 5));
        const float dR = std::clamp ((baseSec + modSec * lfoR) * fs, 2.f, (float) (len - 5));

        auto readHermite = [&] (const std::vector<float>& buf, float delay) -> float
        {
            const int dInt = (int) delay;
            const float frac = delay - (float) dInt;
            const size_t p1 = (writePos + len - (size_t) dInt) % len;
            const size_t p0 = (p1 + len - 1) % len;
            const size_t p2 = (p1 + 1) % len;
            const size_t p3 = (p1 + 2) % len;
            return hermite4 (buf[p0], buf[p1], buf[p2], buf[p3], frac);
        };

        float wetL = readHermite (bufL, dL);
        float wetR = readHermite (bufR, dR);

        // BBD-style bandwidth limit and tone tilt
        const float lpCoeff = std::clamp (2.f * kPi * 8000.f / fs, 0.1f, 0.9f);
        wetL = lpL.process (wetL, lpCoeff);
        wetR = lpR.process (wetR, lpCoeff);
        const float toneFreq = 900.f * std::pow (10.f, std::clamp (tone, 0.f, 1.f));
        const float toneCoeff = std::clamp (2.f * kPi * toneFreq / fs, 0.01f, 0.95f);
        wetL = toneL.process (wetL, toneCoeff);
        wetR = toneR.process (wetR, toneCoeff);

        bufL[writePos] = inL;
        bufR[writePos] = inR;
        writePos = (writePos + 1) % len;

        const float m = std::clamp (mix, 0.f, 1.f);
        outL = inL * (1.f - m * 0.5f) + wetL * m;
        outR = inR * (1.f - m * 0.5f) + wetR * m;
    }
};

// 5. Stereo Vintage Tape Delay with Ping-Pong Cross-Feed, Tone Damping, and Hermite Interpolation
struct FxDelay
{
    std::vector<float> bufL, bufR;
    size_t writePos = 0;
    float smoothTime = 0.35f;
    float slewCoef = 0.0015f;
    OnePole dampL, dampR, hpL, hpR;

    void prepare (size_t maxSamples, float fs = 48000.f)
    {
        bufL.assign (maxSamples, 0.f);
        bufR.assign (maxSamples, 0.f);
        writePos = 0;
        smoothTime = 0.35f;
        dampL = dampR = hpL = hpR = {};
        // ~1.5 s time constant for the tape time-slew, independent of sample rate
        slewCoef = 1.f - std::exp (-1.f / (1.5f * std::max (8000.f, fs)));
    }

    void process (float inL, float inR, float delaySec, float fb, float tone, float mix, float fs, float& outL, float& outR)
    {
        if (bufL.empty()) { outL = inL; outR = inR; return; }
        const size_t len = bufL.size();

        // Smooth delay time slewing for organic tape pitch inertia
        smoothTime += (delaySec - smoothTime) * slewCoef;
        const float delaySamples = std::clamp (smoothTime * fs, 4.f, (float) (len - 6));

        auto readHermite = [&](const std::vector<float>& buf, float delay) -> float
        {
            const int dInt = (int) delay;
            const float frac = delay - (float) dInt;
            const size_t p1 = (writePos + len - (size_t) dInt) % len;
            const size_t p0 = (p1 + len - 1) % len;
            const size_t p2 = (p1 + 1) % len;
            const size_t p3 = (p1 + 2) % len;
            return hermite4 (buf[p0], buf[p1], buf[p2], buf[p3], frac);
        };

        // Slight micro-offset between L and R for natural stereo tape depth
        float wetL = readHermite (bufL, delaySamples);
        float wetR = readHermite (bufR, std::clamp (delaySamples * 1.015f, 4.f, (float)(len - 6)));

        // Dual Tone: Low-cut cleanup (85Hz) + High-cut tape damping
        const float lowCutCoeff = std::clamp (2.f * kPi * 85.f / fs, 0.001f, 0.1f);
        wetL -= hpL.process (wetL, lowCutCoeff);
        wetR -= hpR.process (wetR, lowCutCoeff);

        const float dampFreq = 1200.f * std::pow (12.f, std::clamp (tone, 0.05f, 0.95f));
        const float dampCoeff = std::clamp (2.f * kPi * dampFreq / fs, 0.05f, 0.92f);
        wetL = dampL.process (wetL, dampCoeff);
        wetR = dampR.process (wetR, dampCoeff);

        // Ping-pong cross-feed (15% cross-coupling between L and R repeats)
        const float fbClamped = std::clamp (fb, 0.f, 0.95f);
        const float feedL = wetL * 0.85f + wetR * 0.15f;
        const float feedR = wetR * 0.85f + wetL * 0.15f;

        // Tape head asymmetric saturation in feedback loop
        bufL[writePos] = std::tanh (inL + feedL * fbClamped);
        bufR[writePos] = std::tanh (inR + feedR * fbClamped);
        writePos = (writePos + 1) % len;

        outL = inL * (1.f - mix) + wetL * mix;
        outR = inR * (1.f - mix) + wetR * mix;
    }
};

// 6. Studio Dattorro / Schroeder Algorithmic Reverberator with Pre-Diffusion, 8 Prime Combs, and Post-Diffusion
struct FxReverb
{
    // 4 Pre-diffusers (allpass)
    static constexpr int kNumDiffusers = 4;
    std::vector<float> diffBuf[kNumDiffusers][2];
    size_t diffPos[kNumDiffusers][2] {};

    // 8 Parallel Comb filters (4 Left, 4 Right)
    static constexpr int kNumCombs = 4;
    std::vector<float> combBuf[kNumCombs][2];
    size_t combPos[kNumCombs][2] {};
    OnePole combDamp[kNumCombs][2];

    // 2 Post-diffusers (allpass)
    std::vector<float> postBuf[2];
    size_t postPos[2] {};

    void prepare (float fs)
    {
        // Pre-diffuser delay times (prime sample lengths around 3ms - 15ms)
        const int diffDelays[kNumDiffusers][2] = {
            { (int)(0.0047f * fs), (int)(0.0051f * fs) },
            { (int)(0.0073f * fs), (int)(0.0079f * fs) },
            { (int)(0.0113f * fs), (int)(0.0121f * fs) },
            { (int)(0.0163f * fs), (int)(0.0171f * fs) }
        };
        for (int i = 0; i < kNumDiffusers; ++i)
        {
            diffBuf[i][0].assign ((size_t) diffDelays[i][0], 0.f);
            diffBuf[i][1].assign ((size_t) diffDelays[i][1], 0.f);
            diffPos[i][0] = diffPos[i][1] = 0;
        }

        // 4 stereo comb lines with mutually prime delays (28ms - 45ms)
        const int combDelays[kNumCombs][2] = {
            { (int)(0.0297f * fs), (int)(0.0313f * fs) },
            { (int)(0.0371f * fs), (int)(0.0389f * fs) },
            { (int)(0.0411f * fs), (int)(0.0433f * fs) },
            { (int)(0.0457f * fs), (int)(0.0471f * fs) }
        };
        for (int c = 0; c < kNumCombs; ++c)
        {
            combBuf[c][0].assign ((size_t) combDelays[c][0], 0.f);
            combBuf[c][1].assign ((size_t) combDelays[c][1], 0.f);
            combPos[c][0] = combPos[c][1] = 0;
            combDamp[c][0] = combDamp[c][1] = {};
        }

        // Post-diffusers
        postBuf[0].assign ((size_t)(0.0097f * fs), 0.f);
        postBuf[1].assign ((size_t)(0.0109f * fs), 0.f);
        postPos[0] = postPos[1] = 0;
    }

    void process (float inL, float inR, float size, float damp, float mix, float& outL, float& outR)
    {
        if (combBuf[0][0].empty()) { outL = inL; outR = inR; return; }

        // 1. Input Allpass Pre-Diffusion (smears transients into smooth cloud)
        float dL = inL * 0.5f, dR = inR * 0.5f;
        constexpr float diffCoeff = 0.65f;
        for (int i = 0; i < kNumDiffusers; ++i)
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                auto& buf = diffBuf[i][ch];
                const size_t len = buf.size();
                const size_t pos = diffPos[i][ch] % len;
                float& inVal = (ch == 0) ? dL : dR;
                const float bufOut = buf[pos];
                const float apOut = -inVal * diffCoeff + bufOut;
                buf[pos] = inVal + bufOut * diffCoeff;
                diffPos[i][ch]++;
                inVal = apOut;
            }
        }

        // 2. Parallel Comb Filters with High-Frequency Absorption
        const float fb = std::clamp (0.72f + 0.26f * size, 0.4f, 0.985f);
        const float dampCoeff = std::clamp (1.f - damp * 0.72f, 0.05f, 0.95f);

        float sumL = 0.f, sumR = 0.f;
        for (int c = 0; c < kNumCombs; ++c)
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                auto& buf = combBuf[c][ch];
                const size_t len = buf.size();
                const size_t pos = combPos[c][ch] % len;
                float outComb = buf[pos];
                if (ch == 0) sumL += outComb; else sumR += outComb;

                outComb = combDamp[c][ch].process (outComb, dampCoeff);
                buf[pos] = ((ch == 0) ? dL : dR) + outComb * fb;
                combPos[c][ch]++;
            }
        }
        sumL *= 0.25f; sumR *= 0.25f;

        // 3. Post-comb cross-diffusion for wide stereo dispersion
        {
            const size_t p0 = postPos[0] % postBuf[0].size();
            const float b0 = postBuf[0][p0];
            const float y0 = -sumL * 0.5f + b0;
            postBuf[0][p0] = sumL + b0 * 0.5f;
            postPos[0]++;
            sumL = y0;

            const size_t p1 = postPos[1] % postBuf[1].size();
            const float b1 = postBuf[1][p1];
            const float y1 = -sumR * 0.5f + b1;
            postBuf[1][p1] = sumR + b1 * 0.5f;
            postPos[1]++;
            sumR = y1;
        }

        outL = inL * (1.f - mix * 0.7f) + sumL * mix;
        outR = inR * (1.f - mix * 0.7f) + sumR * mix;
    }
};

//==============================================================================
class Engine
{
public:
    void prepare (double sampleRate)
    {
        fs = (float) sampleRate;
        for (auto& v : voices) v = {};
        filterFx.reset();
        phaser.reset();
        flanger.prepare (fs);
        chorus.prepare (fs);
        delay.prepare ((size_t) (fs * 2.0f), fs);
        reverb.prepare (fs);

        // Output stage: coupling caps, transformer core, hiss and mains hum.
        psu.prepare (fs);
        psu.reset();
        outL.prepare (fs, 5.0f, 21000.0f);
        outR.prepare (fs, 5.0f, 21000.0f);
        outL.setNoise (-99.0f, -114.0f);
        outR.setNoise (-99.0f, -114.0f);
        outL.noise.seed (0x51ed2701u);
        outR.noise.seed (0x1b39a7d5u);
        psuRail = 1.0f;

        setParams (params);
    }

    void setParams (const Params& p)
    {
        const bool arpWas = params.arpOn;
        params = p;
        fcoef = makeEnv (p.fA, p.fD, p.fS, p.fR, fs);
        acoef = makeEnv (p.aA, p.aD, p.aS, p.aR, fs);

        // ---- XY macro pad: continuous 0..1 axes mapped onto six destinations ----
        xyCut = 1.f; xyDet = 0.f; xyDrive = 0.f; xyPan = 0.f; xyLfoMul = 1.f; xyRevAdd = 0.f;
        modFxFilterCut = 0.f; modFxPhaserDepth = 0.f; modFxDelayMix = 0.f;
        auto xyApply = [&] (int dst, float amt, float v)
        {
            const float b = std::clamp (v, 0.f, 1.f) - 0.5f;
            switch (dst)
            {
                case 0: xyCut    *= std::exp2 (b * amt * 5.f); break;   // cutoff
                case 1: xyDet    += b * amt * 60.f;            break;   // detune (cents)
                case 2: xyDrive  += b * amt * 0.8f;            break;   // filter drive
                case 3: xyPan    += b * amt * 0.9f;            break;   // stereo pan
                case 4: xyLfoMul *= std::exp2 (b * amt * 3.f); break;   // LFO rate
                default: xyRevAdd += b * amt * 0.7f;           break;   // reverb mix
            }
        };
        xyApply (p.xyXDst, p.xyXAmt, p.xyX);
        xyApply (p.xyYDst, p.xyYAmt, p.xyY);

        // ---- Additive table: rebuilt only when the harmonic spec actually changes ----
        if (p.harmCount != addCount || std::fabs (p.harmTilt - addTilt) > 1e-4f
            || std::fabs (p.harmOdd - addOdd) > 1e-4f
            || std::fabs (p.harmStretch - addStretch) > 1e-4f)
            rebuildAdditive (p.harmCount, p.harmTilt, p.harmOdd, p.harmStretch);

        // ---- Arpeggiator transitions ----
        if (arpWas && ! p.arpOn)
        {
            releaseArpNotes();
            arpHeldCount = 0; arpKeysDown = 0; arpStep = 0; arpClock = 0.0;
        }
    }

    void noteOn (int note, float vel)
    {
        if (params.arpOn) { arpHold (note, vel); return; }
        startVoice (note, vel);
    }

    void noteOff (int note)
    {
        if (params.arpOn) { arpRelease (note); return; }
        releaseVoice (note);
    }

    void startVoice (int note, float vel)
    {
        const int maxV = std::clamp (params.voiceCount, 1, kNumVoices);
        const bool legatoOn = (params.legato >= 0.45f);
        const float glideSec = std::max (0.f, params.glideTime);

        if (maxV == 1)
        {
            // Mono mode with glide & legato tracking
            auto it = std::remove (monoStack.begin(), monoStack.end(), note);
            monoStack.erase (it, monoStack.end());
            monoStack.push_back (note);

            Voice& v0 = voices[0];
            for (int i = 1; i < kNumVoices; ++i)
                if (voices[i].active) voices[i].release();

            const bool wasPlaying = v0.active && v0.gate;
            seedGen = seedGen * 1664525u + 1013904223u;
            const float startNote = (glideSec > 0.002f) ? (v0.active ? v0.curNote : (float) lastNote) : (float) note;
            v0.start (note, startNote, vel, ++counter, params, fcoef, acoef, fs, seedGen, legatoOn && wasPlaying);
            lastNote = note;
            return;
        }

        // Polyphonic voice allocation
        Voice* v = nullptr;
        for (int i = 0; i < maxV; ++i)
            if (! voices[i].active) { v = &voices[i]; break; }

        if (! v) // Voice stealing: oldest releasing, else oldest
        {
            for (int i = 0; i < maxV; ++i)
                if (! voices[i].gate && (! v || voices[i].age < v->age)) v = &voices[i];
            if (! v)
            {
                v = &voices[0];
                for (int i = 0; i < maxV; ++i)
                    if (voices[i].age < v->age) v = &voices[i];
            }
        }
        seedGen = seedGen * 1664525u + 1013904223u;
        const float startNote = (glideSec > 0.002f) ? (float) lastNote : (float) note;
        v->start (note, startNote, vel, ++counter, params, fcoef, acoef, fs, seedGen, false);
        lastNote = note;
    }

    void releaseVoice (int note)
    {
        const int maxV = std::clamp (params.voiceCount, 1, kNumVoices);
        if (maxV == 1)
        {
            auto it = std::remove (monoStack.begin(), monoStack.end(), note);
            monoStack.erase (it, monoStack.end());
            Voice& v0 = voices[0];
            if (! monoStack.empty())
            {
                const int prev = monoStack.back();
                v0.note = prev;
                lastNote = prev;
                return;
            }
            if (v0.active && v0.gate)
            {
                if (sustainDown) { v0.held = true; v0.gate = false; }
                else v0.release();
            }
            return;
        }

        for (auto& v : voices)
            if (v.active && v.gate && v.note == note)
            {
                if (sustainDown) { v.held = true; v.gate = false; }
                else v.release();
            }
    }

    void setSustain (bool down)
    {
        sustainDown = down;
        if (! down) for (auto& v : voices) if (v.active && v.held) v.release();
    }

    void allNotesOff()
    {
        for (auto& v : voices) if (v.active) v.release();
        monoStack.clear();
        sustainDown = false;
    }

    int activeVoices() const
    {
        int n = 0;
        for (auto& v : voices) n += v.active ? 1 : 0;
        return n;
    }

    void render (float* L, float* R, int n)
    {
        for (int i = 0; i < n; ++i) { L[i] = 0.f; R[i] = 0.f; }

        // Control-rate pass: the global LFOs (and each voice's per-segment coefficients)
        // advance exactly once per kControlRate samples, however many voices are sounding.
        // Previously the LFOs were ticked inside every voice's own render loop, so their
        // rate multiplied by the polyphony.
        const float dtCtrl = (float) kControlRate / fs;
        for (int pos = 0; pos < n; pos += kControlRate)
        {
            const int len = std::min (kControlRate, n - pos);
            advanceArp (len);

            // Shared power supply: every sounding voice draws envelope current,
            // so a loud chord sags the rails and the whole instrument breathes.
            float demand = 0.f;
            for (auto& v : voices)
                if (v.active) demand += v.aenvVal * 0.26f;
            psuRail = psu.tick (demand);

            const float lfo1Val = lfo1.tick (params.lfo1Rate * xyLfoMul, params.lfo1Wave, dtCtrl) * params.lfo1Depth;
            const float lfo2Val = lfo2.tick (params.lfo2Rate * xyLfoMul, params.lfo2Wave, dtCtrl) * params.lfo2Depth;
            { const float ma = 1.f - std::exp(-dtCtrl / 0.025f); for (int mi=0; mi<8; ++mi) macroSm[mi] += (params.macro[mi] - macroSm[mi]) * ma; }

            // Global FX mod destinations (8-10): evaluate once per control block.
            // Per-voice sources use the first active voice as representative.
            modFxFilterCut = 0.f; modFxPhaserDepth = 0.f; modFxDelayMix = 0.f;
            {
                const Voice* rep = nullptr;
                for (auto& v : voices) { if (v.active) { rep = &v; break; } }
                const float bendNorm = params.bendSemis / std::max(0.1f, params.bendRange);
                for (int m = 0; m < 8; ++m)
                {
                    const int srcId = params.mod[m].src;
                    const int dstId = params.mod[m].dst;
                    const float amt = params.mod[m].amt;
                    const float off = params.mod[m].offset;
                    // lock is schema/UI metadata; locked slots still apply unless explicitly disabled by future schema.
                    if (srcId == 0 || dstId < 8 || (std::fabs (amt) < 1e-4f && std::fabs (off) < 1e-4f)) continue;
                    float sv = 0.f;
                    switch (srcId)
                    {
                        case 1: sv = lfo1Val; break;
                        case 2: sv = lfo2Val; break;
                        case 3: sv = rep ? rep->fenvVal : 0.f; break;
                        case 4: sv = rep ? rep->aenvVal : 0.f; break;
                        case 5: sv = rep ? rep->vel : 0.f; break;
                        case 6: sv = rep ? (rep->curNote - 60.f) / 36.f : 0.f; break;
                        case 7: sv = rep ? rep->cutDrift.last : 0.f; break;
                        case 8: sv = bendNorm; break;
                        default:
                            if (srcId >= 9 && srcId <= 16)
                                sv = macroSm[(size_t) (srcId - 9)] * 2.f - 1.f;
                            break;
                    }
                    const float modVal = sv * amt + off;
                    switch (dstId)
                    {
                        case 8:  modFxFilterCut   += modVal * 4.5f; break; // FX LP Cut (octaves)
                        case 9:  modFxPhaserDepth += modVal;         break; // FX Phaser Depth
                        case 10: modFxDelayMix    += modVal;         break; // FX Delay Mix
                        default: break;
                    }
                }
            }

            for (auto& v : voices)
                if (v.active)
                    renderVoiceSegment (v, L, R, pos, len, lfo1Val, lfo2Val);
        }

        const Params& p = params;

        // ---- Stereo FX Chain (active when enabled) ----
        const float fxFilterCutMod = std::clamp (p.fxFilterCutoff * std::exp2 (modFxFilterCut), 20.f, 20000.f);
        const float fxPhaserDepthMod = std::clamp (p.fxPhaserDepth + modFxPhaserDepth, 0.f, 1.f);
        const float fxDelayMixMod = std::clamp (p.fxDelayMix + modFxDelayMix, 0.f, 1.f);

        if (p.fxFilterOn)
        {
            for (int i = 0; i < n; ++i)
                filterFx.process (L[i], R[i], p.fxFilterType, fxFilterCutMod, p.fxFilterLp, p.fxFilterHp,
                                  p.fxFilterRes, p.fxFilterDrive, p.fxFilterMix, fs, L[i], R[i]);
        }

        if (p.fxSatOn)
        {
            for (int i = 0; i < n; ++i)
                saturation.process (L[i], R[i], p.fxSatDrive, p.fxSatTone, p.fxSatMix, p.fxSatMode, fs, L[i], R[i]);
        }

        if (p.fxPhaserOn)
        {
            for (int i = 0; i < n; ++i)
                phaser.process (L[i], R[i], p.fxPhaserRate, fxPhaserDepthMod, p.fxPhaserFb, p.fxPhaserMix, fs, L[i], R[i]);
        }

        if (p.fxFlangerOn)
        {
            for (int i = 0; i < n; ++i)
                flanger.process (L[i], R[i], p.fxFlangerRate, p.fxFlangerDepth, p.fxFlangerFb, p.fxFlangerMix, fs, L[i], R[i]);
        }

        if (p.fxChorusOn)
        {
            for (int i = 0; i < n; ++i)
                chorus.process (L[i], R[i], p.fxChorusRate, p.fxChorusDepth, p.fxChorusTone, p.fxChorusMix, fs, L[i], R[i]);
        }

        if (p.fxDelayOn)
        {
            for (int i = 0; i < n; ++i)
                delay.process (L[i], R[i], p.fxDelayTime, p.fxDelayFb, p.fxDelayTone, fxDelayMixMod, fs, L[i], R[i]);
        }

        if (p.fxReverbOn)
        {
            for (int i = 0; i < n; ++i)
                reverb.process (L[i], R[i], p.fxReverbSize, p.fxReverbDamp,
                                std::clamp (p.fxReverbMix + xyRevAdd, 0.f, 1.f), L[i], R[i]);
        }

        // ---- Analog summing bus: coupling caps, output transformer, noise ----
        const float masterGain = p.master * 1.15f;
        // Louder patches push the output core harder, as they would in hardware.
        const float outDrive = std::clamp (0.10f + 0.28f * p.master, 0.f, 1.f);
        auto sc = [](float x){ const float ax=std::abs(x); return ax<=1.2f?x:(x/ax)*(1.2f+(ax-1.2f)/(1.f+(ax-1.2f)*(ax-1.2f))*0.35f); };
        for (int i = 0; i < n; ++i)
        {
            L[i] = sc (outL.process (L[i] * masterGain, outDrive, fs));
            R[i] = sc (outR.process (R[i] * masterGain, outDrive, fs));
        }
    }

private:
    // Renders one control-rate segment (len <= kControlRate samples) of a single voice.
    void renderVoiceSegment (Voice& v, float* L, float* R, int pos, int len,
                             float lfo1Val, float lfo2Val)
    {
        const Params& p = params;
        const float glideSec = std::max (0.f, p.glideTime);
        const float glideCoef = (glideSec > 0.002f) ? (1.f - std::exp (-kControlRate / (glideSec * fs * 0.42f))) : 1.f;
        const float globalSemis = p.transpose + p.pitchOffset;
        const float globalCents = p.fineTune;

        {
            v.curNote += ((float) v.note - v.curNote) * glideCoef;

            const float driftTick = v.cutDrift.tick (v.rng);

            // ---- Mod Matrix Evaluation ----
            float modCut = 0.f, modRes = 0.f, modDrv = 0.f, modPitch = 0.f, modDetune = 0.f, modAmp = 0.f, modPan = 0.f;
            const float keyNorm = (v.curNote - 60.f) / 36.f;
            const float bendNorm = p.bendSemis / std::max(0.1f, p.bendRange);

            for (int m = 0; m < 8; ++m)
            {
                const int srcId = p.mod[m].src;
                const int dstId = p.mod[m].dst;
                const float amt = p.mod[m].amt;
                const float off = p.mod[m].offset;
                // lock is schema/UI metadata; locked slots still apply unless explicitly disabled by future schema.
                if (srcId == 0 || dstId == 0 || (std::fabs (amt) < 1e-4f && std::fabs (off) < 1e-4f)) continue;

                float sv = 0.f;
                switch (srcId)
                {
                    case 1: sv = lfo1Val; break;
                    case 2: sv = lfo2Val; break;
                    case 3: sv = v.fenvVal; break;
                    case 4: sv = v.aenvVal; break;
                    case 5: sv = v.vel; break;
                    case 6: sv = keyNorm; break;
                    case 7: sv = driftTick; break;
                    case 8: sv = bendNorm; break;
                    default:
                        if (srcId >= 9 && srcId <= 16)
                            sv = macroSm[(size_t) (srcId - 9)] * 2.f - 1.f; // 0..1 -> -1..1
                        break;
                }
                const float modVal = sv * amt + off;
                switch (dstId)
                {
                    case 1: modCut    += modVal * 4.5f; break;
                    case 2: modRes    += modVal * 0.72f; break;
                    case 3: modDrv    += modVal * 0.65f; break;
                    case 4: modPitch  += modVal * 12.f; break;
                    case 5: modDetune += modVal * 65.f; break;
                    case 6: modAmp    += modVal * 0.8f; break;
                    case 7: modPan    += modVal * 0.9f; break;
                    default: break;
                }
            }

            // Stereo Pan with modulation (mod matrix + XY pad)
            const float spreadMul = 0.25f + 1.5f * std::clamp (p.anaSpread, 0.f, 1.f);
            const float panClamped = std::clamp (v.basePan * spreadMul + modPan + xyPan, -1.f, 1.f);
            const float pL = std::cos ((panClamped * 0.5f + 0.5f) * kPi * 0.5f) * 1.414f;
            const float pR = std::sin ((panClamped * 0.5f + 0.5f) * kPi * 0.5f) * 1.414f;
            const float ampModMul = std::clamp (1.f + modAmp, 0.f, 1.6f);

            // ---- Control-rate pitch & filter updates ----
            // Rail sag pulls the exponential converter flat, so pitch droops a
            // little under load exactly like a real VCO CV rail.
            const float pitchCents = (1.5f + 10.f * p.drift);
            const float railCents  = (psuRail - 1.f) * 22.f;
            // Cycle-to-cycle micro thermal fluctuation (destroys sterile digital comb filtering)
            const float microJitter = 1.f + 0.00015f * p.drift * v.rng.nextBi();

            for (int o = 0; o < 3; ++o)
            {
                const float det = (o == 1) ? (modDetune + xyDet) : (o == 2) ? -(modDetune + xyDet) : 0.f;
                const float semis = (v.curNote - 69.f) + globalSemis + p.bendSemis + modPitch + 12.f * (float) p.octave[o]
                                  + (p.fineCents[o] + det + globalCents + v.staticCents[o] + railCents
                                     + pitchCents * v.pitchDrift[o].tick (v.rng)) * 0.01f;
                v.dt[o] = std::min (440.f * std::exp2 (semis / 12.f) / fs * microJitter, 0.45f);
            }

            // Combinator B layer: a detuned copy of oscillator 1
            {
                const float combCents = v.staticCents[0] + std::clamp (p.combDetune, 0.f, 1.f) * 35.f + xyDet;
                const float semis = (v.curNote - 69.f) + globalSemis + p.bendSemis + modPitch + 12.f * (float) p.octave[0]
                                  + (p.fineCents[0] + combCents + globalCents) * 0.01f;
                v.combDt = std::min (440.f * std::exp2 (semis / 12.f) / fs * microJitter, 0.45f);
            }

            // Unison stack: symmetric detune spread around oscillator 1
            for (int k = 0; k < 7; ++k)
            {
                const float rank = (float) ((k + 2) / 2) / 3.5f;
                const float cents = (k % 2 == 0 ? -1.f : 1.f) * rank * std::clamp (p.uniDetune, 0.f, 1.f) * 40.f;
                v.uniDt[k] = std::min (v.dt[0] * std::exp2 (cents / 1200.f), 0.45f);
            }
            v.uniDt[6] = std::min (v.dt[0] * 0.5f, 0.45f);      // sub oscillator copy

            const float cutCents = (5.f + 40.f * p.drift) * driftTick + v.staticCut;
            const float octs = p.envAmount * v.fenvVal * 5.f
                             + p.keyTrack * (float) (v.note - 60) / 12.f + cutCents / 1200.f + modCut;
            const float cutoff = std::clamp (p.cutoffHz * xyCut * psu.cutoffScale() * std::exp2 (octs), 20.f, 20000.f);
            const float res    = std::clamp (p.resonance * v.resTrim + modRes, 0.f, 1.f);
            const float drive  = std::clamp (p.drive + modDrv + xyDrive, 0.f, 1.f);
            v.lad.thermal = psu.cutoffScale() - 1.f;
            v.lad.set (cutoff, res, drive, fs);
            if (p.combOn) { v.ladB.thermal = v.lad.thermal; v.ladB.set (cutoff, res, drive, fs); }

            // SVF coefficients for main filter types 1-3 (LP12/BP12/HP12). Type 0 uses ladder above.
            const float svfG = std::tan (kPi * std::clamp (cutoff, 20.f, 0.45f * fs) / fs);
            const float svfK = 2.f - 1.85f * std::clamp (res, 0.f, 1.f);
            const float svfDrive = 1.f + 4.f * std::clamp (drive, 0.f, 1.f);
            // Jupiter-style voice HPF (1-pole, pre-main-filter)
            const float hpfHz = std::clamp (p.hpfCutoffHz, 20.f, 8000.f);
            const float hpfA  = std::exp (-2.f * kPi * hpfHz / std::max (8000.f, fs));

            const int uniCount = std::clamp (p.uniVoices, 1, 7);

            // Source A: the selected synthesis engine
            auto sourceA = [&] () -> float
            {
                switch (p.synthMode)
                {
                    case 1:   // FM: three operator algorithms with feedback
                    {
                        const float feed = std::clamp (p.fmFeed, 0.f, 1.f) * 2.4f;
                        const float m2 = std::sin (2.f * kPi * v.osc[1].phase) + feed * v.fmFb;
                        const float m3 = std::sin (2.f * kPi * v.osc[2].phase) + feed * 0.5f * v.fmFb;
                        float phaseMod = m2, extra = m2 * p.level[1] * 0.25f;
                        switch (p.fmAlgo)
                        {
                            case 1:  phaseMod = m2 + p.fmIndex * 2.f * m3; extra = 0.f; break;   // 3-op stack
                            case 2:  phaseMod = (m2 + m3) * 1.4f;          extra = 0.f; break;   // parallel modulators
                            default: break;                                                      // classic 2-op
                        }
                        const float car = std::sin (2.f * kPi * Osc::wrap (v.osc[0].phase + p.fmIndex * 2.f * phaseMod));
                        v.fmFb = car;
                        v.osc[0].next (v.dt[0], p.wave[0]);
                        v.osc[1].next (std::min (v.dt[1] * std::max (0.25f, p.fmRatio), 0.45f), p.wave[1]);
                        v.osc[2].next (std::min (v.dt[2] * std::max (0.25f, p.fmRatio * 3.f), 0.45f), p.wave[2]);
                        return (car * p.level[0] + extra) * 0.6f;
                    }
                    case 2:   // Additive harmonic stack
                    {
                        const float a = readAdd (v.osc[0].phase) * p.level[0];
                        const float b = readAdd (v.osc[1].phase) * p.level[1] * 0.7f;
                        v.osc[0].next (v.dt[0], p.wave[0]);
                        v.osc[1].next (v.dt[1], p.wave[1]);
                        return (a + b) * 0.7f;
                    }
                    case 3:   // Wavefolder: sine driven through a three-stage fold
                    {
                        const float bias = std::clamp (p.foldBias, 0.f, 1.f);
                        const int   stages = std::clamp (p.foldStages, 1, 4);
                        float f = std::sin (2.f * kPi * v.osc[0].phase) * (1.f + 6.f * std::clamp (p.foldAmount, 0.f, 1.f))
                                  + bias * 1.6f;
                        for (int k = 0; k < stages; ++k) f = std::sin (f * 1.2f);
                        f -= bias * 0.9f;
                        v.osc[0].next (v.dt[0], p.wave[0]);
                        const float sub = Osc::eval (v.osc[2].phase, p.wave[2]) * p.level[2] * 0.25f;
                        v.osc[2].next (v.dt[2], p.wave[2]);
                        return (f * p.level[0] + sub) * 0.6f;
                    }
                    case 4:   // Unison stack
                    {
                        float s = Osc::eval (v.osc[0].phase, p.wave[0]);
                        for (int k = 0; k < uniCount - 1; ++k) s += Osc::eval (v.uni[k].phase, p.wave[0]);
                        const float subAmt = std::clamp (p.uniSub, 0.f, 1.f);
                        if (subAmt > 0.001f) s += Osc::eval (v.uni[6].phase, 0) * subAmt * 2.f;
                        v.osc[0].next (v.dt[0], p.wave[0]);
                        for (int k = 0; k < 7; ++k) v.uni[k].next (v.uniDt[k], p.wave[0]);
                        return s / (float) uniCount * p.level[0] * 1.1f;
                    }
                    default:
                    {
                        // Analog: pulse width pulls the square/pulse oscillators away
                        // from fixed duty, which is where the hollow PWM tone lives.
                        const float pwm  = std::clamp (p.anaPwm, 0.f, 1.f);
                        const float duty = 0.5f - 0.42f * pwm;
                        // Jupiter-style: cross mod (OSC2 -> OSC1 freq) and hard sync (OSC1 synced to OSC2)
                        const float xmod = std::clamp (p.crossMod, 0.f, 1.f);
                        const bool syncOn = p.oscSync;
                        float mix = 0.f;

                        // OSC2 (master for sync/xmod)
                        const int w2 = p.wave[1];
                        const bool pulsed2 = (w2 == Square || w2 == Pulse) && pwm > 0.001f;
                        const float osc2PrevPhase = v.osc[1].phase;
                        const float o2 = (pulsed2 ? v.osc[1].nextPulse (v.dt[1], duty)
                                                  : v.osc[1].next (v.dt[1], w2)) * p.level[1];
                        const bool osc2Wrapped = v.osc[1].phase < osc2PrevPhase;

                        // OSC1 (slave) - apply cross mod and hard sync
                        const int w1 = p.wave[0];
                        const bool pulsed1 = (w1 == Square || w1 == Pulse) && pwm > 0.001f;
                        float dt1 = v.dt[0];
                        if (xmod > 0.0001f)
                            dt1 = std::clamp (dt1 * (1.0f + xmod * o2 * 4.0f), 0.0f, 0.45f);
                        if (syncOn && osc2Wrapped)
                            v.osc[0].phase = v.osc[1].phase; // hard sync reset
                        const float o1 = (pulsed1 ? v.osc[0].nextPulse (dt1, duty)
                                                  : v.osc[0].next (dt1, w1)) * p.level[0];

                        // OSC3 (independent)
                        const int w3 = p.wave[2];
                        const bool pulsed3 = (w3 == Square || w3 == Pulse) && pwm > 0.001f;
                        const float o3 = (pulsed3 ? v.osc[2].nextPulse (v.dt[2], duty)
                                                  : v.osc[2].next (v.dt[2], w3)) * p.level[2];

                        mix = o1 + o2 + o3;
                        mix += v.rng.nextBi() * p.noise;
                        return mix * 0.4f;
                    }
                }
            };

            // Source B: the combinator's second layer
            auto sourceB = [&] () -> float
            {
                const float s = Osc::eval (v.comb[0].phase, p.wave[0]);
                v.comb[0].next (v.combDt, p.wave[0]);
                const float s2 = Osc::eval (v.comb[1].phase, p.wave[1]);
                v.comb[1].next (v.combDt * 1.005f, p.wave[1]);
                return (s + s2 * 0.4f) * 0.7f;
            };

            const float bal = std::clamp (p.combBalance, 0.f, 1.f);
            const float spread = std::clamp (p.combSpread, 0.f, 1.f);

            // ---- Audio-rate processing ----
            for (int i = 0; i < len; ++i)
            {
                const float a = sourceA();
                float mixA = a, mixB = 0.f;

                if (p.combOn)
                {
                    const float b = sourceB();
                    switch (p.combMode)
                    {
                        case 1:  mixA = a * (1.f - bal * 0.5f) * b * 2.f; break;                 // Ring
                        case 2:                                                                            // Fold
                        {
                            float f = a + b * bal * 1.5f;
                            for (int k = 0; k < 2; ++k) f = std::sin (f * 1.6f);
                            mixA = f;
                            break;
                        }
                        case 3:  mixA = a * (1.f - bal * 0.5f); mixB = b * bal; break;           // Split
                        default: mixA = a * (1.f - bal) + b * bal; break;                        // Layer
                    }
                }

                v.fenvVal = v.fenv.tick (fcoef, v.fAtk);
                v.aenvVal = v.aenv.tick (acoef, v.aAtk);

                // Output coupling capacitor: the ladder leaves a small DC offset
                // that a real stage never lets through to the next circuit.
                auto runVoiceFilter = [&] (float x, float& s1v, float& s2v, Ladder& ladder) -> float
                {
                    if (p.filterType <= 0)
                        return ladder.process (x);
                    const float xd = std::tanh (x * svfDrive);
                    const float a1 = 1.f / (1.f + svfG * (svfG + svfK));
                    const float bp = a1 * (s1v + svfG * (xd - s2v));
                    const float lp = s2v + svfG * bp;
                    const float hp = xd - svfK * bp - lp;
                    s1v = 2.f * bp - s1v;
                    s2v = 2.f * lp - s2v;
                    switch (p.filterType)
                    {
                        case 2:  return bp;
                        case 3:  return hp;
                        default: return lp; // 1 = LP12
                    }
                };

                // Jupiter-style voice HPF before main filter
                {
                    const float hpfIn = mixA;
                    v.hpfY = hpfA * (v.hpfY + hpfIn - v.hpfX);
                    v.hpfX = hpfIn;
                    mixA = v.hpfY;
                }
                float yAf = runVoiceFilter (mixA, v.svf1, v.svf2, v.lad);
                {
                    const float hp = yAf - v.dcX + 0.99935f * v.dcY;
                    v.dcX = yAf;
                    v.dcY = hp;
                    yAf = hp;
                }
                // Exponential VCA: dB-linear in the envelope, finite off
                // isolation, and a little control-voltage feedthrough.
                yAf = v.vca.apply (yAf, v.aenvVal, -94.f);

                const float amp = v.vel * ampModMul * psu.gainScale();
                const float yA  = yAf * amp;

                if (p.combOn && p.combMode == 3)
                {
                    // HPF split path: apply with a copy of current HPF state (do not double-advance voice state)
                    {
                        const float hpfIn = mixB;
                        const float bY2 = hpfA * (v.hpfY + hpfIn - v.hpfX);
                        mixB = bY2;
                    }
                    float yBf = runVoiceFilter (mixB, v.svf1B, v.svf2B, v.ladB);
                    {
                        const float hp = yBf - v.dcX2 + 0.99935f * v.dcY2;
                        v.dcX2 = yBf;
                        v.dcY2 = hp;
                        yBf = hp;
                    }
                    const float yB = yBf * amp * spread;
                    L[pos + i] += yA * pL + yB * pR;
                    R[pos + i] += yA * pR + yB * pL;
                }
                else
                {
                    L[pos + i] += yA * pL;
                    R[pos + i] += yA * pR;
                }
            }
            if (v.aenv.idle()) { v.active = false; }
        }
    }

    //==========================================================================
    // Arpeggiator
    //==========================================================================
    static float arpStepBeats (int rate)
    {
        // 1/2, 1/4, 1/8, 1/8T, 1/16, 1/16T, 1/32, 1/4T
        static const float beats[] = { 2.f, 1.f, 0.5f, 1.f / 3.f, 0.25f, 1.f / 6.f, 0.125f, 2.f / 3.f };
        return beats[(size_t) std::clamp (rate, 0, 7)];
    }

    void arpHold (int note, float vel)
    {
        // Latch: a note struck after every key is up begins a new phrase.
        if (arpKeysDown == 0) { arpHeldCount = 0; arpStep = 0; }
        arpKeysDown = std::min (16, arpKeysDown + 1);
        for (int i = 0; i < arpHeldCount; ++i)
            if (arpHeld[(size_t) i] == note) return;
        if (arpHeldCount < 16)
        {
            arpHeld[(size_t) arpHeldCount] = note;
            arpVel[(size_t) arpHeldCount]  = vel;
            ++arpHeldCount;
        }
    }

    void arpRelease (int note)
    {
        arpKeysDown = std::max (0, arpKeysDown - 1);
        if (params.arpLatch) return;
        for (int i = 0; i < arpHeldCount; ++i)
            if (arpHeld[(size_t) i] == note)
            {
                for (int j = i; j < arpHeldCount - 1; ++j)
                {
                    arpHeld[(size_t) j] = arpHeld[(size_t) j + 1];
                    arpVel[(size_t) j]  = arpVel[(size_t) j + 1];
                }
                --arpHeldCount;
                break;
            }
        releaseArpNotes();
    }

    void releaseArpNotes()
    {
        for (int i = 0; i < arpActiveCount; ++i) releaseVoice (arpActive[(size_t) i]);
        arpActiveCount = 0;
    }

    void advanceArp (int len)
    {
        const Params& p = params;
        if (! p.arpOn) return;
        if (arpHeldCount == 0) { releaseArpNotes(); return; }

        arpClock -= (double) len;
        int guard = 0;
        while (arpClock <= 0.0 && guard++ < 64)
        {
            const double base = (double) fs * 60.0 / (double) std::max (20.f, p.arpBpm) * (double) arpStepBeats (p.arpRate);
            const double swing = (arpStep & 1) ? (1.0 + 0.4 * (double) p.arpSwing) : (1.0 - 0.25 * (double) p.arpSwing);
            const double stepSamples = std::max (16.0, base * swing);
            arpClock += stepSamples;
            triggerArpStep (stepSamples);
        }

        arpGateLeft -= (double) len;
        if (arpGateLeft <= 0.0) releaseArpNotes();
    }

    void triggerArpStep (double stepSamples)
    {
        const Params& p = params;
        releaseArpNotes();

        if (arpRng.next01() > std::clamp (p.arpProb, 0.f, 1.f))
        {
            arpStep = (arpStep + 1) % 64;
            return;
        }

        int list[16]; int n = 0;
        for (int i = 0; i < arpHeldCount && n < 16; ++i) list[n++] = arpHeld[(size_t) i];
        if (p.arpMode != 4) std::sort (list, list + n);          // As Played keeps entry order

        const int octaves = std::clamp (p.arpOctaves, 1, 4);
        const int total   = std::max (1, n * octaves);
        const int limit   = std::clamp (p.arpSteps, 1, 16) < total ? std::clamp (p.arpSteps, 1, 16) : total;
        const float accent = ((arpStep % 4) == 0) ? (1.f + std::clamp (p.arpAccent, 0.f, 1.f) * 0.6f) : 1.f;

        if (p.arpMode == 5)                                      // Chord: whole held set at once
        {
            for (int i = 0; i < n && arpActiveCount < 16; ++i)
            {
                const int note = std::clamp (list[i], 0, 127);
                startVoice (note, std::clamp (arpVel[(size_t) i], 0.05f, 1.f) * accent);
                arpActive[(size_t) arpActiveCount++] = note;
            }
        }
        else
        {
            int pos = arpStep % limit;
            switch (p.arpMode)
            {
                case 1: pos = limit - 1 - pos; break;                    // Down
                case 2:                                                  // Up-Down
                {
                    const int period = std::max (1, 2 * limit - 2);
                    int k = arpStep % period;
                    if (k >= limit) k = period - k;
                    pos = k;
                    break;
                }
                case 3: pos = (int) (arpRng.next01() * (float) total) % total; break;   // Random
                default: break;                                          // Up / As Played
            }
            const int noteIdx = pos % n;
            const int octave  = pos / n;
            const int note    = std::clamp (list[noteIdx] + 12 * octave, 0, 127);
            startVoice (note, 0.8f * accent);
            arpActive[(size_t) arpActiveCount++] = note;
        }

        arpGateLeft = std::max (16.0, stepSamples * (double) std::clamp (p.arpGate, 0.05f, 1.f));
        arpStep = (arpStep + 1) % 64;
    }

    //==========================================================================
    // Additive oscillator table (one cycle, 1024 points, linear interpolation)
    //==========================================================================
    static constexpr int kAddSize = 1024;

    void rebuildAdditive (int count, float tilt, float odd, float stretch)
    {
        addCount = std::clamp (count, 1, 16);
        addTilt  = std::clamp (tilt, 0.f, 1.f);
        addOdd   = std::clamp (odd, 0.f, 1.f);
        addStretch = std::clamp (stretch, 0.f, 1.f);
        const float slope = 1.f + 3.f * addTilt;
        float norm = 0.f;
        std::array<float, kAddSize> partial {};
        for (int h = 1; h <= addCount; ++h)
        {
            const float evenGain = (h % 2 == 0) ? (1.f - 0.95f * addOdd) : 1.f;
            // Stiff-string inharmonicity: partials stretch with the square of their order.
            const float ratio = (float) h * std::sqrt (1.f + addStretch * 0.02f * (float) (h * h));
            const float w = evenGain / std::pow ((float) h, slope);
            norm += w;
            for (int i = 0; i < kAddSize; ++i)
                partial[(size_t) i] += w * std::sin (2.f * kPi * ratio * (float) i / (float) kAddSize);
        }
        const float inv = norm > 0.f ? 1.f / norm : 1.f;
        for (int i = 0; i < kAddSize; ++i) addTable[(size_t) i] = partial[(size_t) i] * inv;
    }

    float readAdd (float phase) const
    {
        const float x = Osc::wrap (phase) * (float) kAddSize;
        const int i = (int) x;
        const float f = x - (float) i;
        const size_t a = (size_t) (i & (kAddSize - 1));
        const size_t b = (a + 1u) & (size_t) (kAddSize - 1);
        return addTable[a] * (1.f - f) + addTable[b] * f;
    }

    float fs = 44100.f;
    Params params;
    EnvCoefs fcoef, acoef;
    std::array<Voice, kNumVoices> voices;
    std::vector<int> monoStack;
    int lastNote = 60;
    uint64_t counter = 0; uint32_t seedGen = 12345u; bool sustainDown = false;

    // XY macro destination offsets, resolved in setParams()
    float xyCut = 1.f, xyDet = 0.f, xyDrive = 0.f, xyPan = 0.f, xyLfoMul = 1.f, xyRevAdd = 0.f;

    // Mod-matrix global FX offsets (computed per control block)
    float modFxFilterCut = 0.f, modFxPhaserDepth = 0.f, modFxDelayMix = 0.f;
    float macroSm[8] = {0.5f,0.5f,0.5f,0.5f,0.5f,0.5f,0.5f,0.5f};

    std::array<float, kAddSize> addTable {};
    int addCount = -1; float addTilt = -1.f; float addOdd = -1.f; float addStretch = -1.f;

    // Arpeggiator state
    std::array<int, 16> arpHeld {};   std::array<float, 16> arpVel {};  int arpHeldCount = 0;
    std::array<int, 16> arpActive {}; int arpActiveCount = 0;
    int arpStep = 0, arpKeysDown = 0;
    double arpClock = 0.0, arpGateLeft = 0.0;
    Rng arpRng { 0xB5297A4Du };

    Lfo lfo1, lfo2;
    FxFilter filterFx;
    FxSaturation saturation;
    FxPhaser phaser;
    FxFlanger flanger;
    FxChorus chorus;
    FxDelay delay;
    FxReverb reverb;
    analog::PowerSupply psu;
    analog::OutputStage outL, outR;
    float psuRail = 1.f;
    OnePole busSmoothL, busSmoothR;
};
} // namespace ms
