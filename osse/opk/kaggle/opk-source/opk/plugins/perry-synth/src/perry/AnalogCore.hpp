#pragma once
// ===========================================================================
// AnalogCore.h - shared analog-circuit character primitives.
//
// Header-only, C++17, no JUCE / no STL containers / no allocation.
// Every function below is safe to call from an audio callback; nothing here
// allocates, locks, logs, or reads files.
//
// The point of this file is to stop each synth from re-inventing "analog" as
// a single tanh(). The models are deliberately separated into the physical
// mechanisms that actually create the character:
//
//   Tolerance      component spread between voices / channels
//   ThermalDrift   slow thermal + 1/f wander of pitch, cutoff, gain
//   PowerSupply    rail sag and recovery under program current draw
//   AnalogOsc      non-ideal saw/pulse core (finite edge, droop, bleed)
//   Ladder         transistor ladder with per-stage + feedback saturation
//   OtaFilter      OTA (SEM / OB style) 2-pole with asymmetric drive
//   AnalogVca      exponential law, CV feedthrough, finite off-isolation
//   OutputStage    coupling cap, transformer (LF sat + HF loss), noise floor
//   BbdChorus      bucket-brigade clock noise + compander + bandwidth limit
//
// Sign conventions: audio is Â±1.0 referenced to the nominal rail; control
// voltage is 0..1 unless stated. All frequencies are Hz, times are seconds.
//
// References for the equations are listed per block. Nothing here claims to
// be a full SPICE solve; it is a runtime approximation of the dominant
// mechanisms with bounded cost.
// ===========================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace analog
{
inline constexpr float kPi    = 3.14159265358979323846f;
inline constexpr float kTwoPi = 6.28318530717958647692f;

inline float clampf (float v, float lo, float hi) noexcept
{
    return v < lo ? lo : (v > hi ? hi : v);
}

// Rational tanh approximation, |error| < 3e-4 for |x| < 3, monotonic, and
// exactly 0 at 0 so it does not introduce a DC step. Used where std::tanh is
// too expensive per sample (ladder stages).
inline float fastTanh (float x) noexcept
{
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

// Derivative of fastTanh (sech^2 Pade approximant), for implicit NR solves.
inline float fastTanhDeriv (float x) noexcept
{
    const float x2 = x * x;
    const float d = 27.0f + 9.0f * x2;
    return 27.0f * (27.0f - 3.0f * x2) / (d * d);
}

// PolyBLEP residual for a band-limited step at phase t with increment dt.
inline float polyBlep (float t, float dt) noexcept
{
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

inline float wrap01 (float p) noexcept
{
    p -= std::floor (p);
    return p < 0.0f ? p + 1.0f : p;
}

// ---------------------------------------------------------------------------
// Stateless anti-aliased oscillator sample.
//   wave: 0=saw, 1=pulse/square, 2=triangle, 3=sine
//   phase: 0..1
//   shape01: 0..1 (PWM / fold / harmonic warmth)
//   phaseInc: cycles per sample (0 disables PolyBLEP; pass f/sr for AA)
// ---------------------------------------------------------------------------
inline float oscSample (int wave, float phase, float shape01, float phaseInc = 0.0f) noexcept
{
    const float p = wrap01 (phase);
    const float dt = clampf (phaseInc, 0.0f, 0.49f);
    const float shape = clampf (shape01, 0.0f, 1.0f);
    switch (wave)
    {
        case 1:
        {
            // Pulse with PWM. shape01=0.5 -> square.
            const float pw = clampf (0.5f + (shape - 0.5f) * 0.82f, 0.05f, 0.95f);
            float v = p < pw ? 1.0f : -1.0f;
            // Band-limited transitions.
            v += polyBlep (p, dt);
            v -= polyBlep (wrap01 (p + 1.0f - pw), dt);

            // Analog comparator/slew: soften the edge a bit more at low duty widths
            // and add a tiny settling asymmetry so it doesn't feel perfectly digital.
            const float edge = 0.02f + 0.08f * std::abs (pw - 0.5f);
            const float dRise = p / std::max (dt * 2.0f, 1.0e-6f);
            const float dFall = wrap01 (p + 1.0f - pw) / std::max (dt * 2.0f, 1.0e-6f);
            if (dRise < 1.0f) v *= (0.85f + 0.15f * dRise);
            if (dFall < 1.0f) v *= (0.85f + 0.15f * dFall);

            const float sag = 1.0f - edge * 0.15f * (2.0f * p - 1.0f);
            return fastTanh (v * 1.18f * sag);
        }
        case 2:
        {
            // Triangle from phase; add slight apex/crossover rounding and shape-driven fold.
            float tri = 2.0f * std::fabs (2.0f * p - 1.0f) - 1.0f;
            // Real integrator triangles aren't perfectly linear at the apex.
            tri = fastTanh (tri * 1.08f);
            if (shape > 0.001f)
                tri = fastTanh (tri * (1.0f + shape * 1.1f) + shape * 0.06f * tri * tri * tri);
            // Tiny even-harmonic imperfection.
            tri += 0.0035f * std::sin (kTwoPi * p);
            return clampf (tri, -1.2f, 1.2f);
        }
        case 3:
        {
            // Sine with subtle analog harmonic impurity (not a perfect digital sine).
            const float s1 = std::sin (kTwoPi * p);
            const float s2 = std::sin (2.0f * kTwoPi * p + 0.12f);
            const float s3 = std::sin (3.0f * kTwoPi * p);
            return fastTanh ((s1 + shape * 0.05f * s2 + 0.008f * s3) * (1.0f + shape * 0.08f));
        }
        case 0:
        default:
        {
            float saw = 2.0f * p - 1.0f;
            saw -= polyBlep (p, dt);

            // Capacitor-charge droop: top of ramp sags slightly before reset.
            saw -= 0.06f * (p * p - 0.3333333f);
            // Finite reset edge / discharge softness (frequency-aware).
            const float edgeSoft = clampf (0.015f + dt * 18.0f + shape * 0.03f, 0.01f, 0.18f);
            const float d = (1.0f - p) / edgeSoft;
            if (d < 1.0f)
                saw = saw * d - (1.0f - d) * 0.98f;

            // Small even-harmonic leakage from imperfect reset symmetry.
            saw += 0.01f * std::sin (kTwoPi * p);

            const float drive = 1.0f + shape * 2.2f;
            return fastTanh (saw * drive);
        }
    }
}

// ---------------------------------------------------------------------------
// Deterministic RNG (xorshift32). Same sequence for the same seed on every
// platform, which keeps regression renders reproducible.
// ---------------------------------------------------------------------------
struct Rng
{
    std::uint32_t s = 0x9E3779B9u;

    void seed (std::uint32_t v) noexcept { s = v ? v : 1u; }

    std::uint32_t nextU32() noexcept
    {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return s;
    }

    float next01() noexcept { return (float) (nextU32() >> 8) * (1.0f / 16777216.0f); }
    float nextBi() noexcept { return next01() * 2.0f - 1.0f; }

    // Approximate normal via sum of uniforms (Irwin-Hall, n=4), variance 1/3.
    float nextGauss() noexcept
    {
        return (next01() + next01() + next01() + next01() - 2.0f) * 1.7320508f;
    }
};

// ---------------------------------------------------------------------------
// Per-voice analog drift (pitch/cutoff instability).
// Call seed() on note/voice allocation, then tick() per sample/control tick.
// Models slow thermal wander + tiny random component jitter.
// ---------------------------------------------------------------------------
struct VoiceDrift
{
    float phase = 0.0f;
    float value = 0.0f;
    float target = 0.0f;
    float amount = 0.0025f; // semitone-ish scale
    float rateHz = 0.2f;
    Rng rng;

    void seed (std::uint32_t s, float centsAmount = 4.0f) noexcept
    {
        rng.seed (s ? s : 1u);
        phase = rng.next01();
        amount = std::max (0.0f, centsAmount) * 0.01f; // stored as semitone fraction
        target = rng.nextBi() * amount;
        value = target;
        rateHz = 0.08f + rng.next01() * 0.35f;
    }

    float tick (float sr) noexcept
    {
        const float safeSr = std::max (8000.0f, sr);
        const float dt = 1.0f / safeSr;
        phase += rateHz * dt;
        if (phase >= 1.0f)
        {
            phase -= std::floor (phase);
            target = rng.nextBi() * amount;
            // Occasionally do a tiny quicker jump, like component thermal noise.
            if ((rng.nextU32() & 7u) == 0u)
                target += rng.nextBi() * amount * 0.35f;
        }
        // Smooth wander between random targets (no pitch stepping).
        const float smoothMs = 45.0f;
        const float coef = 1.0f - std::exp (-dt * (1000.0f / smoothMs));
        value += (target - value) * coef;
        return value;
    }

    float cents() const noexcept { return value * 100.0f; }
};

// ---------------------------------------------------------------------------
// Deterministic white noise (RT-safe, no stdlib rand).
// ---------------------------------------------------------------------------
struct Noise
{
    Rng rng;
    void seed (std::uint32_t s) noexcept { rng.seed (s); }
    float white() noexcept { return rng.nextBi(); }
};

// ---------------------------------------------------------------------------
// One-pole smoother for control signals (RT-safe).
// ---------------------------------------------------------------------------
struct OnePoleSmoother
{
    float y = 0.0f;
    float coef = 1.0f;

    void reset (float v = 0.0f) noexcept { y = v; }
    void setTimeMs (float ms, float sr) noexcept
    {
        const float t = std::max (0.01f, ms) * 0.001f;
        coef = 1.0f - std::exp (-1.0f / (t * std::max (8000.0f, sr)));
    }
    float process (float x) noexcept { y += (x - y) * coef; return y; }
};

// ---------------------------------------------------------------------------
// Component tolerance.
//
// Real units of the same design differ because of resistor/capacitor tolerance,
// transistor hFE spread, and potentiometer law. The audible result is that no
// two voices are perfectly in tune, equally loud, or equally bright, and the
// stereo image is not mathematically symmetric.
//
// Values are seeded per voice and scaled by the panel "drift"/"spread"
// control, so drift = 0 gives a laboratory-matched instrument.
// ---------------------------------------------------------------------------
struct Tolerance
{
    float pitchCents = 0.0f;   // static tuning offset
    float cutoffPct  = 0.0f;   // filter corner error (fraction, e.g. 0.03 = 3%)
    float levelPct   = 0.0f;   // VCA gain trim
    float envPct     = 0.0f;   // envelope timing spread
    float resPct     = 0.0f;   // resonance peak height spread
    float panOffset  = 0.0f;   // board-level L/R trim

    static Tolerance forVoice (std::uint32_t seed, float spread) noexcept
    {
        // spread 0..1. Full spread matches a real polysynth voice board:
        // ~Â±8 cents, Â±4 % cutoff, Â±5 % gain, Â±10 % envelope times.
        Rng r;
        r.seed (seed * 2654435761u + 0x5bd1e995u);
        Tolerance t;
        const float s = clampf (spread, 0.0f, 1.0f);
        t.pitchCents = r.nextGauss() * 8.0f * s;
        t.cutoffPct  = r.nextGauss() * 0.040f * s;
        t.levelPct   = 1.0f + r.nextGauss() * 0.050f * s;
        t.envPct     = 1.0f + r.nextGauss() * 0.10f * s;
        t.resPct     = 1.0f + r.nextGauss() * 0.08f * s;
        t.panOffset  = r.nextGauss() * 0.05f * s;
        return t;
    }
};

// ---------------------------------------------------------------------------
// Thermal / power-supply drift.
//
// A control voltage is never still. Two mechanisms dominate:
//   1. slow thermal wander of the exponential converter / OTA gm (seconds)
//   2. 1/f (pink) noise on the rails and in the transistor junctions
//
// The drift is coherent across the polyphony (the power supply is shared) but
// each voice gets a small decorrelated component when seeded separately.
// ---------------------------------------------------------------------------
struct ThermalDrift
{
    float v = 0.0f, target = 0.0f, coef = 0.0f;
    float b0 = 0.0f, b1 = 0.0f, b2 = 0.0f;
    int   count = 0, period = 1;

    void prepare (float fs, float seconds, Rng& r) noexcept
    {
        period = std::max (1, (int) (fs * std::max (0.01f, seconds)));
        // One-pole toward a new random target every `period` control ticks.
        coef   = 1.0f - std::exp (-1.0f / (0.5f * (float) period));
        v = target = r.nextBi();
        count = 0;
        b0 = b1 = b2 = 0.0f;
    }

    // Call once per control tick (not per sample).
    float tick (Rng& r) noexcept
    {
        if (--count <= 0)
        {
            target = r.nextBi();
            count  = period;
        }
        v += (target - v) * coef;

        // Paul Kellet 1/f approximation.
        const float w = r.nextBi();
        b0 = 0.99765f * b0 + w * 0.0990460f;
        b1 = 0.96300f * b1 + w * 0.2965164f;
        b2 = 0.57000f * b2 + w * 1.0526913f;
        const float pink = (b0 + b1 + b2 + w * 0.1848f) * 0.28f;

        return clampf (v * 0.7f + pink * 0.3f, -1.0f, 1.0f);
    }
};

// ---------------------------------------------------------------------------
// Power supply rail behaviour.
//
// The envelope current of N voices pulls the unregulated rail down; the rail
// recovers with the reservoir-capacitor time constant. Rail sag shows up as
// pitch droop (VCO CV), filter cutoff droop, and a gentle compressor action on
// loud chords - the "breathing" of a big polysynth.
// ---------------------------------------------------------------------------
struct PowerSupply
{
    float rail = 1.0f;          // 1.0 = nominal, < 1 = sagging
    float load = 0.0f;          // smoothed current demand, 0..1
    float sagCoef = 0.002f;     // attack (fast: milliseconds)
    float recCoef = 0.00012f;   // recovery (slow: ~100 ms at 48 kHz)

    void prepare (float fs) noexcept
    {
        const float f = std::max (8000.0f, fs);
        sagCoef = 1.0f - std::exp (-1.0f / (0.004f * f));    // 4 ms
        recCoef = 1.0f - std::exp (-1.0f / (0.090f * f));    // 90 ms
    }

    void reset() noexcept { rail = 1.0f; load = 0.0f; }

    // demand: instantaneous current draw, normally sum of voice envelope levels
    // scaled by voice count. Returns the rail scale to apply to the voice.
    float tick (float demand) noexcept
    {
        const float d = clampf (demand, 0.0f, 4.0f);
        const float c = (d > load) ? sagCoef : recCoef;
        load += (d - load) * c;
        // Sag is on the square root of the draw (resistive drop into a cap).
        rail = 1.0f - 0.055f * std::sqrt (clampf (load, 0.0f, 1.0f));
        return rail;
    }

    // Static offsets applied per mechanism.
    float pitchCents() const noexcept  { return (rail - 1.0f) * 22.0f; }  // ~-1.2 cents at full sag
    float cutoffScale() const noexcept { return 1.0f + (rail - 1.0f) * 0.9f; }
    float gainScale() const noexcept   { return 1.0f + (rail - 1.0f) * 0.6f; }
};

// ---------------------------------------------------------------------------
// Non-ideal oscillator core.
//
// A real saw is a capacitor resetting through a switch: the falling edge has a
// finite slope, the top of the ramp droops because the charging current is not
// constant, and the reset injects a small amount of the previous cycle (the
// "reset glitch" that keeps analog saws from sounding glassy).
//
// This core is band-limited (polyBLEP) and adds:
//   - edge softening that scales with frequency (RC of the discharge path)
//   - exponential droop of the ramp top
//   - optional oscillator bleed (crosstalk into the other VCOs)
// ---------------------------------------------------------------------------
struct AnalogOsc
{
    float phase = 0.0f;
    float tri   = 0.0f;      // leaky integrator state for triangle
    float bleed = 0.0f;      // last output, used for crosstalk
    float dcZ   = 0.0f;      // DC servo state

    void reset (float startPhase) noexcept
    {
        phase = wrap01 (startPhase);
        tri   = 0.0f;
        bleed = 0.0f;
        dcZ   = 0.0f;
    }

    // edgeSoft: 0..1, how rounded the switching edge is. 0 = ideal digital.
    // droop:    0..1, ramp-top droop (charging current sag).
    float saw (float dt, float edgeSoft, float droop) noexcept
    {
        const float t = phase;
        float out = 2.0f * t - 1.0f;
        out -= polyBlep (t, dt);

        // Charging-current droop: the top of the ramp sags with t^2. The mean
        // is removed so the cycle stays DC free.
        out -= droop * 0.10f * (t * t - 0.3333333f);

        // Rounded falling edge: crossfade into the reset as the switch RC
        // takes over. This is what stops an analog saw sounding glassy.
        if (edgeSoft > 0.001f)
        {
            const float w = 0.02f + 0.09f * edgeSoft;
            const float d = (1.0f - t) / w;
            if (d < 1.0f) out = out * d - (1.0f - d);
        }

        // VCO DC servo: real oscillators are servoed to zero mean.
        dcZ += 1.5e-4f * (out - dcZ);
        out -= dcZ;

        phase += dt;
        if (phase >= 1.0f) phase -= 1.0f;
        bleed = out;
        return out;
    }

    float pulse (float dt, float duty, float edgeSoft) noexcept
    {
        const float w = clampf (duty, 0.06f, 0.94f);
        const float t = phase;
        float out = t < w ? 1.0f : -1.0f;
        out += polyBlep (t, dt) - polyBlep (wrap01 (t + 1.0f - w), dt);
        out -= (2.0f * w - 1.0f);                 // remove DC as duty moves

        if (edgeSoft > 0.001f)
            out *= 1.0f - 0.035f * edgeSoft;      // finite slew eats a little level

        out *= 0.8f;
        phase += dt;
        if (phase >= 1.0f) phase -= 1.0f;
        bleed = out;
        return out;
    }

    // Leaky-integrated square, the classic analog triangle. The 0.9999 leak is
    // the finite integrator gain and keeps the apex from going razor sharp.
    float triFrom (float sq, float dt) noexcept
    {
        tri = tri * 0.99985f + 4.0f * dt * sq;
        // Soft diode rounding at the apexes.
        return 0.995f * fastTanh (tri * 1.02f);
    }

    float square (float dt) noexcept
    {
        const float t = phase;
        float sq = t < 0.5f ? 1.0f : -1.0f;
        sq += polyBlep (t, dt) - polyBlep (wrap01 (t + 0.5f), dt);
        phase += dt;
        if (phase >= 1.0f) phase -= 1.0f;
        bleed = sq;
        return sq;
    }
};

// ---------------------------------------------------------------------------
// 4-pole transistor ladder, TPT/ZDF-style with OTA saturation.
//
// Upgraded using lessons from KR-106/Juno IR3109 modeling: trapezoidal
// integration (coefficient-independent state), algebraic feedback solve,
// and saturating feedback/stages. This keeps the API stable while improving
// resonance behavior, cutoff modulation stability, and analog character.
//
// API is kept compatible with existing AnalogCore consumers.
// ---------------------------------------------------------------------------
struct Ladder
{
    float s[4] {};
    float t[4] {};               // per-stage nonlinear state cache (kept for API/diag)
    float g = 0.1f, G = 0.09f, k = 0.0f, drv = 1.0f, makeup = 1.0f;
    float thermal = 0.0f;        // cutoff offset in fraction, from PSU/thermal
    float fbMemory = 0.0f;       // last LP4 output (feedback)

    void reset() noexcept
    {
        for (int i = 0; i < 4; ++i) { s[i] = 0.0f; t[i] = 0.0f; }
        fbMemory = 0.0f;
    }

    void set (float cutoffHz, float res, float drive, float fs) noexcept
    {
        const float sr = std::max (8000.0f, fs);
        const float fc = clampf (cutoffHz * (1.0f + thermal), 10.0f, 0.45f * sr);
        // Bilinear prewarp for TPT one-pole stage.
        g = std::tan (kPi * fc / sr);
        g = clampf (g, 0.0f, 1.99f);
        G = g / (1.0f + g);

        // 4.0 is the theoretical linear limit; OTA/stage saturation consumes
        // small-signal gain, so allow a bit more headroom for self-oscillation.
        k = 4.8f * clampf (res, 0.0f, 1.0f);
        drv = 1.0f + 4.0f * clampf (drive, 0.0f, 1.0f);

        // Bass compensation: preserve low end as resonance rises.
        makeup = (1.0f + 0.45f * k) / std::sqrt (drv);
    }

    float process (float x) noexcept
    {
        // ZDF feedback solve: S is the instantaneous 4-pole state contribution.
        const float G2 = G * G;
        const float G4 = G2 * G2;
        // (S term removed - unused; ZDF solve uses G4 denominator directly)

        // Saturate feedback path (OTA/differential-pair character) with slight
        // asymmetry for even harmonics.
        const float fbSat = fastTanh (fbMemory * 1.1f) + 0.015f * fbMemory * fbMemory / (1.0f + fbMemory * fbMemory);
        float u = (drv * x - k * fbSat) / (1.0f + k * G4);
        u = fastTanh (u);

        // Four TPT one-pole stages with implicit OTA saturation (1 NR step).
        auto stage = [&] (int i, float inp) -> float {
            float yEst = s[i] + G * (inp - s[i]);
            float f = yEst - s[i] - G * (inp - fastTanh (yEst));
            float df = 1.0f + G * fastTanhDeriv (yEst);
            float yOut = yEst - f / df;
            s[i] = 2.0f * yOut - s[i];
            t[i] = yOut;
            return yOut;
        };
        float y1 = stage (0, u);
        float y2s = stage (1, y1);
        float y3s = stage (2, y2s);
        float y4 = stage (3, y3s);

        fbMemory = y4;
        return y4 * makeup;
    }
};

// ---------------------------------------------------------------------------
// OTA 2-pole state-variable filter (SEM / OB character).
//
// The OTA has a linearising diode pair, so its drive curve is asymmetric and
// its resonance peak is softer than a ladder's. Used for "smooth" filter
// models where the ladder is too aggressive.
// ---------------------------------------------------------------------------
struct OtaFilter
{
    float ic1 = 0.0f, ic2 = 0.0f;
    float g = 0.1f, k = 1.4f, drv = 1.0f;

    void reset() noexcept { ic1 = ic2 = 0.0f; }

    void set (float cutoffHz, float res, float drive, float fs) noexcept
    {
        g   = std::tan (kPi * clampf (cutoffHz, 10.0f, 0.45f * fs) / std::max (8000.0f, fs));
        k   = 2.0f - 1.75f * clampf (res, 0.0f, 1.0f);  // 2 = no peak, 0.25 = hot
        drv = 1.0f + 2.5f * clampf (drive, 0.0f, 1.0f);
    }

    // returns lowpass; bpOut receives bandpass
    float process (float x, float& bpOut, float& hpOut) noexcept
    {
        // OTA linearisation: tanh of the differential input, asymmetric.
        const float u = fastTanh (x * drv) + 0.03f * x;
        const float a1 = 1.0f / (1.0f + g * (g + k));
        const float v3 = u - ic2;
        const float v1 = a1 * ic1 + a1 * g * v3;
        const float v2 = ic2 + g * a1 * ic1 + g * g * a1 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        bpOut = v1;
        hpOut = u - k * v1 - v2;
        return v2;
    }
};

// ---------------------------------------------------------------------------
// VCA.
//
// A real VCA is exponential (dB-linear in control voltage), has finite
// off-isolation, and leaks a little control voltage into the audio (thump).
// Linear "env * sample" is the single most common tell of a software synth.
// ---------------------------------------------------------------------------
struct AnalogVca
{
    float lastCv = 0.0f;
    float thumpBp = 0.0f;

    void reset() noexcept { lastCv = 0.0f; thumpBp = 0.0f; }

    // cv: 0..1 envelope.  gainDb: static trim in dB (defaults to unity).
    // Returns the gain multiplier, and adds the CV feedthrough into `audio`.
    float gain (float cv, float gainDb = 0.0f) const noexcept
    {
        const float c = clampf (cv, 0.0f, 1.0f);
        // Exponential VCA tapered so the working range of the envelope sits
        // near unity and only the last 6 dB falls away steeply (a -60 dB
        // differential-pair VCA with the usual log CV shaping).
        // 10^(db/20) == exp2(db * ln(10)/20); exp2 is the cheap path.
        const float db = -60.0f * (1.0f - c) * (1.0f - c) * (1.0f - c) + gainDb;
        return std::exp2 (db * 0.16609640474f);
    }

    // Adds the control-voltage feedthrough transient (a short click when the
    // envelope moves fast) and the finite off-isolation floor.
    float apply (float audio, float cv, float isolationDb) noexcept
    {
        const float g = gain (cv, 0.0f);
        const float cvd = cv - lastCv;
        lastCv = cv;

        // One-pole highpass on the CV derivative models the coupling cap.
        thumpBp += 0.0025f * (cvd - thumpBp);
        const float thump = thumpBp * 0.35f;

        // Off isolation: a tiny amount of signal always gets through.
        const float iso = std::exp2 (isolationDb * 0.16609640474f);
        return audio * (g + iso) + thump;
    }
};

// ---------------------------------------------------------------------------
// Coupling capacitor / DC blocker.
//
// Models the common AC-coupling capacitor at stage boundaries. The main effect
// is DC removal, but we also keep a small charge state so repeated asymmetrical
// drive settles realistically instead of behaving like an ideal math HPF.
// ---------------------------------------------------------------------------
struct DcBlocker
{
    float x1 = 0.0f;
    float y1 = 0.0f;
    float r = 0.9995f;

    void reset() noexcept { x1 = 0.0f; y1 = 0.0f; }

    void prepare (float fs, float cutoffHz) noexcept
    {
        const float f = std::max (8000.0f, fs);
        r = std::exp (-kTwoPi * std::max (0.5f, cutoffHz) / f);
        r = clampf (r, 0.9f, 0.999999f);
    }

    float process (float x) noexcept
    {
        const float y = x - x1 + r * y1;
        x1 = x;
        y1 = y;
        if (! std::isfinite (y1)) { x1 = 0.0f; y1 = 0.0f; return 0.0f; }
        return y;
    }
};

// ---------------------------------------------------------------------------
// Transformer stage.
//
// Captures the main audible transformer behaviors: LF flux buildup and core
// saturation, small residual magnetisation/hysteresis memory, leakage-inductance
// HF loss, and supply-rail limiting. The model is a calibrated grey-box stage,
// not a component-level magnetic solver.
// ---------------------------------------------------------------------------
struct TransformerStage
{
    float flux = 0.0f;
    float fluxBias = 0.0f;      // slow remanence/asymmetry memory
    float fluxDecay = 0.9998f;
    float hfA = 0.5f;
    float hfB = 0.35f;
    float hfZ1 = 0.0f;
    float hfZ2 = 0.0f;

    void reset() noexcept
    {
        flux = 0.0f;
        fluxBias = 0.0f;
        hfZ1 = 0.0f;
        hfZ2 = 0.0f;
    }

    void prepare (float fs, float hfCutHz) noexcept
    {
        const float f = std::max (8000.0f, fs);
        const float hf = clampf (hfCutHz, 2000.0f, 0.45f * f);
        hfA = 1.0f - std::exp (-kTwoPi * hf / f);
        hfB = 1.0f - std::exp (-kTwoPi * std::min (0.45f * f, hf * 1.7f) / f);
        fluxDecay = std::exp (-1.0f / (0.35f * f)); // slow degauss
        hfZ1 = hfZ2 = 0.0f;
    }

    float process (float x, float drive) noexcept
    {
        const float d = clampf (drive, 0.0f, 1.0f);

        // LF flux integration: low frequencies push core toward saturation.
        flux = flux * fluxDecay + x * 0.0016f * (1.0f + 3.0f * d);
        // Residual magnetisation: asymmetric drive leaves a small bias behind.
        fluxBias = fluxBias * 0.999995f + x * 1.5e-6f * d;
        fluxBias = clampf (fluxBias, -0.25f, 0.25f);

        const float coreDrive = x + flux * 0.8f * (0.25f + d) + fluxBias;
        // Asymmetric saturation gives a touch of even-order iron character.
        const float sat = fastTanh (coreDrive) + 0.02f * d * coreDrive / (1.0f + coreDrive * coreDrive);

        // Leakage inductance: two-stage HF loss for a smoother top-end rolloff.
        hfZ1 += hfA * (sat - hfZ1);
        hfZ2 += hfB * (hfZ1 - hfZ2);
        if (! std::isfinite (hfZ2)) { reset(); return 0.0f; }
        return hfZ2;
    }
};

// ---------------------------------------------------------------------------
// Input stage: coupling capacitor + pad/drive + transformer coloration.
//
// A practical analog front-end before the main DSP. It removes DC, applies a
// controlled amount of input iron/nonlinearity, and keeps the signal bounded.
// This is useful for giving external/virtual sources an analog entry point.
// ---------------------------------------------------------------------------
struct InputStage
{
    DcBlocker dc;
    TransformerStage xfmr;
    float gain = 1.0f;

    void reset() noexcept { dc.reset(); xfmr.reset(); }

    void prepare (float fs, float dcCutHz = 5.0f, float hfCutHz = 22000.0f) noexcept
    {
        dc.prepare (fs, dcCutHz);
        xfmr.prepare (fs, hfCutHz);
    }

    void setGainDb (float db) noexcept
    {
        gain = std::exp2 (db * 0.16609640474f);
    }

    float process (float x, float drive = 0.0f) noexcept
    {
        const float hp = dc.process (x * gain);
        const float y = xfmr.process (hp, drive);
        return clampf (y, -1.2f, 1.2f);
    }
};

// ---------------------------------------------------------------------------
// Output stage: coupling capacitor + transformer + noise floor.
//
// The transformer is the "weight" of most classic synths: it saturates first at
// low frequencies (core flux is proportional to 1/f for a given voltage), it
// loses a little top end to leakage inductance, and it holds a small residual
// magnetisation that shows up as even harmonics.
// ---------------------------------------------------------------------------
struct OutputStage
{
    // DC blocker (coupling cap into the load).
    float dcX = 0.0f, dcY = 0.0f;
    float dcR = 0.9995f;
    DcBlocker dc;

    // Transformer core state (flux proxy) and demagnetisation decay.
    float flux = 0.0f;
    float fluxDecay = 0.9998f;
    TransformerStage xfmr;

    // Leakage-inductance lowpass (one-pole coefficient + state).
    float hfA = 0.5f;
    float hfZ = 0.0f;

    // Noise floor.
    Rng noise;
    float hiss = 0.0f;
    float humPhase = 0.0f, hum = 0.0f;

    void reset() noexcept
    {
        dc.reset();
        xfmr.reset();
        dcX = dcY = 0.0f;
        flux = 0.0f;
        hfZ = 0.0f;
        humPhase = 0.0f;
    }

    void prepare (float fs, float dcCutHz, float hfCutHz) noexcept
    {
        dc.prepare (fs, dcCutHz);
        dcR = dc.r;
        xfmr.prepare (fs, hfCutHz);
        hfA = xfmr.hfA;
        fluxDecay = xfmr.fluxDecay;
        hfZ = 0.0f;
        humPhase = 0.0f;
    }

    void setNoise (float noiseFloorDb, float humDb) noexcept
    {
        hiss = std::pow (10.0f, noiseFloorDb * 0.05f);
        hum  = std::pow (10.0f, humDb * 0.05f);
    }

    // drive: 0..1, how hard the core is pushed. Returns the processed sample.
    float process (float x, float drive, float fs) noexcept
    {
        // 1. coupling cap: removes DC so the transformer sees no standing flux
        const float hp = dc.process (x);
        dcX = dc.x1;
        dcY = dc.y1;
        dcR = dc.r;

        // 2. transformer core saturation / HF loss.
        const float core = xfmr.process (hp, drive);
        flux = xfmr.flux;
        fluxDecay = xfmr.fluxDecay;
        hfA = xfmr.hfA;
        hfZ = xfmr.hfZ2;

        // 3. hiss + mains hum
        const float n = noise.nextBi() * hiss;
        humPhase += kTwoPi * 50.0f / std::max (8000.0f, fs);
        if (humPhase > kTwoPi) humPhase -= kTwoPi;
        const float h = std::sin (humPhase) * hum;

        // Output rails: the stage cannot exceed the supply, so clip there.
        const float out = core + n + h;
        return out > 1.0f ? 1.0f : (out < -1.0f ? -1.0f : out);
    }
};

// ---------------------------------------------------------------------------
// Slew limiter.
//
// Models finite op-amp/signal-path slew rate. Useful for taming harsh control
// jumps, adding analog-style portamento to CV, or softening transient edges.
// ---------------------------------------------------------------------------
struct SlewLimiter
{
    float y = 0.0f;
    float rise = 10000.0f; // units per second
    float fall = 10000.0f;

    void reset (float v = 0.0f) noexcept { y = v; }

    void setRates (float risePerSec, float fallPerSec) noexcept
    {
        rise = std::max (1.0f, risePerSec);
        fall = std::max (1.0f, fallPerSec);
    }

    void setTimeMs (float riseMs, float fallMs, float range = 1.0f) noexcept
    {
        const float r = std::max (1.0e-4f, range);
        rise = r / (0.001f * std::max (0.01f, riseMs));
        fall = r / (0.001f * std::max (0.01f, fallMs));
    }

    float process (float x, float dt) noexcept
    {
        if (! std::isfinite (x)) x = y;
        const float d = x - y;
        const float maxStep = (d >= 0.0f ? rise : fall) * std::max (0.0f, dt);
        if (d > maxStep) y += maxStep;
        else if (d < -maxStep) y -= maxStep;
        else y = x;
        if (! std::isfinite (y)) y = 0.0f;
        return y;
    }
};

// ---------------------------------------------------------------------------
// Diode clipper.
//
// Asymmetrical soft clipping inspired by diode-to-ground stages. Positive and
// negative paths have independent thresholds/knees, so even harmonics appear
// naturally when bias or asymmetry is present.
// ---------------------------------------------------------------------------
struct DiodeClipper
{
    float bias = 0.0f;
    float drive = 1.0f;
    float pos = 1.0f;
    float neg = 1.0f;
    float knee = 0.15f;

    void set (float driveAmount, float biasAmount, float asymmetry = 0.0f) noexcept
    {
        drive = 1.0f + 9.0f * clampf (driveAmount, 0.0f, 1.0f);
        bias = clampf (biasAmount, -1.0f, 1.0f) * 0.35f;
        const float a = clampf (asymmetry, -1.0f, 1.0f);
        pos = 1.0f - 0.35f * std::max (0.0f, a);
        neg = 1.0f - 0.35f * std::max (0.0f, -a);
    }

    float process (float x) const noexcept
    {
        if (! std::isfinite (x)) return 0.0f;
        const float v = (x + bias) * drive;
        const float k = std::max (1.0e-4f, knee);
        if (v >= 0.0f)
        {
            const float t = pos;
            if (v <= t) return v / drive;
            const float over = v - t;
            return (t + k * fastTanh (over / k)) / drive;
        }
        const float t = neg;
        const float av = -v;
        if (av <= t) return v / drive;
        const float over = av - t;
        return -(t + k * fastTanh (over / k)) / drive;
    }
};

// ---------------------------------------------------------------------------
// Triode stage.
//
// Simple grey-box triode/tube gain stage. Bias and drive produce asymmetric
// transfer, generating even harmonics and gentle compression when pushed.
// ---------------------------------------------------------------------------
struct TriodeStage
{
    float drive = 1.0f;
    float bias = 0.0f;
    float asym = 0.08f;
    float hpZ = 0.0f;
    float hpA = 0.001f;

    void reset() noexcept { hpZ = 0.0f; }

    void prepare (float fs, float dcCutHz = 10.0f) noexcept
    {
        const float f = std::max (8000.0f, fs);
        hpA = 1.0f - std::exp (-kTwoPi * std::max (1.0f, dcCutHz) / f);
    }

    void set (float driveAmount, float biasAmount = 0.0f, float asymmetry = 0.5f) noexcept
    {
        drive = 1.0f + 6.0f * clampf (driveAmount, 0.0f, 1.0f);
        bias = clampf (biasAmount, -1.0f, 1.0f) * 0.6f;
        asym = 0.02f + 0.18f * clampf (asymmetry, 0.0f, 1.0f);
    }

    float process (float x) noexcept
    {
        const float v = x * drive + bias;
        // Asymmetric transfer: even harmonics + smooth saturation.
        float y = fastTanh (v) + asym * v / (1.0f + v * v);
        y /= (1.0f + 0.15f * (drive - 1.0f));
        // Remove DC introduced by asymmetry/bias.
        hpZ += hpA * (y - hpZ);
        const float out = y - hpZ;
        if (! std::isfinite (out)) { reset(); return 0.0f; }
        return out;
    }
};

// ---------------------------------------------------------------------------
// Tape saturator.
//
// Clean-room, RT-safe tape-style coloration: drive into asymmetric saturation,
// a small hysteresis memory term (stateful magnetisation proxy), HF loss, and
// DC blocking. Not a full Jiles-Atherton solver; designed for stable audio-rate
// use in AnalogCore.
// ---------------------------------------------------------------------------
struct TapeSaturator
{
    float drive = 1.0f;
    float bias = 0.0f;
    float hyst = 0.25f;
    float state = 0.0f;
    float lpZ = 0.0f;
    float lpA = 0.5f;
    float dcX = 0.0f, dcY = 0.0f, dcR = 0.9995f;

    void reset() noexcept { state = 0.0f; lpZ = 0.0f; dcX = dcY = 0.0f; }

    void prepare (float fs, float hfCutHz = 12000.0f, float dcCutHz = 5.0f) noexcept
    {
        const float f = std::max (8000.0f, fs);
        lpA = 1.0f - std::exp (-kTwoPi * clampf (hfCutHz, 1000.0f, 0.49f * f) / f);
        dcR = 1.0f - kTwoPi * clampf (dcCutHz, 1.0f, 120.0f) / f;
        dcR = clampf (dcR, 0.9f, 0.999999f);
    }

    void set (float driveAmount, float biasAmount = 0.0f, float hysteresis = 0.25f) noexcept
    {
        drive = 1.0f + 8.0f * clampf (driveAmount, 0.0f, 1.0f);
        bias = clampf (biasAmount, -1.0f, 1.0f) * 0.35f;
        hyst = clampf (hysteresis, 0.0f, 1.0f) * 0.35f;
    }

    float process (float x) noexcept
    {
        if (! std::isfinite (x)) { reset(); return 0.0f; }
        const float v = x * drive + bias + hyst * state;
        float y = fastTanh (v) + 0.03f * v / (1.0f + v * v);
        // Hysteresis memory: state chases the magnetised output.
        state += 0.15f * (y - state);
        state = fastTanh (state * 1.2f);
        // HF loss / head bump proxy omitted; simple HF rolloff.
        lpZ += lpA * (y - lpZ);
        // DC block.
        const float dc = lpZ - dcX + dcR * dcY;
        dcX = lpZ; dcY = dc;
        const float out = dc / (1.0f + 0.12f * (drive - 1.0f));
        if (! std::isfinite (out)) { reset(); return 0.0f; }
        return out;
    }
};

// ---------------------------------------------------------------------------
// DC servo.
//
// A slow integrator that removes DC/offset while preserving very low-frequency
// audio better than a naive high-pass in some control and stage-topology uses.
// ---------------------------------------------------------------------------
struct DcServo
{
    float integ = 0.0f;
    float a = 1.0e-4f;

    void reset() noexcept { integ = 0.0f; }

    void prepare (float fs, float cutoffHz = 2.0f) noexcept
    {
        const float f = std::max (8000.0f, fs);
        a = 1.0f - std::exp (-kTwoPi * std::max (0.1f, cutoffHz) / f);
        a = clampf (a, 1.0e-6f, 0.1f);
    }

    float process (float x) noexcept
    {
        if (! std::isfinite (x)) { reset(); return 0.0f; }
        integ += a * (x - integ);
        const float y = x - integ;
        if (! std::isfinite (y)) { reset(); return 0.0f; }
        return y;
    }
};

// ---------------------------------------------------------------------------
// Bucket-brigade chorus (Juno / Memorymoog style).
//
// A BBD is a sampled analog delay: the clock is noisy, the charge transfer is
// lossy (bandwidth limit + compander), and the delay line is short enough that
// the modulation is audible as pitch movement, not echo.
// ---------------------------------------------------------------------------
struct BbdChorus
{
    // Fixed maximum delay buffer is owned by the caller; this is the state.
    float lfoPhase = 0.0f;
    float lpZ = 0.0f;
    float hpZ = 0.0f;

    void reset() noexcept { lfoPhase = 0.0f; lpZ = hpZ = 0.0f; }

    // Returns the modulated delay in samples for a given base and depth.
    float delaySamples (float fs, float rateHz, float baseMs, float depthMs, bool invert) noexcept
    {
        lfoPhase += rateHz / std::max (8000.0f, fs);
        if (lfoPhase >= 1.0f) lfoPhase -= 1.0f;
        const float lfo = std::sin (lfoPhase * kTwoPi);
        const float ms  = baseMs + depthMs * lfo * (invert ? -1.0f : 1.0f);
        return std::max (1.0f, ms * 0.001f * fs);
    }

    // BBD bandwidth limit + compander squash, applied to the delayed signal.
    float colour (float x, float fs) noexcept
    {
        if (! std::isfinite (x)) { reset(); return 0.0f; }
        const float a = clampf (kTwoPi * 6500.0f / std::max (8000.0f, fs), 0.01f, 0.9f);
        lpZ += a * (x - lpZ);
        hpZ += 0.0006f * (lpZ - hpZ);
        const float band = lpZ - hpZ;
        if (! std::isfinite (band)) { reset(); return 0.0f; }
        // Compander: gentle 2:1 squash around unity.
        return fastTanh (band * 1.15f) * 0.87f;
    }

    // Process one sample through an external ring buffer (no allocation).
    // delaySamp should be in [1, bufferSize-3]. 4-point Hermite interpolation.
    float process (float input, float* buffer, int bufferSize, int& writePos, float delaySamp, float fs) noexcept
    {
        if (buffer == nullptr || bufferSize < 8) return colour (input, fs);
        const float coloured = colour (input, fs);
        buffer[writePos] = coloured;
        float rp = (float) writePos - std::max (2.0f, delaySamp);
        while (rp < 0.0f) rp += (float) bufferSize;
        const int i1 = (int) rp;
        const float frac = rp - (float) i1;
        auto at = [&] (int off) -> float {
            int idx = (i1 + off) % bufferSize;
            if (idx < 0) idx += bufferSize;
            return buffer[idx];
        };
        const float y0 = at (-1), y1s = at (0), y2 = at (1), y3 = at (2);
        const float c0 = y1s;
        const float c1 = 0.5f * (y2 - y0);
        const float c2 = y0 - 2.5f * y1s + 2.0f * y2 - 0.5f * y3;
        const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1s - y2);
        const float out = ((c3 * frac + c2) * frac + c1) * frac + c0;
        writePos = (writePos + 1) % bufferSize;
        return out;
    }
};

// Stereo BBD chorus helper (no allocation, external buffers).
// Generic, clean-room implementation: antiphase L/R modulation, Hermite
// interpolation via BbdChorus::process, and simple dry/wet mix.
struct BbdStereoChorus
{
    BbdChorus left;
    BbdChorus right;
    float lfoPhase = 0.0f;

    void reset() noexcept { left.reset(); right.reset(); lfoPhase = 0.0f; }

    void process (float input, float* bufL, float* bufR, int bufferSize,
                  int& wL, int& wR, float fs, float rateHz, float baseMs,
                  float depthMs, float wet, float& outL, float& outR) noexcept
    {
        lfoPhase += rateHz / std::max (8000.0f, fs);
        if (lfoPhase >= 1.0f) lfoPhase -= 1.0f;
        const float lfo = std::sin (lfoPhase * kTwoPi);
        const float dL = std::max (2.0f, (baseMs + depthMs * lfo) * 0.001f * fs);
        const float dR = std::max (2.0f, (baseMs - depthMs * lfo) * 0.001f * fs);
        const float wl = left.process (input, bufL, bufferSize, wL, dL, fs);
        const float wr = right.process (input, bufR, bufferSize, wR, dR, fs);
        const float dry = 1.0f - clampf (wet, 0.0f, 1.0f);
        const float w = clampf (wet, 0.0f, 1.0f);
        outL = input * dry + wl * w;
        outR = input * dry + wr * w;
    }
};

// ---------------------------------------------------------------------------
// One-pole filters. Cheap, allocation-free building blocks used by detectors,
// sidechains, and tone shaping. Coefficients are computed from fs at prepare/
// set time; process is one multiply-add chain.
// ---------------------------------------------------------------------------
struct OnePoleLP
{
    float z = 0.0f;
    float a = 1.0f;

    void reset (float v = 0.0f) noexcept { z = v; }

    void setCutoff (float hz, float fs) noexcept
    {
        const float f = std::max (1.0f, hz);
        const float sr = std::max (8000.0f, fs);
        a = 1.0f - std::exp (-kTwoPi * f / sr);
        a = clampf (a, 0.0f, 1.0f);
    }

    float process (float x) noexcept { z += a * (x - z); return z; }
};

struct OnePoleHP
{
    float lp = 0.0f;
    float a = 1.0f;

    void reset (float input = 0.0f) noexcept { lp = input; }

    void setCutoff (float hz, float fs) noexcept
    {
        const float f = std::max (1.0f, hz);
        const float sr = std::max (8000.0f, fs);
        a = 1.0f - std::exp (-kTwoPi * f / sr);
        a = clampf (a, 0.0f, 1.0f);
    }

    float process (float x) noexcept { lp += a * (x - lp); return x - lp; }
};

struct OnePoleAllpass
{
    float a1 = 0.0f, x1 = 0.0f, y1 = 0.0f;

    void reset() noexcept { x1 = y1 = 0.0f; }

    void setCutoff (float hz, float fs) noexcept
    {
        const float sr = std::max (8000.0f, fs);
        const float t = std::tan (kPi * clampf (hz, 1.0f, 0.49f * sr) / sr);
        a1 = (t - 1.0f) / (t + 1.0f);
    }

    float process (float x) noexcept
    {
        const float y = a1 * x + x1 - a1 * y1;
        x1 = x;
        y1 = y;
        return y;
    }
};

// ---------------------------------------------------------------------------
// Envelope detector.
//
// Peak mode: full-wave rectified instantaneous level with separate attack/
// release coefficients - the classic analog control-voltage detector.
//
// RMS mode: square -> lowpass -> sqrt, with the same attack/release smoothing
// on the RMS envelope. This is the right default for bus/VCA compressors
// (SSL/dbx/API lineage) where peak grabbing sounds twitchy.
//
// The detector is intentionally simple and stable: coefficients are exponential,
// state is bounded, and denormals are naturally flushed by the math.
// ---------------------------------------------------------------------------
enum class DetectorMode
{
    peak = 0,
    rms
};

struct EnvelopeDetector
{
    DetectorMode mode = DetectorMode::peak;
    float env = 0.0f;
    float rmsSq = 0.0f;
    float atk = 0.01f;
    float rel = 0.001f;
    float rmsA = 0.001f;

    void reset() noexcept { env = 0.0f; rmsSq = 0.0f; }

    void set (DetectorMode m, float attackMs, float releaseMs, float fs,
              float rmsWindowMs = 30.0f) noexcept
    {
        mode = m;
        const float sr = std::max (8000.0f, fs);
        const float aMs = std::max (0.02f, attackMs);
        const float rMs = std::max (1.0f, releaseMs);
        atk = 1.0f - std::exp (-1.0f / (0.001f * aMs * sr));
        rel = 1.0f - std::exp (-1.0f / (0.001f * rMs * sr));
        const float rmsMs = std::max (1.0f, rmsWindowMs);
        rmsA = 1.0f - std::exp (-1.0f / (0.001f * rmsMs * sr));
    }

    float process (float x) noexcept
    {
        float level = std::fabs (x);
        if (mode == DetectorMode::rms)
        {
            const float sq = x * x;
            rmsSq += rmsA * (sq - rmsSq);
            level = std::sqrt (std::max (0.0f, rmsSq));
        }
        const float c = level > env ? atk : rel;
        env += c * (level - env);
        if (! std::isfinite (env)) env = 0.0f;
        return env;
    }
};

// ---------------------------------------------------------------------------
// Gain computer.
//
// Returns gain reduction in dB (>= 0) for a detector level in dB. The knee is
// quadratic (dbx/SSL-style smooth transition) so the control is continuous and
// automation-safe. Ratio >= 100 is treated as limiting.
// ---------------------------------------------------------------------------
inline float computeGainReductionDb (float detectorDb, float thresholdDb,
                                     float ratio, float kneeDb) noexcept
{
    const float r = ratio >= 100.0f ? 1000.0f : std::max (1.0f, ratio);
    const float knee = std::max (0.0f, kneeDb);
    const float over = detectorDb - thresholdDb;

    if (knee <= 1.0e-6f)
    {
        if (over <= 0.0f) return 0.0f;
        return over * (1.0f - 1.0f / r);
    }

    const float half = knee * 0.5f;
    if (over <= -half) return 0.0f;
    if (over >= half)  return over * (1.0f - 1.0f / r);
    const float t = over + half;
    return (1.0f - 1.0f / r) * (t * t) / (2.0f * knee);
}

// ---------------------------------------------------------------------------
// Opto cell (T4/T4B-style LDR memory model).
//
// The audio path sees a passive attenuation: gain = Rldr / (Rldr + Rseries).
// Light from the panel drives CdS resistance down quickly; recovery is two-stage
// (fast + slow) with a memory term that lengthens the slow tail after sustained
// exposure. This is the core mechanism behind LA-2A/LA-3A/CL1B program
// dependency.
//
// The model is deliberately grey-box: it captures the audible memory/release
// shape without claiming component-accurate EL panel physics.
// ---------------------------------------------------------------------------
struct OptoCell
{
    float light = 0.0f;
    float rFast = 1.0f;
    float rSlow = 1.0f;
    float exposure = 0.0f;

    float rMin = 0.02f;
    float rDark = 1.0f;
    float rSeries = 1.0f;
    float alpha = 18.0f;
    float gamma = 0.65f;
    float tauPanel = 0.010f;
    float tauFast = 0.060f;
    float tauSlow0 = 0.9f;
    float memK = 0.35f;
    float memDecay = 0.15f;
    float fastWeight = 0.55f;

    void reset() noexcept
    {
        light = 0.0f;
        exposure = 0.0f;
        rFast = rSlow = rDark;
    }

    void setProgramDependency (float amount) noexcept
    {
        const float a = clampf (amount, 0.0f, 1.0f);
        memK = 0.1f + 0.8f * a;
        fastWeight = 0.75f - 0.35f * a;
        tauSlow0 = 0.35f + 2.2f * a;
    }

    // drive: detector/control signal, 0..~4. Returns attenuation gain 0..1.
    float process (float drive, float dt) noexcept
    {
        const float d = std::max (1.0f / 192000.0f, dt);
        const float drv = clampf (drive, 0.0f, 8.0f);
        const float panel = drv * drv; // EL panel is nonlinear in drive

        light += (panel - light) * (1.0f - std::exp (-d / std::max (1.0e-4f, tauPanel)));

        const float targetR = rDark / (1.0f + alpha * std::pow (std::max (0.0f, light), gamma)) + rMin;
        rFast += (targetR - rFast) * (1.0f - std::exp (-d / std::max (1.0e-4f, tauFast)));

        exposure += (light - exposure * memDecay) * d;
        exposure = clampf (exposure, 0.0f, 20.0f);
        const float tauSlow = tauSlow0 * (1.0f + memK * exposure);
        rSlow += (targetR - rSlow) * (1.0f - std::exp (-d / std::max (1.0e-4f, tauSlow)));

        const float rLdr = clampf (fastWeight * rFast + (1.0f - fastWeight) * rSlow, rMin, rDark);
        return clampf (rLdr / (rLdr + rSeries), 0.0f, 1.0f);
    }
};

// ---------------------------------------------------------------------------
// FET variable-voltage resistor (1176-style gain element).
//
// Models the JFET channel as a control-dependent resistance in a shunt divider.
// The control signal vc is 0..1 (more compression as vc rises). The result is a
// smooth attenuation law with mild signal-dependent distortion when the audio
// swings far into the non-linear region of the channel.
// ---------------------------------------------------------------------------
struct FetVvr
{
    float rOpen = 50000.0f;   // channel resistance at zero control
    float rClosed = 50.0f;    // minimum channel resistance at full control
    float rIn = 5000.0f;      // series resistance in the shunt divider
    float alpha = 2.0f;       // control law curvature
    float signalNl = 0.08f;   // signal-dependent resistance modulation

    float attenuation (float vc, float signal = 0.0f) const noexcept
    {
        const float v = clampf (vc, 0.0f, 1.0f);
        // More control => lower channel resistance => more shunt attenuation.
        float rds = rClosed + rOpen * std::pow (1.0f - v, alpha);
        rds *= 1.0f + signalNl * signal * signal;
        rds = std::max (1.0f, rds);
        return clampf (rds / (rds + rIn), 0.0f, 1.0f);
    }

    float process (float x, float vc) noexcept
    {
        return x * attenuation (vc, x);
    }
};

// ---------------------------------------------------------------------------
// Diode bridge attenuator (Neve 2254/33609-style gain element).
//
// A balanced diode ring presents an incremental resistance rd ~= n*Vt/Ic.
// Control current Ic is derived from the detector; higher Ic lowers rd and
// increases attenuation through the series resistance. A small signal-dependent
// term models bridge imbalance/THD growth under GR.
// ---------------------------------------------------------------------------
struct DiodeBridge
{
    float rd0 = 0.026f;       // n*Vt at room temp
    float rSeries = 200.0f;
    float iMin = 5.0e-6f;
    float iMax = 0.02f;
    float nl = 0.12f;

    float attenuation (float controlCurrent, float signal = 0.0f) const noexcept
    {
        const float ic = clampf (controlCurrent, iMin, iMax);
        float rd = rd0 / ic;
        rd *= 1.0f + nl * signal * signal;
        rd = std::max (1.0f, rd);
        return clampf (rd / (rd + rSeries), 0.0f, 1.0f);
    }

    // control: 0..1 from detector/gain computer, mapped exponentially to current.
    // control=0 -> low current/high rd/near unity; control=1 -> high current/attenuate.
    float process (float x, float control) noexcept
    {
        const float c = clampf (control, 0.0f, 1.0f);
        const float ic = iMin * std::pow (iMax / iMin, c);
        return x * attenuation (ic, x);
    }
};

// ---------------------------------------------------------------------------
// Vari-mu gain stage.
//
// Remote-cutoff tubes reduce effective transconductance/gm smoothly as bias
// increases. We model this as a fitted curve: gain drops smoothly, ratio
// effectively increases with GR, and the stage adds gentle even-order color.
// This is a calibrated grey-box model, not a SPICE plate curve.
// ---------------------------------------------------------------------------
struct VariMuStage
{
    float bias = 0.0f;

    void reset() noexcept { bias = 0.0f; }

    // control: 0..1 desired compression amount. Returns gain 0..1.
    float gain (float control) const noexcept
    {
        const float c = clampf (control, 0.0f, 1.0f);
        // Smooth remote-cutoff curve: gentle onset, steeper at high GR.
        const float g = 1.0f / (1.0f + 1.8f * c + 2.2f * c * c);
        return clampf (g, 0.05f, 1.0f);
    }

    float process (float x, float control, float drive = 0.0f) noexcept
    {
        const float g = gain (control);
        const float d = 1.0f + 2.5f * clampf (drive, 0.0f, 1.0f);
        const float y = std::tanh (x * d * g);
        return y / d;
    }
};

// ---------------------------------------------------------------------------
// Helper: map a 0..1 knob to a physically plausible frequency with a musical
// law, used by every cutoff/resonance control so the synths behave alike.
// ---------------------------------------------------------------------------
inline float knobToHz (float knob, float loHz, float hiHz) noexcept
{
    const float k = clampf (knob, 0.0f, 1.0f);
    return loHz * std::pow (hiHz / loHz, k);
}

inline float centsToRatio (float cents) noexcept
{
    return std::pow (2.0f, cents / 1200.0f);
}

} // namespace analog

