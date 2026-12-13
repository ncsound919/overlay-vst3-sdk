#pragma once

// Small, allocation-free DSP building blocks for Overlay Lo-Fi.
//
// Everything here is per-instance and advances one sample at a time, so the
// output never depends on the host block size (see tests/dsp). Randomness uses
// a per-instance xorshift generator seeded in prepareToPlay: renders are
// reproducible and nothing touches juce::Random::getSystemRandom() (shared,
// not thread-safe) on the audio thread.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace overlay::retrocolor::dsp
{
    constexpr float kTwoPi = 6.28318530717958647692f;

    //==============================================================================
    struct Rng
    {
        uint32_t s { 0x9e3779b9u };

        void seed (uint32_t v) noexcept { s = v != 0 ? v : 0x9e3779b9u; }

        uint32_t next() noexcept
        {
            s ^= s << 13; s ^= s >> 17; s ^= s << 5;
            return s;
        }

        float uni() noexcept     { return (float) (next() >> 8) * (1.0f / 16777216.0f); }   // [0, 1)
        float bipolar() noexcept { return uni() * 2.0f - 1.0f; }                            // [-1, 1)
    };

    //==============================================================================
    // Smoothed random walk: a new random target every 1/rate seconds, joined by a
    // smoothstep so the value and its slope are continuous (no zipper, no clicks).
    struct Walker
    {
        float a { 0.0f }, b { 0.0f };
        double phase { 0.0 };

        void reset (Rng& r) noexcept { a = r.bipolar(); b = r.bipolar(); phase = 0.0; }

        float next (Rng& r, double rateHz, double sr) noexcept
        {
            phase += rateHz / sr;

            while (phase >= 1.0)
            {
                phase -= 1.0;
                a = b;
                b = r.bipolar();
            }

            const auto t = (float) phase;
            const auto s = t * t * (3.0f - 2.0f * t);
            return a + (b - a) * s;
        }
    };

    //==============================================================================
    struct OnePole
    {
        float z { 0.0f }, c { 0.0f };

        void setLowpass (double hz, double sr) noexcept { c = (float) std::exp (-2.0 * 3.14159265358979 * hz / sr); }
        float lp (float x) noexcept { z = x * (1.0f - c) + z * c; return z; }
        float hp (float x) noexcept { return x - lp (x); }
        void reset() noexcept { z = 0.0f; }
    };

    //==============================================================================
    // Paul Kellet's economy pink-noise filter (white in, ~-3 dB/oct out).
    struct Pink
    {
        // Paul Kellet's published coefficients, named instead of inline.
        static constexpr float kPinkPole0 = 0.99765f;
        static constexpr float kPinkTap0 = 0.0990460f;
        static constexpr float kPinkPole1 = 0.96300f;
        static constexpr float kPinkTap1 = 0.2965164f;
        static constexpr float kPinkPole2 = 0.57000f;
        static constexpr float kPinkTap2 = 1.0526913f;
        static constexpr float kPinkWhite = 0.1848f;

        float b0 { 0.0f }, b1 { 0.0f }, b2 { 0.0f };

        // Coefficients are Paul Kellet's published pink-filter stages.
        float process (float w) noexcept
        {
            b0 = kPinkPole0 * b0 + w * kPinkTap0;
            b1 = kPinkPole1 * b1 + w * kPinkTap1;
            b2 = kPinkPole2 * b2 + w * kPinkTap2;
            return (b0 + b1 + b2 + w * kPinkWhite) * 0.25f;
        }

        void reset() noexcept { b0 = b1 = b2 = 0.0f; }
    };

    //==============================================================================
    // Record-surface impulses. Events arrive as a Poisson process; each is a short
    // burst of noise under an exponential decay with a heavy-tailed amplitude, so
    // most ticks are quiet and a few are loud (what crackle actually looks like).
    struct Crackle
    {
        float env { 0.0f }, decay { 0.0f }, amp { 0.0f }, sign { 1.0f };
        OnePole shape;

        float next (Rng& r, double eventsPerSec, double sr, double decayMs, double lpHz) noexcept
        {
            if (r.uni() < (float) (eventsPerSec / sr))
            {
                const auto u = r.uni();
                amp = 0.08f + 0.92f * u * u * u;                 // heavy-tailed level
                sign = r.uni() < 0.5f ? -1.0f : 1.0f;
                env = 1.0f;
                const auto ms = decayMs * (0.5 + r.uni());
                decay = (float) std::exp (-1.0 / (ms * 0.001 * sr));
                shape.setLowpass (lpHz, sr);
            }

            if (env < 1.0e-4f)
                return shape.lp (0.0f);

            const auto burst = sign * amp * env * (0.6f + 0.4f * r.bipolar());
            env *= decay;
            return shape.lp (burst);
        }

        // The shape filter is only retuned when a burst fires, so give it a
        // defined response up front: a fresh instance used to run its first
        // ticks through whatever coefficient the previous burst left behind.
        void reset (double sampleRate = 0.0, double lpHz = 8000.0) noexcept
        {
            env = 0.0f;
            // Only retune when a real rate is known: setLowpass(0) would divide by zero.
            if (sampleRate > 0.0)
            {
                shape.setLowpass (lpHz, sampleRate);
                shape.reset();
            }
        }
    };

    //==============================================================================
    // Tape dropouts: random sudden volume losses with a fast attack, a hold and a
    // slower recovery. Returns a gain in (0, 1].
    struct Dropout
    {
        enum class Stage { idle, fall, hold, rise } stage { Stage::idle };
        float gain { 1.0f }, target { 1.0f };
        int holdLeft { 0 };
        float fallC { 0.0f }, riseC { 0.0f };

        // Both time constants depend only on the sample rate, so they are
        // computed once here instead of two std::exp() calls per sample.
        void prepare (double sr) noexcept
        {
            fallC = (float) std::exp (-1.0 / (0.003 * sr));   // ~3 ms
            riseC = (float) std::exp (-1.0 / (0.060 * sr));   // ~60 ms
        }

        float next (Rng& r, float amount, double sr) noexcept
        {
            if (stage == Stage::idle)
            {
                // Up to ~3 dropouts per second at full amount.
                const auto rate = amount > 0.0f ? 0.15 + 2.85 * (double) (amount * amount) : 0.0;

                if (rate > 0.0 && r.uni() < (float) (rate / sr))
                {
                    target = 1.0f - juce_clamp (amount * (0.35f + 0.6f * r.uni()));
                    holdLeft = (int) ((0.02 + 0.13 * (double) r.uni()) * sr);
                    stage = Stage::fall;
                }
            }

            switch (stage)
            {
                case Stage::fall:
                    gain = target + (gain - target) * fallC;
                    if (std::abs (gain - target) < 1.0e-3f) stage = Stage::hold;
                    break;
                case Stage::hold:
                    gain = target;
                    if (--holdLeft <= 0) stage = Stage::rise;
                    break;
                case Stage::rise:
                    gain = 1.0f + (gain - 1.0f) * riseC;
                    if (gain > 0.999f) { gain = 1.0f; stage = Stage::idle; }
                    break;
                case Stage::idle:
                default:
                    break;
            }

            return gain;
        }

        void reset() noexcept { stage = Stage::idle; gain = target = 1.0f; holdLeft = 0; }

    private:
        static float juce_clamp (float v) noexcept { return std::clamp (v, 0.0f, 0.97f); }
    };

    //==============================================================================
    // Stereo pre-delay with a smoothed, fractional read position (no zipper when
    // the knob moves).
    struct PreDelay
    {
        std::vector<float> l, r;
        int write { 0 };
        float current { 0.0f };
        double rate { 0.0 };
        int fadeSamples { 0 }, sinceReset { 0 };

        void prepare (double sampleRate, double maxMs)
        {
            rate = sampleRate > 0.0 ? sampleRate : 1.0;
            const auto n = (size_t) (maxMs * 0.001 * rate) + 4;
            l.assign (n, 0.0f); r.assign (n, 0.0f);
            write = 0; current = -1.0f; sinceReset = 0;
        }

        // A delay that starts empty outputs silence until its first samples reach
        // the read position, then jumps to the signal. With this set, the output
        // stays dry until the line holds real audio and then crossfades the
        // delayed copy in over `ms`. 0 disables it (see the reverb pre-delay).
        void setStartupFadeMs (double ms) noexcept { fadeSamples = (int) (std::max (0.0, ms) * 0.001 * rate); }

        void process (float& xl, float& xr, float targetSamples) noexcept
        {
            const auto size = (int) l.size();
            if (size < 4) return;

            targetSamples = std::clamp (targetSamples, 0.0f, (float) (size - 3));
            current = current < 0.0f ? targetSamples : current + (targetSamples - current) * 0.0015f;

            l[(size_t) write] = xl; r[(size_t) write] = xr;

            auto rp = (float) write - current;
            if (rp < 0.0f) rp += (float) size;
            const auto i0 = (int) rp;
            const auto i1 = (i0 + 1) % size;
            const auto f = rp - (float) i0;

            float wetGain = 1.0f;
            if (fadeSamples > 0)
            {
                const int filled = (int) std::ceil (current) + 2;
                if (sinceReset < filled)
                    wetGain = 0.0f;
                else if (sinceReset < filled + fadeSamples)
                    wetGain = (float) (sinceReset - filled) / (float) fadeSamples;
            }

            const auto wetL = l[(size_t) i0] + (l[(size_t) i1] - l[(size_t) i0]) * f;
            const auto wetR = r[(size_t) i0] + (r[(size_t) i1] - r[(size_t) i0]) * f;
            xl = xl + (wetL - xl) * wetGain;
            xr = xr + (wetR - xr) * wetGain;

            if (sinceReset < 0x40000000) ++sinceReset;
            if (++write >= size) write = 0;
        }
    };

    //==============================================================================
    // Distortion curves: shape(0) == 0 and |shape| <= 1. The asymmetric ones add
    // even harmonics and some DC, which the caller removes with a DC blocker.
    inline float shape (float x, int mode) noexcept
    {
        switch (mode)
        {
            case 1: return std::tanh (x * 0.9f + 0.12f * x * x);                                     // tube (asymmetric)
            case 2: { float y = x; while (y > 1.0f) y = 2.0f - y; while (y < -1.0f) y = -2.0f - y; return y; } // fold
            case 3: return std::clamp (x * 1.4f, -1.0f, 1.0f);                                      // hard clip
            case 4: { const auto y = std::clamp (x * 3.0f, -1.0f, 1.0f); return (y + 0.25f * y * y) * 0.8f; }  // fuzz (hard, asymmetric)
            case 5: return x >= 0.0f ? 1.0f - std::exp (-x) : -0.6f * (1.0f - std::exp (x / 0.6f));        // diode (soft, asymmetric)
            case 6: // preamp: transformer-ish asymmetry with firm knee
            {
                const auto a = x + 0.08f * x * x;
                return std::tanh (a * 1.1f) * 0.95f + 0.05f * std::tanh (a * 3.0f);
            }
            case 7: // cassette: softer tape with slight compression and mid push
            {
                const auto y = std::tanh (x * 0.85f);
                return y - 0.18f * y * y * y;
            }
            case 0:
            default: return std::tanh (x);                                                            // tape
        }
    }

    //==============================================================================
    // Circuit saturation models ported from Preamp/src/dsp/topologyModels.ts.
    // These model physical gain stage topologies using Ebers-Moll BJT equations,
    // Koren pentode/triode curves, and Jiles-Atherton hysteresis approximations.
    //
    // mode: 0=Neve BA283, 1=API 2520, 2=Avalon M5, 3=SSL 4000E, 4=REDD EF86, 5=REDD 6DJ8
    // second: 0..1  2nd-harmonic bias asymmetry (DC operating-point shift)
    // third:  0..1  3rd-harmonic headroom compression (drive scaling)
    // gainNorm: 0..1  normalized gain (maps to topology's drive factor)
    inline float circuitShape (float x, int mode, float second, float third, float gainNorm) noexcept
    {
        // Natural per-topology bias offsets (single-ended operating point)
        static constexpr float kBias[6] = { 0.18f, 0.05f, 0.02f, 0.05f, 0.22f, 0.20f };

        const int m         = std::clamp (mode, 0, 5);
        const float naturalBias = kBias[m];
        const float activeBias  = (naturalBias + second * 0.45f) * 0.85f;
        const float drive       = 1.0f + gainNorm * 2.8f + third * 2.2f;

        float y = 0.0f;

        switch (m)
        {
            case 0: // Neve BA283 — Ebers-Moll BJT with an asymmetric operating point
            {
                // vt is a soft-knee width, not a divisor on the whole signal.
                // Dividing by it (xb * 1.3 / vt) put tanh() at 17 for ordinary
                // levels, so the stage was a hard clipper at every setting and
                // the Ebers-Moll asymmetry never reached the output. Here it
                // only trims the knee slope by a bounded amount (~0.86 ... 0.81).
                const float vt   = 0.026f * (1.0f + drive * 0.08f);
                const float knee = 1.0f / (1.0f + 6.0f * vt);
                const float xb   = x * drive + activeBias;

                if (xb >= 0.0f)
                {
                    // Forward junction: tanh knee plus the exponential tail.
                    const float k = std::min (20.0f, xb * 0.9f * knee);
                    y = std::tanh (k) * 0.78f + (1.0f - std::exp (-k)) * 0.22f;
                }
                else
                {
                    // Reverse junction: the exponential runs into -0.85, so the
                    // negative half compresses harder than the positive one.
                    const float k = std::min (20.0f, -xb * 0.9f * knee);
                    y = -(1.0f - std::exp (-k)) * 0.85f;
                }

                // No inline DC subtraction: it never cancelled the transfer's DC
                // and jumped when the bias moved. The caller's 8 Hz high-pass
                // (satDcL/R) removes it continuously instead.
                break;
            }

            case 1: // API 2520 — push-pull class AB, symmetric cubic clipping
            {
                const float xb = x * drive + activeBias * 0.15f;
                const float d  = xb * 1.6f;
                if (std::abs (d) < 1.0f)
                    y = d - (d * d * d) / 3.6f;
                else
                    y = std::copysign (2.6f / 3.6f + std::tanh (std::abs (d) - 1.0f) * 0.28f, d);
                break;
            }

            case 2: // Avalon M5 — symmetric high-voltage twin cascode (very clean)
            {
                const float d = x * drive * 0.78f;
                y = std::tanh (d * 1.04f);
                break;
            }

            case 3: // SSL 4000E — complementary discrete BJT array, punchy
            {
                const float xb = x * drive * 1.15f + activeBias * 0.22f;
                y = std::tanh (xb * 1.45f) / 1.18f;
                break;
            }

            case 4: // REDD.47 EF86 Pentode — Koren pentode + screen-grid compression
            {
                const float xb  = x * drive * 1.25f + activeBias;
                const float sgc = xb > 0.35f ? std::pow (xb - 0.35f, 2.2f) * 0.45f : 0.0f;
                y = std::atan ((xb - sgc) * 2.4f);
                break;
            }

            case 5: // REDD.47 6DJ8 Triode — Koren anode-follower, Softplus stable
            {
                const float xb  = x * drive * 1.18f + activeBias;
                const float mu  = 33.0f;
                const float kp  = 4.2f;
                const float vEff = xb + 1.0f / mu;
                const float val  = kp * vEff;

                // Numerically stable softplus: log1p(exp(val))
                auto softplus = [](float v) noexcept -> float
                {
                    return v > 20.0f ? v : std::log1p (std::exp (v));
                };

                if (vEff >= 0.0f)
                    y =  std::pow (softplus ( val),        1.4f) * 0.65f;
                else
                    y = -std::pow (softplus (-val * 1.2f), 1.4f) * 0.62f;
                break;
            }

            default:
                y = std::tanh (x);
                break;
        }

        // Per-model output trim: at identical settings the topologies do not
        // land at the same level (Neve BA283 is the quietest, REDD 6DJ8 the
        // loudest). Values are the geometric mean of measured RMS (1 kHz sine,
        // -12 dBFS in) at three second/third/gain settings, normalised to
        // SSL 4000E, so switching models no longer jumps the level.
        static constexpr float kMakeup[6] = { 1.32f, 0.89f, 1.28f, 1.00f, 0.65f, 0.60f };

        if (std::isnan (y) || std::isinf (y)) y = 0.0f;
        return std::clamp (y * 0.96f * kMakeup[m], -1.0f, 1.0f);
    }

    //==============================================================================
    // Jiles-Atherton / Frohlich transformer core saturation (from Preamp
    // transformerModels.ts).  Returns a shaped value in [-1, 1].
    // coreSaturation: 0 = clean (silicon steel light), 1 = heavy iron saturation
    // hysteresis:     0..1 adds soft asymmetric core memory
    inline float transformerSat (float x, float coreSaturation, float hysteresis) noexcept
    {
        const float alpha = 1.5f + coreSaturation * 2.5f;

        // Soft input trim: 1:1 for small signals and bounded for hot ones. A
        // +24 dB input used to reach the Frohlich core at ±10, where it is
        // already at its rail, so the circuit model downstream only ever saw a
        // square wave. Trimming keeps the core in its knee and the topology
        // input dynamic no matter how hard the chain is driven.
        const float H = x / (1.0f + 0.35f * std::abs (x)) * alpha;

        // Frohlich saturation, p = 2: H / sqrt(1 + H^2). Same knee shape as the
        // p = 2.2 form (within ~3% at |H| = 1) without two std::pow() calls per
        // sample on the audio thread.
        const float M = H / std::sqrt (1.0f + H * H);

        // Subtle asymmetric hysteresis memory (magnetic remanence)
        const float asym = hysteresis * 0.08f * std::copysign (x * x, x);
        const float y    = std::tanh ((M + asym) * 1.05f);

        return std::clamp (y, -1.0f, 1.0f);
    }

    //==============================================================================
    // Keyboard Degradation Drift:
    // Emulates the micro-dynamics, timing jitter, key-travel variation and
    // mechanical creak of a physically worn instrument or keyboard.
    //
    // Two Walker instances per channel produce continuous smooth modulation:
    //   ampWalk  — slow per-channel amplitude wobble (velocity / dynamics instability)
    //   timeWalk — per-channel micro-jitter index (unused directly here; available
    //              for callers that want to modulate sample-hold phase)
    // A Crackle pair models mechanical key-travel creak events.
    struct KeyDrift
    {
        Walker ampWalkL, ampWalkR;
        Walker timeWalkL, timeWalkR;
        Crackle creakL, creakR;
        OnePole creakHpL, creakHpR;

        // Key mechanisms thud in the 80-400 Hz band. The creak used to be shaped
        // only by the crackle's 8 kHz default, which left it bright and clicky;
        // a high-pass at 80 Hz plus a 400 Hz low-pass puts it in the mechanical
        // band. Call after reset() so these coefficients are the ones that run.
        void prepare (double sr) noexcept
        {
            creakHpL.setLowpass (80.0, sr);
            creakHpR.setLowpass (80.0, sr);
            creakL.reset (sr, 400.0);
            creakR.reset (sr, 400.0);
            creakHpL.reset(); creakHpR.reset();
        }

        void reset (Rng& r) noexcept
        {
            ampWalkL.reset (r); ampWalkR.reset (r);
            timeWalkL.reset (r); timeWalkR.reset (r);
            creakL.reset(); creakR.reset();
            creakHpL.reset(); creakHpR.reset();
        }

        // Advance one sample.
        //   amount    — 0..1 overall degradation depth
        //   rateHz    — Walker update speed in Hz (how fast the drift fluctuates)
        //   stereoAmt — 0..1 inter-channel amplitude decorrelation
        //   gL, gR    — [out] gain multipliers (apply to xl, xr before mixing)
        //   creakSigL, creakSigR — [out] additive mechanical creak signal
        void next (Rng& r,
                   float amount, float rateHz, float stereoAmt,
                   double sr,
                   float& gL, float& gR,
                   float& creakSigL, float& creakSigR) noexcept
        {
            // Amplitude drift: Walker walks in [-amount/2, +amount/2] biased below 1
            const float ampL = ampWalkL.next (r, (double) rateHz,         sr) * amount * 0.5f;
            const float ampR = ampWalkR.next (r, (double) rateHz * 1.17,  sr) * amount * 0.5f * stereoAmt
                             + ampL * (1.0f - stereoAmt);

            // One-sided on purpose: drift can only duck the level, never push it
            // above the source (a worn key does not get louder than a new one).
            gL = std::clamp (1.0f + ampL, 0.5f, 1.0f);
            gR = std::clamp (1.0f + ampR, 0.5f, 1.0f);

            // Mechanical creak: Poisson bursts in the 80-400 Hz mechanical band.
            // 0.3 + 2·amount² events/s: the old 1 + 3·amount² crackled constantly
            // even at a whisper of drift.
            const float creakRate = 0.3f + 2.0f * amount * amount;
            creakSigL = creakHpL.hp (creakL.next (r, (double) creakRate,       sr, 8.0, 400.0)) * amount * 0.15f;
            creakSigR = creakHpR.hp (creakR.next (r, (double) creakRate * 1.1, sr, 8.0, 400.0)) * amount * 0.15f;
        }
    };

} // namespace overlay::retrocolor::dsp
