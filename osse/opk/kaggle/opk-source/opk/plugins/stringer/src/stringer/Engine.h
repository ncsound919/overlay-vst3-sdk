#pragma once

#include "StringerCompat.h"   // JUCE-free surface: jlimit/jmax/jmin, MathConstants, uint32

#include "AnalogCore.hpp"
#include "StringerTools.h"

#include <array>
#include <cmath>
#include <vector>

// ---------------------------------------------------------------------------
// FORMÉ engine.
//
// Signal path per instrument:
//   acoustic : waveguide string -> bridge force -> modal body bank -> capture taps
//   strat    : waveguide string -> per-pickup sensing (position comb, aperture)
//              -> coil resonance -> passive volume/tone -> cable loading
//   p bass   : as strat, split-coil halves at their own sensing positions,
//              per-fret loss profile
//
// The string is a digital waveguide: fractional delay line + loop lowpass +
// cascaded allpass dispersion (stiffness) + loop gain derived from T60.
// ---------------------------------------------------------------------------

namespace forme
{

constexpr int kMaxStrings = 6;
constexpr int kMaxVoices  = 12;
constexpr int kMaxModes   = 12;
constexpr int kDelaySize  = 8192;

inline float fastTanh (float x) noexcept
{
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

// ---------------------------------------------------------------------------
// Instrument / string setup tolerance.
//
// A real instrument is never perfectly set up. Saddles sit a little off, nut
// slots are cut by hand, and no two strings sit at quite the same height over
// the pole pieces. The audible result is that each string is a few cents off,
// a little louder or quieter, and a little brighter or duller than its
// neighbours - always the same way for a given instrument, because the cause
// is mechanical, not random per note.
//
// `setupSpread()` turns the panel state into how far from "factory perfect"
// the instrument is. It is seeded per string, so the spread is repeatable and
// offline renders match: tuning preset 0 with no extra humanisation is a
// strobe-tuned, freshly set-up instrument, i.e. exactly zero error.
// ---------------------------------------------------------------------------
struct StringTrim
{
    float cents      = 0.0f;   // static tuning error (+ = sharp)
    float level      = 1.0f;   // output trim
    float brightness = 0.0f;   // added to the string brightness (loop damping)
};

inline float setupSpread (int tuningPreset, float gauge, float humanize) noexcept
{
    // Alternate tunings mean the instrument was retuned by hand (and usually a
    // different string set), so the intonation error grows; a gauge change
    // moves every saddle a little.
    const float retune    = analog::clampf ((float) tuningPreset / 3.0f, 0.0f, 1.0f);
    const float gaugePart = analog::clampf (std::fabs (gauge - 1.0f) * 0.5f, 0.0f, 1.0f);
    const float human     = analog::clampf (humanize, 0.0f, 1.0f);

    const float spread = 0.80f * retune + 0.25f * gaugePart + 0.20f * human;
    // Quantise away float crumbs so an untouched instrument is exactly zero.
    return spread < 1.0e-6f ? 0.0f : analog::clampf (spread, 0.0f, 1.0f);
}

inline StringTrim stringTrim (int instrument, int stringIdx, int tuningPreset,
                              float gauge, float humanize) noexcept
{
    StringTrim t;
    const float spread = setupSpread (tuningPreset, gauge, humanize);
    if (spread <= 0.0f)
        return t;                                  // perfectly set up

    analog::Rng r;
    // Stable across sessions, hosts and platforms: keyed on instrument+string.
    r.seed ((juce::uint32) (instrument + 1) * 0x9E3779B9u
            ^ (juce::uint32) (stringIdx + 1) * 0x85EBCA6Bu
            ^ 0x27D4EB2Fu);

    t.cents      = r.nextGauss() * 7.5f  * spread;   // ~+/-7 cents at full spread
    t.level      = 1.0f + r.nextGauss() * 0.055f * spread;
    t.brightness = r.nextGauss() * 0.055f * spread;
    return t;
}

// ---------------------------------------------------------------------------
// Inharmonicity coefficient B of a string.
//
// Measured on the Ovation set (docs/REFERENCE_MATCH.md §9). A string's B is
// bending stiffness over tension, B = pi^2 E d^4 / (64 T L^2), so it is
// proportional to 1/L^2; since one string's pitch goes as f ~ 1/L, B ~ f^2
// *along* a string. Fitting B/f^2 per string to the five measured notes gives
// the constants below.
//
// The one independent check inside the set: the low E string open (E2,
// B = 1.38e-4) predicts the same string stopped at fret 3 (G2) at 1.95e-4
// against 1.76e-4 measured - 11 % high, i.e. the f^2 law holds well enough
// that a per-note table would be fitting the measurement noise. Stopping a
// string therefore raises B by itself: no separate fret term is needed.
//
// `stiffness` is the panel control (0..1), already carrying the string-set
// gauge factor. 0.2 + 8/3*k maps the default 0.30 to exactly the measured
// ladder and makes 0 a soft set (20 % of it) rather than an impossible
// zero-stiffness steel string.
// ---------------------------------------------------------------------------
inline float stringInharmonicity (int instrument, int stringIdx, float soundingHz,
                                  float stiffness) noexcept
{
    // B / f^2 per string, lowest string first:
    //   string 6 (low E)  E2 open     B = 1.38e-4 at  82.41 Hz -> 2.033e-8
    //   string 5 (A)      C3 fret 3   B = 1.07e-4 at 130.81 Hz -> 6.253e-9
    //   string 4 (D)      E3 fret 2   B = 4.94e-5 at 164.81 Hz -> 1.818e-9
    //   string 3 (G)      G3 open     B = 3.06e-5 at 196.00 Hz -> 7.968e-10
    // Strings 2 and 1 (B, high E) are not in the reference set; they continue
    // the log-linear trend of the four measured strings (-1.08 per string).
    static constexpr float kGuitar[6] = { 2.033e-8f, 6.253e-9f, 1.818e-9f,
                                          7.968e-10f, 2.69e-10f, 1.00e-10f };

    // Bass: guitar ladder scaled by (25.4/34)^2 for the longer scale length.
    // Unverified - no licence-clean bass reference exists (§6.6).
    static constexpr float kBass[4] = { 1.13e-8f, 3.49e-9f, 1.01e-9f, 4.45e-10f };

    const float scale = 0.2f + (8.0f / 3.0f) * juce::jlimit (0.0f, 1.0f, stiffness);
    float B;
    if (instrument == 2)
        B = kBass[juce::jlimit (0, 3, stringIdx)] * soundingHz * soundingHz * scale;
    else
        B = kGuitar[juce::jlimit (0, 5, stringIdx)] * soundingHz * soundingHz * scale;

    // Range guard: below 1e-6 the string is harmonically perfect (no design
    // needed) and above 2e-3 no stable first-order cascade can express the
    // dispersion - a string there is unplayable in any case.
    return juce::jlimit (1.0e-6f, 2.0e-3f, B);
}

struct OnePole
{
    float z = 0.0f;
    void reset() noexcept { z = 0.0f; }
    inline float lp (float x, float a) noexcept
    {
        z += a * (x - z);
        if (std::fabs (z) < 1.0e-15f) z = 0.0f;
        return z;
    }
};

struct Allpass1
{
    float a = 0.0f, x1 = 0.0f, y1 = 0.0f;

    void reset() noexcept { x1 = y1 = 0.0f; }

    inline float process (float x) noexcept
    {
        const float y = a * x + x1 - a * y1;
        x1 = x;
        y1 = y;
        if (std::fabs (y1) < 1.0e-15f) y1 = 0.0f;
        if (std::fabs (x1) < 1.0e-15f) x1 = 0.0f;
        return y;
    }

    // Low-frequency group delay of the allpass, used to keep tuning honest.
    float phaseDelay() const noexcept { return a > -0.999f ? (1.0f - a) / (1.0f + a) : 1.0f; }
};

// ---------------------------------------------------------------------------
// Dispersion: the loop's frequency-dependent delay, i.e. inharmonicity.
//
// A stiff string's partials are sharp of the harmonic series:
//
//     f_n = n * f0 * sqrt(1 + B n^2)
//
// In a waveguide that is a statement about the round-trip delay, not about
// tuning: mode n resonates where the *total* loop phase delay is n periods,
//
//     d + tau_lp(f_n) + tau_disp(f_n) = n * sr / f_n                       (1)
//
// so a string with B > 0 needs a loop delay that *falls* with frequency. For
// C3 (B = 1.07e-4) the loop is 367 samples at the fundamental and must be
// 364.2 samples at partial 12 - a differential of 2.83 samples - and 359.3 at
// partial 20 (7.6 samples). The old fixed coefficient could not express that:
// written out, one first-order allpass at a = -0.62 and 48 kHz has phase delay
//
//     4.26 samples at DC, 4.16 at 1 kHz, 4.02 at 1.6 kHz, 3.25 at 4 kHz
//
// i.e. 0.24 samples of *curvature* at 1.6 kHz - a tenth of the demand, which
// is exactly the measured 2.5-22x gap in docs/REFERENCE_MATCH.md §6.1.
//
// The structure is the tunable cascade of the standard dispersion design
// (Välimäki & Erkut, DAFx-06, "Dispersion Modeling in Waveguide Piano
// Synthesis Using Tunable Allpass Filters"; the same first-order Thiran
// allpass H(z) = (a + z^-1)/(1 + a z^-1) they use), but their coefficient
// *fit* is not used: the paper tabulates Cd(B,M) and kd(B) for the piano's
// I-key and B, and evaluated for this ladder at M = 2 those expressions return
// D = 236 .. 538 samples, i.e. a = -0.992 .. -0.996. That is piano-scale: an
// absolute DC delay of hundreds of samples, when a guitar string needs 1-6
// samples of *differential* delay. The fit does not extrapolate, so it is
// documented here and discarded.
//
// Instead the coefficient is *solved*: for each note the cost in equation (2)
// is minimised over a, offline, at prepare time (see DispersionBank).
//
//      cents_k = -(1200/ln2) * delta_k * f_k / (n * sr)                     (2)
//
// where delta_k is the residual of (1) at partial k, with the delay-line
// length d chosen to make partial 1 exact (that is what keeps tuning honest).
//
// Why one first-order stage is enough now, when 20 were estimated: the
// curvature per stage grows steeply as |a| -> 1 - at a = -0.85 it is 3.6
// samples at 1.6 kHz and at a = -0.90 it is 8.4, against 0.24 at the fixed
// -0.62 the model used to run. The old estimate of "20 stages" assumed |a|
// stayed at 0.62, i.e. that the control could not leave its default position.
//
// A least-squares allpass design (Rocchesso-Scalcon LSEE, the usual choice for
// piano) was also implemented and rejected on evidence: for these targets the
// normal equations return coefficients with poles *outside* the unit circle
// (largest pole radius 1.13-3.18 over the ladder), which a direct-form
// implementation reproduces as an exploding impulse response (measured: past
// 1e200 within 4000 samples, overflowing to inf for C3). Reflecting the poles
// back inside gives a stable filter but destroys the fit (160-280 cents). A
// first-order cascade is unconditionally stable for |a| < 1, so it is the
// design that ships.
// ---------------------------------------------------------------------------
namespace dispersion
{
    // 1200 / ln2: cents per unit of relative frequency error.
    constexpr double kCentsPerRatio = 1200.0 / 0.6931471805599453;

    /** Phase delay in samples of one first-order allpass, y = a x + x1 - a y1. */
    inline double allpassPhaseDelay (double f, double a, double sr) noexcept
    {
        const double w = juce::MathConstants<double>::twoPi * f / sr;
        if (w < 1.0e-7)
            return (1.0 - a) / (1.0 + a);
        return 1.0 - 2.0 * std::atan2 (a * std::sin (w), 1.0 + a * std::cos (w)) / w;
    }

    /** Phase delay in samples of the loop's one-pole lowpass (OnePole::lp). */
    inline double onePolePhaseDelay (double f, double damp, double sr) noexcept
    {
        const double b = 1.0 - damp;
        const double w = juce::MathConstants<double>::twoPi * f / sr;
        if (w < 1.0e-7)
            return b / juce::jmax (1.0e-3, damp);
        return std::atan2 (b * std::sin (w), 1.0 - b * std::cos (w)) / w;
    }

    /** How many partials the design fits. Twelve: that is what stays audible
        (and measurable) on a plucked string - the 12th partial of E2 is
        990 Hz, and by partial 20 the partial is 40+ dB down - so fitting
        beyond it buys inaudible accuracy at the cost of the partials that
        carry the energy. The band is also capped at 0.15*sr (7.2 kHz at
        48 kHz), because above that a plucked steel string has no usable
        partial energy left and a first-order allpass has no dispersion left to
        give: without the cap a high note's design point at partial 12 sits at
        15.8 kHz, where the demand is impossible and the minimax spends the
        audible partials trying to meet it. */
    inline int partialCount (double f0, double sr) noexcept
    {
        return (int) juce::jlimit (4.0, 12.0, std::floor (0.15 * sr / f0));
    }

    /** Solve the cascade coefficient for one note, physical B and loop damp.
        M stages share one coefficient (the paper's cascade), so one scalar is
        the whole design. Returns a in [-0.99, 0.30].

        Objective: minimise the *worst* cents error over partials 2..K. Squared
        error over a wider band was measured to be the wrong choice - the
        first-order curve can only be concave in f^2 while the stiff-string
        demand is linear in f^2, so a least-squares fit spends the middle
        partials to buy the top ones. That left partials 2..6 two to four
        cents sharp, and since measure.py fits B over the partials it can
        actually see (6-12 of them, not 20), the fitted B came out 1.4-1.8x the
        design value. Minimax over 2..12 holds the visible partials to 1.4
        cents and the measured B to within 4 % (24 % on G2, which has only six
        measurable partials). */
    inline double solveCoefficient (double f0, double B, double damp, int M, double sr) noexcept
    {
        const int K = partialCount (f0, sr);

        double f[20] {}, w[20] {}, sn[20] {}, cs[20] {}, demand[20] {}, lpf[20] {};
        for (int i = 0; i < K; ++i)
        {
            const double n = (double) (i + 1);
            f[i] = n * f0 * std::sqrt (1.0 + B * n * n);   // stiff-string partial
            w[i]      = juce::MathConstants<double>::twoPi * f[i] / sr;
            sn[i]     = std::sin (w[i]);
            cs[i]     = std::cos (w[i]);
            demand[i] = n * sr / f[i];                                  // (1), left side
            lpf[i]    = onePolePhaseDelay (f[i], damp, sr);
        }

        // Total phase delay of the M-stage cascade at partial i.
        const auto tauDisp = [&] (int i, double a) noexcept
        {
            if (w[i] < 1.0e-7)
                return (double) M * (1.0 - a) / (1.0 + a);
            return (double) M * (1.0 - 2.0 * std::atan2 (a * sn[i], 1.0 + a * cs[i]) / w[i]);
        };

        // Worst-case squared cents error over partials 2..K.
        const auto cost = [&] (double a) noexcept
        {
            const double d = demand[0] - lpf[0] - tauDisp (0, a);   // partial 1 exact
            double worst = 0.0;
            for (int i = 1; i < K; ++i)
            {
                const double delta = d + lpf[i] + tauDisp (i, a) - demand[i];
                const double cents = kCentsPerRatio * delta * f[i] / ((double) (i + 1) * sr);
                worst = juce::jmax (worst, cents * cents);
            }
            return worst;
        };

        // Golden-section over a. The cost is convex in a over the physical
        // range (verified over B = 1e-6..2e-3, damp 0.10..0.95, notes 12..108),
        // so a bracketed derivative-free search converges; 16 iterations leave
        // a to 8e-4, i.e. < 0.5 cent.
        double lo = -0.99, hi = 0.30;
        const double gr = 0.6180339887498949;
        double c1 = hi - gr * (hi - lo), c2 = lo + gr * (hi - lo);
        double f1 = cost (c1), f2 = cost (c2);
        for (int it = 0; it < 16; ++it)
        {
            if (f1 < f2) { hi = c2; c2 = c1; f2 = f1; c1 = hi - gr * (hi - lo); f1 = cost (c1); }
            else         { lo = c1; c1 = c2; f1 = f2; c2 = lo + gr * (hi - lo); f2 = cost (c2); }
        }
        return juce::jlimit (-0.99, 0.30, 0.5 * (lo + hi));
    }

    // Loop delay the design must leave for the delay line itself. Below this
    // a note is high enough (or B large enough) that the dispersion filter has
    // no room; the coefficient is then clamped, which trades a little B for a
    // working pitch instead of letting lengthFor() hit its lower limit.
    constexpr double kMinDelayLineSamples = 6.0;
}

// ---------------------------------------------------------------------------
// Per-note dispersion coefficient table.
//
// Built once in prepare() for the whole playable range, so process() and
// start() only read it. Axes, and why they are axes at all:
//
//  * note    - the design depends on the partial grid relative to sr (and on
//              the loop length n*sr/f_n), so it is per note. Stored every 3
//              semitones and interpolated: measured interpolation error over
//              3-semitone steps is 0.6 cents (the coefficient is smooth in
//              log f).
//  * B       - 10 log-spaced bands, 1e-6 .. 2e-3. Measured interpolation
//              error with linear interpolation in ln B is < 0.2 cents even at
//              a factor-of-2 band spacing, because a(ln B) is nearly linear.
//  * loop damp - the one-pole loop filter is inside the loop, so its phase
//              delay is part of (1) and it *changes B*: at damp 0.10 it
//              supplies 5.8 of the 7.6 samples that C3 partial 20 needs. This
//              axis cannot be dropped without making the instrument more
//              inharmonic the darker it is set. 6 bands, clustered at the dark
//              end where a(damp) is steep.
//  * order M - 1..3, selected by the Quality control (the old
//              `dispersionStages` behaviour, now a real resolution control).
//
// Cost: kNotes x kBands x kDampBands x kOrders = 5 940 solves, one
// golden-section each. Measured 66 ms at 48 kHz on the build machine (the
// i5-7200U in docs/REFERENCE_MATCH.md §9.7); it is prepare-time only.
// ---------------------------------------------------------------------------
class DispersionBank
{
public:
    static constexpr int kNoteLo    = 12;
    static constexpr int kNoteHi    = 108;
    static constexpr int kNoteStep  = 3;
    static constexpr int kNotes     = (kNoteHi - kNoteLo) / kNoteStep + 1;   // 33
    static constexpr int kBands     = 10;
    static constexpr int kDampBands = 6;
    static constexpr int kOrders    = 3;
    static constexpr int kCount     = kNotes * kBands * kDampBands * kOrders;

    static constexpr double kBMin = 1.0e-6;
    static constexpr double kBMax = 2.0e-3;

    // Damp grid. a(damp) is nearly flat above 0.30 (-0.7960 at 0.36 against
    // -0.7988 at 0.95) and steep below 0.15 (-0.2722 at 0.10, -0.7420 at
    // 0.15), because the one-pole loop filter's own dispersion blows up as
    // damp falls. Two of the six bands are therefore spent in 0.10..0.19.
    // Measured cost of interpolating across this axis: at most 1.9 cents of
    // extra partial error, at damp 0.40.
    static constexpr float dampAt (int i) noexcept
    {
        return i == 0 ? 0.10f : i == 1 ? 0.135f : i == 2 ? 0.19f
             : i == 3 ? 0.28f : i == 4 ? 0.45f : 0.95f;
    }

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        for (int n = 0; n < kNotes; ++n)
        {
            const double midi = (double) (kNoteLo + n * kNoteStep);
            const double f0   = 440.0 * std::pow (2.0, (midi - 69.0) / 12.0);
            for (int b = 0; b < kBands; ++b)
            {
                const double B = kBMin * std::pow (kBMax / kBMin,
                                                   (double) b / (double) (kBands - 1));
                for (int d = 0; d < kDampBands; ++d)
                {
                    const float damp = dampAt (d);
                    for (int m = 0; m < kOrders; ++m)
                        table[(size_t) index (n, b, d, m)] =
                            (float) dispersion::solveCoefficient (f0, B, damp, m + 1, sr);
                }
            }
        }
    }

    /** Coefficient for M stages at this frequency, B and loop damp.
        Clamped outside the grid; interpolated inside it. */
    float coefficient (double f0, float B, float damp, int M) const noexcept
    {
        const int m = juce::jlimit (0, kOrders - 1, M - 1);

        const double midi = 69.0 + 12.0 * std::log2 (juce::jmax (1.0e-3, f0) / 440.0);
        const double nx   = juce::jlimit (0.0, (double) (kNotes - 1),
                                          (midi - (double) kNoteLo) / (double) kNoteStep);
        const int    n0   = juce::jlimit (0, kNotes - 2, (int) std::floor (nx));
        const float  nt   = (float) juce::jlimit (0.0, 1.0, nx - (double) n0);

        const double bw = std::log ((double) juce::jlimit ((float) kBMin, (float) kBMax, B) / kBMin)
                            / std::log (kBMax / kBMin) * (double) (kBands - 1);
        const int    b0 = juce::jlimit (0, kBands - 2, (int) std::floor (bw));
        const float  bt = (float) juce::jlimit (0.0, 1.0, bw - (double) b0);

        int d0 = 0;
        while (d0 < kDampBands - 2 && damp >= dampAt (d0 + 1)) ++d0;
        const float lo = dampAt (d0), hi = dampAt (d0 + 1);
        const float dt = juce::jlimit (0.0f, 1.0f, (damp - lo) / (hi - lo));

        const float c00 = lerp2 (n0, b0, d0, dt, m), c01 = lerp2 (n0, b0 + 1, d0, dt, m);
        const float c10 = lerp2 (n0 + 1, b0, d0, dt, m), c11 = lerp2 (n0 + 1, b0 + 1, d0, dt, m);
        const float c0 = c00 + (c01 - c00) * bt;
        const float c1 = c10 + (c11 - c10) * bt;
        return c0 + (c1 - c0) * nt;
    }

    double sampleRate() const noexcept { return sr; }

private:
    static constexpr int index (int n, int b, int d, int m) noexcept
    {
        return ((n * kBands + b) * kDampBands + d) * kOrders + m;
    }

    float lerp2 (int n, int b, int d, float dt, int m) const noexcept
    {
        const float lo = table[(size_t) index (n, b, d,     m)];
        const float hi = table[(size_t) index (n, b, d + 1, m)];
        return lo + (hi - lo) * dt;
    }

    std::array<float, kCount> table {};
    double sr = 48000.0;
};

// 4-point Lagrange fractional delay.
class DelayLine
{
public:
    void prepare (int size)
    {
        n = juce::jmax (8, size);
        buf.assign ((size_t) n, 0.0f);
        w = 0;
    }

    void clear() noexcept
    {
        std::fill (buf.begin(), buf.end(), 0.0f);
        w = 0;
    }

    inline void write (float x) noexcept
    {
        buf[(size_t) w] = x;
        if (++w >= n) w = 0;
    }

    inline float read (float delaySamples) const noexcept
    {
        const float d = juce::jlimit (1.0f, (float) n - 3.0f, delaySamples);
        const int   i = (int) d;
        const float f = d - (float) i;

        const auto at = [this] (int k) noexcept
        {
            int idx = w - k;
            while (idx < 0) idx += n;
            return buf[(size_t) idx];
        };

        const float xm1 = at (i - 1);
        const float x0  = at (i);
        const float x1  = at (i + 1);
        const float x2  = at (i + 2);

        const float c0 = -f * (f - 1.0f) * (f - 2.0f) / 6.0f;
        const float c1 =  (f + 1.0f) * (f - 1.0f) * (f - 2.0f) / 2.0f;
        const float c2 = -(f + 1.0f) * f * (f - 2.0f) / 2.0f;
        const float c3 =  (f + 1.0f) * f * (f - 1.0f) / 6.0f;

        return c0 * xm1 + c1 * x0 + c2 * x1 + c3 * x2;
    }

    int size() const noexcept { return n; }

private:
    std::vector<float> buf;
    int n = 0, w = 0;
};

// Cytomic topology-preserving SVF.
struct Svf
{
    float g = 0.0f, k = 1.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
    float ic1 = 0.0f, ic2 = 0.0f;

    void set (float freqHz, float q, double sr) noexcept
    {
        const float nyq = (float) sr * 0.47f;
        const float f   = juce::jlimit (10.0f, nyq, freqHz);
        g  = std::tan (juce::MathConstants<float>::pi * f / (float) sr);
        k  = 1.0f / juce::jmax (0.05f, q);
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    void reset() noexcept { ic1 = ic2 = 0.0f; }

    inline void step (float v0, float& bp, float& lp) noexcept
    {
        const float v3 = v0 - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        if (std::fabs (ic1) < 1.0e-15f) ic1 = 0.0f;
        if (std::fabs (ic2) < 1.0e-15f) ic2 = 0.0f;
        bp = v1;
        lp = v2;
    }
};

// ---------------------------------------------------------------------------
// One vibrating string with two polarisations.
// ---------------------------------------------------------------------------
struct StringSetup
{
    float freq            = 110.0f;
    float brightness      = 0.5f;   // 0 dark .. 1 bright
    float t60             = 3.0f;
    float inharmonicity   = 0.3f;
    float targetB         = -1.0f;  // physical B; < 0 => derive from inharmonicity
    float detuneCents     = 4.0f;
    float pluckPos        = 0.14f;
    float force           = 0.6f;
    int   dispersionStages = 2;
    float extraDamping    = 0.0f;   // palm mute / dead note
    float harmonicBias    = 0.0f;  // >0 suppresses the fundamental (natural harmonic)
    float fretNoise       = 0.22f;  // fret click/buzz excitation strength (0..1)
    float glideSecs       = 0.15f;  // pitch glide time for bends/portamento
    float pickTransient   = 0.45f;  // pick/finger release click level (0..1)
    float excitationShape = 0.70f;  // 0 = displacement triangle (1/n^2), 1 = release step (1/n)

    // Per-pass amplitude loss from the body's conductance (the real part of its
    // bridge admittance) at this note's fundamental, 0..0.6. Applied as a real
    // loop gain in start(); see BodyModel::conductanceLoss(). A real loss cannot
    // retune the string, which is the whole point: only the imaginary
    // (reactive) part of the load can pull the modes, and §10.2 of
    // docs/REFERENCE_MATCH.md measures what that did.
    float bodyAbsorption = 0.0f;

    // Per-string setup trim (stringTrim()): a mechanical, not per-note, offset.
    float tuningCents     = 0.0f;   // static tuning error applied to the string
    float outputTrim      = 1.0f;   // per-string level trim
    float brightnessTrim  = 0.0f;   // per-string brightness trim

    // A sympathetic string is a real, permanently stretched string that is not
    // plucked: start() configures it and then clears the initial condition, so
    // it only ever sounds from the coupling input. Used by the always-on
    // sympathetic bank (six open strings) - it must not click on start.
    bool  silentStart     = false;
};

class StringVoice
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        for (auto& l : line) l.prepare (kDelaySize);
        reset();
    }

    /** Share the per-note dispersion table. Without one, start() solves the
        coefficient itself (same code path, ~5 us once per note: used by the
        offline tests, which build a bare StringVoice). */
    void attachDispersionBank (const DispersionBank* b) noexcept { bank = b; }

    void reset() noexcept
    {
        for (auto& l : line) l.clear();
        for (auto& a : disp) for (auto& s : a) s.reset();
        lpf[0].reset();
        lpf[1].reset();
        active = false;
        bendSemis = 0.0f;
        releaseGain = 1.0f;
        pickEnv = 0.0f;
        pickHp = 0.0f;
        lastClick = 0.0f;
        lastH = 0.0f;
        lastV = 0.0f;
    }

    bool isActive() const noexcept { return active; }

    void start (const StringSetup& s, juce::uint32 seed)
    {
        // Static setup error: this string sits a few cents off the fretboard
        // maths, exactly like a real saddle. Applied to the physical length, so
        // it also moves every harmonic, the way a real tuning error does.
        baseFreq   = s.freq * std::pow (2.0f, juce::jlimit (-50.0f, 50.0f, s.tuningCents) / 1200.0f);
        brightness = juce::jlimit (0.02f, 0.95f, s.brightness + s.brightnessTrim);
        stages     = juce::jlimit (1, 3, s.dispersionStages);
        bendSemis  = 0.0f;

        const float detuneRatio = std::pow (2.0f, s.detuneCents / 1200.0f);

        // Loop damping first: lengthFor() compensates the loop filter's phase
        // delay, so the filter must be configured before the delay is worked
        // out. Damping is a one-pole lowpass inside the loop; its loss grows
        // with frequency, which is what makes the upper partials decay first.
        // Damping coefficient vs the brightness control. Fitted so that the
        // default patch (brightness 0.52) lands at 0.60: measured against the
        // reference T60 map, which puts the 4th-6th partials' T60 within ~15 %
        // of the recording. The dark end of the control stays genuinely dark.
        const float damp = juce::jlimit (0.02f, 0.85f, 0.10f + 0.96f * brightness)
                            + 0.14f * s.extraDamping;
        dampCoef  = juce::jlimit (0.02f, 0.95f, damp);
        const float t60 = juce::jmax (0.08f, s.t60 * (1.0f - 0.92f * s.extraDamping));

        // Dispersion (stiffness): the loop delay must fall with frequency by
        // the amount B asks for. The coefficient is solved for this note's B,
        // this loop length and this loop damping (see `dispersion` above), so
        // it is *not* a fixed function of the Stiffness control any more: the
        // same control position gives a different a on every string, because
        // B itself is a property of the string (B ∝ 1/L² ∝ f², calibrated on
        // the measured Ovation ladder in PluginProcessor.cpp).
        //
        // Without a bank (offline tests) the coefficient is solved here, once
        // per note: same function, so what the tests exercise is the shipping
        // solver.
        const float B = (s.targetB > 0.0f)
                          ? s.targetB
                          // Fallback for a bare StringVoice: treat the string as
                          // the reference set's low E (B = 1.38e-4 at 82.41 Hz)
                          // and scale by f², which is how B behaves on one
                          // string of fixed gauge and tension.
                          : 1.38e-4f * (baseFreq * baseFreq) / (82.4069f * 82.4069f)
                              * (s.inharmonicity / 0.3f);

        float dispA = (bank != nullptr)
                        ? bank->coefficient ((double) baseFreq, juce::jmax (0.0f, B),
                                             dampCoef, stages)
                        : (float) dispersion::solveCoefficient ((double) baseFreq,
                                                               (double) juce::jmax (0.0f, B),
                                                               (double) dampCoef, stages, sr);

        // Keep enough delay line for the note to exist. A high note on a stiff
        // string needs more dispersion than the loop has samples; there the
        // coefficient is clamped and B falls short (documented, bounded).
        const double lpfDelay    = dispersion::onePolePhaseDelay (baseFreq, dampCoef, sr);
        const double perStageMax = ((double) sr / (double) baseFreq - lpfDelay
                                     - dispersion::kMinDelayLineSamples) / (double) stages;
        if (perStageMax <= 1.0)
            dispA = 0.0f;
        else
            dispA = juce::jmax (dispA, (float) ((1.0 - perStageMax) / (1.0 + perStageMax)));

        for (int p = 0; p < 2; ++p)
            for (int sIdx = 0; sIdx < 3; ++sIdx)
            {
                disp[p][sIdx].reset();
                disp[p][sIdx].a = (sIdx < stages) ? dispA : 0.0f;
            }

        // Loop length compensation: everything in the loop that is not the
        // delay line. Both terms are evaluated *at this note's fundamental*
        // rather than at DC, because that is the frequency whose partial has to
        // land on the note: the one-pole loop filter is already 0.008 samples
        // short of its DC delay at 130 Hz, and the cascade's phase delay at the
        // fundamental is what keeps tuning correct after the dispersion curve
        // has been bent for this B (it moves by samples between partials).
        //
        // No extra constant: the old code added a half sample "for the
        // read/write order", and with the loop measured end to end that half
        // sample is not there - it made the model 1.3 cents sharp at E2 and
        // 3.4 at G3 (measured on partial 1). Without it, four of the five
        // reference notes land within 0.3 cents.
        dispComp = (float) dispersion::onePolePhaseDelay ((double) baseFreq, dampCoef, sr)
                 + (float) stages * (float) dispersion::allpassPhaseDelay ((double) baseFreq,
                                                                          (double) dispA, sr);

        for (int p = 0; p < 2; ++p)
        {
            const float f = (p == 0) ? baseFreq : baseFreq * detuneRatio;
            delay[p] = lengthFor (f);
            lpf[p].reset();
        }

        loopGain = 0.0f;
        for (int p = 0; p < 2; ++p)
        {
            const float period = delay[p] / (float) sr;
            const float g = std::pow (10.0f, -3.0f * period / t60);
            loopGain = (p == 0) ? g : loopGain;
        }
        // The body's conductance: a real per-pass loss, which shortens T60
        // without touching the loop's phase (and therefore without retuning the
        // string). See BodyModel::conductanceLoss() / §10.
        loopGain *= 1.0f - juce::jlimit (0.0f, 0.6f, s.bodyAbsorption);

        harmonicBias = s.harmonicBias;
        releaseGain = 1.0f;
        level       = juce::jlimit (0.2f, 2.0f, s.outputTrim);
        rngState    = seed | 1u;

        excitationShape = juce::jlimit (0.0f, 1.0f, s.excitationShape);
        fillPluck (juce::jlimit (0.02f, 0.48f, s.pluckPos), juce::jlimit (0.0f, 1.0f, s.force));
        fretNoiseEnv = juce::jlimit (0.0f, 2.0f, s.fretNoise);

        // Pick / fingernail release: a broadband click lasting a couple of
        // milliseconds. Without it the excitation is a triangular displacement
        // whose spectrum falls as 1/n^2, so the attack is far darker than a
        // real pluck (measured: 0.5 kHz vs 1.6-2.8 kHz attack centroid).
        pickEnv   = juce::jlimit (0.0f, 1.0f, s.pickTransient);
        pickHp    = 0.0f;
        pickDecay = juce::jmin (0.9999f, std::exp (-1.0f / (0.0018f * (float) sr)));

        // Glide coefficient: one-pole per sample. 0 s => immediate (bend path
        // still smooths at its old 0.0016 rate).
        const float glideSecs = juce::jmax (0.0f, s.glideSecs);
        glideCoef = (glideSecs > 0.001f)
            ? juce::jlimit (0.0005f, 0.95f, 1.0f - std::exp (-1.0f / (glideSecs * (float) sr)))
            : 1.0f;

        // Sympathetic strings are never plucked. fillPluck() has already
        // written the initial condition, so clear the lines here; the string
        // then only moves when the coupling matrix drives its vertical input.
        if (s.silentStart)
        {
            for (auto& l : line) l.clear();
            pickEnv = 0.0f;
            fretNoiseEnv = 0.0f;
            lastClick = 0.0f;
            lastH = lastV = 0.0f;
        }

        active = true;
    }

    void setLevel (float l) noexcept { level = juce::jlimit (0.0f, 2.0f, l); }

    void release (float dampingScale)
    {
        releaseGain = 1.0f - juce::jlimit (0.0f, 1.0f, dampingScale) * 0.35f;
    }

    void kill() noexcept { active = false; }

    void setBend (float semitones) noexcept
    {
        bendSemis = juce::jlimit (-24.0f, 24.0f, semitones);
    }

    void retarget (float newBaseFreq, float newLevel, float glideSecs) noexcept
    {
        baseFreq = juce::jmax (20.0f, newBaseFreq);
        level = juce::jlimit (0.0f, 2.0f, newLevel);
        if (glideSecs > 0.001f)
            glideCoef = juce::jlimit (0.0005f, 0.95f, 1.0f - std::exp (-1.0f / (glideSecs * (float) sr)));
    }

    void updateBend()
    {
        if (! active) return;
        const float f = baseFreq * std::pow (2.0f, bendSemis / 12.0f);
        // Slow one-pole glide so bending does not click; glide time widens it.
        const float coef = std::max (0.0016f, glideCoef);
        for (int p = 0; p < 2; ++p)
        {
            const float target = lengthFor (f) * (p == 1 ? 1.0f : 1.0f);
            delay[p] += (target - delay[p]) * coef;
        }
    }

    inline float tick (float excitationV = 0.0f, float excitationH = 0.0f) noexcept
    {
        float out = 0.0f;

        for (int p = 0; p < 2; ++p)
        {
            // Separate external inputs for the two polarisations: the
            // sympathetic bus drives only the vertical plane (p == 0), so the
            // horizontal plane that produced the coupling signal has no path
            // back into itself. That one-way construction is what makes the
            // coupling unconditionally stable (see SympatheticCoupling).
            const float ext = (p == 0) ? excitationV : excitationH;
            float y = line[p].read (delay[p]) + ext;
            y = lpf[p].lp (y, dampCoef);

            for (int sIdx = 0; sIdx < stages; ++sIdx)
                y = disp[p][sIdx].process (y);

            if (harmonicBias > 0.0f)
                y -= harmonicBias * 0.5f * y;

            y *= loopGain * releaseGain;
            line[p].write (y);

            // Bridge wave variables, published for the sympathetic matrix and
            // for tests. They are the loop's output after loss, i.e. exactly
            // what a bridge admittance would see.
            if (p == 0) lastV = y; else lastH = y;

            out += y * (p == 0 ? 0.72f : 0.28f);
        }

        if (fretNoiseEnv > 1e-4f)
        {
            // Fret-noise burst: high-frequency buzz ramping down over ~40 ms.
            out += (nextRandom() - 0.5f) * 0.08f * fretNoiseEnv;
            fretNoiseEnv *= 0.945f;
        }

        lastClick = 0.0f;
        if (pickEnv > 1e-4f)
        {
            // Pick release click: a short burst of white noise, i.e. a flat
            // impulse. Flat matters: this is what reaches the body as a bridge
            // force and makes its air mode ring (measured 23 dB too weak while
            // the click was differentiated at +6 dB/oct, which starves the
            // bottom octave).
            const float n = nextRandom() - 0.5f;
            lastClick = n * pickEnv * kPickClickGain;
            out += lastClick;
            pickEnv *= pickDecay;
        }

        return out * level;
    }

    // Displacement sensed at a position along the string (0 = bridge, 1 = nut).
    inline float sense (float posRatio) const noexcept
    {
        const float tap = juce::jlimit (0.01f, 0.95f, posRatio) * delay[0];
        return line[0].read (juce::jmax (1.0f, delay[0] - tap));
    }

    float frequency() const noexcept { return baseFreq; }

    // Pick transient of the last tick, in the same units as tick()'s output but
    // before the voice level. The same impulse that excites the string is a
    // force at the bridge, so the caller adds it to the body input - that is
    // what makes the body's air mode ring on every note, as it does on the
    // recording (a broadband transient, not the steady string tone).
    float clickOut() const noexcept { return lastClick; }

    // Horizontal / vertical bridge wave variables from the last tick. The
    // sympathetic coupling reads the *horizontal* output of every string and
    // injects it into the *vertical* input of the others, so the transfer is
    // one-way (H -> V) and the played string's sounding path (H) never receives
    // energy back from the matrix.
    float horizontalOut() const noexcept { return lastH; }
    float verticalOut()   const noexcept { return lastV; }

    // Exposed for tests: loop gain and delay, so a regression can inspect the
    // string without re-deriving the waveguide.
    float loopGainNow() const noexcept { return loopGain; }
    float delaySamples() const noexcept { return delay[0]; }

private:
    float lengthFor (float f) const noexcept
    {
        // The loop's non-delay-line phase delays are all in `dispComp`, worked
        // out in start() against *this note's* fundamental: the half sample of
        // the read/write order, the one-pole loop filter's phase delay at the
        // fundamental (leaving it out tuned the model 6-8 cents flat), and the
        // dispersion cascade's phase delay at the fundamental after the curve
        // was bent for this B - which is the whole reason tuning survives a
        // 2.8-sample dispersion swing between partials 1 and 12.
        return juce::jlimit (4.0f, (float) kDelaySize - 8.0f, (float) sr / f - dispComp);
    }

    void fillPluck (float pos, float force)
    {
        const int N    = (int) std::round (delay[0]);
        const float amp = 0.35f * (0.15f + force);

        // Two limit cases of a plucked string's initial condition:
        //   displacement triangle      amplitude ~1/n^2  (soft finger)
        //   release step (first diff.) amplitude ~1/n    (rigid pick)
        // A real pluck is between them; the mix is what makes the attack
        // bright or round, and it is a property of the plectrum, not of the
        // string. The comb from the pluck position is common to both.
        const float p0 = juce::jlimit (0.02f, 0.48f, pos);
        const auto tri = [p0] (float t) noexcept
        {
            return (t < p0) ? (t / p0) : ((1.0f - t) / (1.0f - p0));
        };
        const float stepScale = juce::jmin (p0, 1.0f - p0);      // normalise the step to peak 1
        const float mix = juce::jlimit (0.0f, 1.0f, excitationShape);

        for (auto& l : line) l.clear();

        for (int i = 0; i < N; ++i)
        {
            const float t  = (float) i / (float) N;
            const float tm = (float) (i == 0 ? N - 1 : i - 1) / (float) N;
            const float v  = (1.0f - mix) * tri (t) + mix * (tri (t) - tri (tm)) * stepScale;
            // A little noise in the initial condition stands in for pick texture.
            const float noise = (nextRandom() - 0.5f) * 0.012f;
            line[0].write (v * amp + noise);
            line[1].write (v * amp - noise);
        }
    }

    float nextRandom() noexcept
    {
        rngState = rngState * 1664525u + 1013904223u;
        return (float) ((rngState >> 8) & 0xFFFF) / 65535.0f;
    }

    double sr = 48000.0;
    DelayLine line[2];
    Allpass1 disp[2][3];
    OnePole lpf[2];
    const DispersionBank* bank = nullptr;   // shared per-note coefficient table
    float dispComp = 0.0f;       // loop phase delay compensated in lengthFor()
    float baseFreq = 110.0f, delay[2] { 100.0f, 100.0f };
    float dampCoef = 0.4f, loopGain = 0.99f;
    float brightness = 0.5f, bendSemis = 0.0f, releaseGain = 1.0f, harmonicBias = 0.0f, level = 1.0f;
    float fretNoiseEnv = 0.0f;  // fret-noise burst envelope (per sample, decays)
    float glideCoef = 1.0f;      // per-sample portamento coefficient
    float pickEnv = 0.0f, pickHp = 0.0f, pickDecay = 0.99f;   // pick release click
    float lastClick = 0.0f;                                   // last tick's click
    float lastH = 0.0f, lastV = 0.0f;                         // bridge wave variables
    float excitationShape = 0.70f;                            // displacement..step mix
    int   stages = 2;
    bool  active = false;
    juce::uint32 rngState = 1u;

    // Pick-click level. Fitted against the reference attack centroid: with the
    // click the model lands in the measured 1.6-2.8 kHz range, without it the
    // attack sits near 0.5 kHz.
    static constexpr float kPickClickGain = 1.10f;
};

// ---------------------------------------------------------------------------
// Modal body / soundboard.
// ---------------------------------------------------------------------------
class BodyModel
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        for (auto& m : modes) m.reset();
        activeCount = 0;
    }

    void setProfile (int instrument, float resonance, float qScale, float air, int count)
    {
        static const float acoustic[kMaxModes] = {  99.7f, 190.0f, 262.0f, 372.0f, 512.0f, 688.0f,
                                                  880.0f, 1090.0f, 1360.0f, 1680.0f, 2050.0f, 2500.0f };
        static const float electric[kMaxModes] = { 180.0f, 320.0f, 470.0f, 640.0f, 820.0f, 1050.0f,
                                                  1300.0f, 1600.0f, 1950.0f, 2300.0f, 2700.0f, 3200.0f };
        static const float bass[kMaxModes] =     {  62.0f, 118.0f, 168.0f, 240.0f, 330.0f, 450.0f,
                                                   590.0f, 760.0f, 960.0f, 1200.0f, 1500.0f, 1900.0f };

        const float* table = (instrument == 0) ? acoustic : (instrument == 2 ? bass : electric);

        activeCount = juce::jlimit (1, kMaxModes, count);
        bodyGain    = (instrument == 0) ? 0.85f : (instrument == 2 ? 0.42f : 0.10f);

        for (int i = 0; i < activeCount; ++i)
        {
            float f = table[i];
            if (instrument == 0 && i == 0 && air > 0.0f)
                f *= 0.85f + 0.35f * air;   // Helmholtz air mode moves with cavity volume

            float q = juce::jmax (1.2f, (3.0f + 9.0f * qScale) * (1.0f - 0.5f * (float) i / (float) activeCount));

            // Amplitude rolls off with mode index; resonance is a macro over the bank.
            const float rolloff = 1.0f / (1.0f + 0.35f * (float) i);
            float g = resonance * rolloff / (1.0f + 0.15f * (float) i);

            // The Helmholtz/air resonance is not a soundboard mode: it is the
            // cavity breathing through the soundhole, so it is far more lightly
            // damped and radiates more than the plate modes. Measured on the
            // Ovation set, the air mode shows at -14..-19 dB in four of five
            // notes; driven like a plate mode it came out at -39 dB.
            if (instrument == 0 && i == 0)
            {
                q *= kAirModeQ;
                g *= kAirModeGain;
            }

            modes[i].set (f, q, sr);
            gains[i]    = g;
            modeFreq[i] = f;
            modeQ[i]    = q;
        }

        airGain = air * 0.7f;
    }

    void reset() noexcept { for (auto& m : modes) m.reset(); }

    inline float process (float in) noexcept
    {
        float sum = 0.0f;
        for (int i = 0; i < activeCount; ++i)
        {
            float bp, lp;
            modes[i].step (in, bp, lp);
            sum += bp * gains[i];
        }
        lastModal = sum * bodyGain;
        return in * (1.0f - 0.35f * airGain) + lastModal;
    }

    // Air (Helmholtz) mode. Q and gain were re-fitted against the reference's
    // measured body peak on each note (§10.3). The model's rendered peak came
    // out 2-6 dB low and 1-2 Hz wide: under-damped and under-radiated together.
    // Q is the lever that is actually measurable - the rendered -3 dB width
    // moves 8.8 -> 5.9 Hz over bodyQ 0.2..1.0, so the reference's 6.6 Hz
    // (notes 48/52) pins the bank at Q ~ 15. The peak *level* is set by gain,
    // but a gain increase also raises the body's skirt at G2's 98 Hz
    // fundamental and biases measure.py's p1 pick, so the gain is left at the
    // value the T60 map constrained and only Q is fitted. Measured level at
    // Q = 15.2: -16.6 dB on note 48 against the reference's -14.4.
    static constexpr float kAirModeQ    = 2.3f;   // air mode stands ~2.3x sharper
    static constexpr float kAirModeGain = 3.0f;   // and radiates ~9.5 dB hotter

    // Bridge-coupling gain: how much of the body's bridge admittance loads the
    // string. One constant, used by the absorption computation below.
    static constexpr float kCouplingGain = 0.006f;

    // Resonant part of the last output. Kept for introspection; the string is
    // no longer driven from it (that additive path retuned the string - §10).
    float modalOutput() const noexcept { return lastModal; }

    // ---------------------------------------------------------------------
    // Passive load, conductance only (docs/REFERENCE_MATCH.md §10).
    //
    // The body terminates the string at the bridge, so its input admittance is
    // what loads the string:
    //
    //     Gamma = (Z_body - Z_string) / (Z_body + Z_string)
    //           ~ 1 - 2 * Z_string * Y_body                          (|Y| small)
    //
    // The extra term is -2*Z_string*Y_body: its *real* part (conductance) takes
    // energy out of the string, its *imaginary* part (susceptance) adds phase to
    // the waveguide loop and therefore retunes it. Feeding the modal bank's
    // output back into the delay line does both, and in a waveguide the phase
    // sensitivity is extreme: a 1.2 % load per pass pulled G2's fundamental by
    // 17.5 cents and made the joint f0/B fit read B = 4.85e-4 instead of
    // 1.71e-4 (measured, §10.2). A pure delay cannot fix that, because the pull
    // is not uniform - it is concentrated on the partials sitting on a body
    // mode's flank while partials 2..6 stay put.
    //
    // So the load is applied the way a passive, non-retuning termination has to
    // be applied: as the conductance alone, i.e. a real per-pass attenuation.
    // A real loop gain cannot move a resonance (the phase condition of
    // 1 - g*exp(-jwD)*L(w) = 0 does not involve g), so f0 and B are invariant by
    // construction while the energy still leaves the string. The body's
    // *colouring* stays in the output path (BodyModel::process), which is where
    // the reference's body peaks are measured.
    //
    // `f` is the note's fundamental: the reference T60 map constrains the
    // absorption at the played note (G2 sits 4 % under the air mode and is the
    // one note the 102 Hz mode damps), and a bank with 12 modes cannot be given
    // a per-partial loss without the same phase problem. This is the one place
    // the model deliberately approximates the load as broadband.
    float conductanceLoss (float f, float coupling) const noexcept
    {
        if (coupling <= 0.0f || activeCount <= 0 || f <= 0.0f)
            return 0.0f;

        // Re(H_i) with H_i = jx / ((1 - x^2) + j x/Q):
        //   Re = (x^2 / Q) / ((1 - x^2)^2 + (x/Q)^2)   >= 0 for every mode
        double re = 0.0;
        for (int i = 0; i < activeCount; ++i)
        {
            const double fm  = juce::jmax (1.0, (double) modeFreq[i]);
            const double q   = juce::jmax (0.1, (double) modeQ[i]);
            const double x   = (double) f / fm;
            const double dr  = 1.0 - x * x;
            const double den = dr * dr + (x / q) * (x / q);
            if (den < 1.0e-12) continue;
            re += (double) gains[i] * (x * x / q) / den;
        }
        re *= (double) bodyGain;

        // One sample of hold in the coupling path (prevBodyModal) only rotates
        // the load by w at this frequency; folded in so the conductance is the
        // real part of the actual loop perturbation rather than of the bank
        // alone. At 98 Hz that is 1.2 degrees.
        //
        // The 0.5 is a CALIBRATION, not a derivation. The amplitude loss per
        // pass for the wave variable is Re(p) = k*Re(H); applied at that scale
        // the G2 fundamental measured 1.94 s against the reference's 2.53 s
        // (the additive design it replaces measured 3.0 s, and that is the state
        // the reference T60 map was fitted against). The reason the measured
        // decay is shallower than the string's own loss is that the p1 T60 is
        // measured inside the air mode's heterodyne band, so it includes the
        // body's slower ring. Half the analytic loss reproduces the measured
        // T60 the reference constrains: 3.03 s at the default coupling, 1.94 s
        // with the factor removed.
        const double w  = juce::MathConstants<double>::twoPi * (double) f / sr;
        const double loss = 0.5 * (double) kCouplingGain * (double) coupling
                              * (re * std::cos (w));
        // A passive termination cannot add energy; and a loss above 0.6 per pass
        // would make the note a click, so it is bounded rather than trusted.
        return (float) juce::jlimit (0.0, 0.6, loss);
    }

    // ---------------------------------------------------------------------
    // Bridge admittance magnitude, |Y_body(f)|, from the same modal bank.
    //
    // The sympathetic coupling uses this to weight the string-to-string matrix:
    // two strings couple through the soundboard, so the coupling strength is
    // the board's modal response at the geometric mean of their pitches, not a
    // flat constant. Only the magnitude is used (the matrix is real and
    // symmetric, i.e. reciprocal, which a passive bridge is); the phase that
    // would retune a loop is deliberately not fed anywhere.
    //
    // Same normalisation as the SVF bandpass: |H_i| = (x/Q) / sqrt((1-x^2)^2 +
    // (x/Q)^2). `gains[]` already carries the mode gain and bodyGain.
    // ---------------------------------------------------------------------
    float bridgeAdmittance (float f) const noexcept
    {
        if (activeCount <= 0 || f <= 0.0f)
            return 0.0f;

        double sum = 0.0;
        for (int i = 0; i < activeCount; ++i)
        {
            const double fm = juce::jmax (1.0, (double) modeFreq[i]);
            const double q  = juce::jmax (0.1, (double) modeQ[i]);
            const double x  = (double) f / fm;
            const double dr = 1.0 - x * x;
            const double xq = x / q;
            const double den = std::sqrt (dr * dr + xq * xq);
            if (den < 1.0e-12) continue;
            sum += (double) gains[i] * xq / den;
        }
        sum *= (double) bodyGain;
        return (float) juce::jmax (0.0, sum);
    }

private:
    Svf modes[kMaxModes];
    float gains[kMaxModes] {};
    float modeFreq[kMaxModes] {};
    float modeQ[kMaxModes] {};
    float lastModal = 0.0f;
    double sr = 48000.0;
    int activeCount = 0;
    float bodyGain = 0.5f, airGain = 0.0f;
};

// ---------------------------------------------------------------------------
// Sympathetic string coupling (docs/REFERENCE_MATCH.md §11).
//
// A naive all-to-all feedback network between strings is only conditionally
// stable: once the loop gain of the matrix reaches the strings' own loss, the
// system can grow. The construction used here cannot, because it has no return
// path. The *horizontal* polarisation of every string is measured and fed into
// the *vertical* polarisation of the others through a fixed, real, reciprocal
// matrix:
//
//     v_m[n] = sum_k G[m][k] * h_k[n-1]        G is 6x6, 0 <= G < 1
//
// There is no H <- V term anywhere in StringVoice (tick() applies the two
// inputs to two independent delay lines), so the H subsystem is autonomous and
// its own passive losses are the only thing that shapes it. Stability therefore
// does not depend on G at all: even G = 1 is a bounded feed-forward map. This
// is the same argument as the DAFx-09 guitar bridge paper's "bridge as a
// one-way radiator" model (Karjalainen/Avanzini; the body is a load, not an
// active return path), and it is why the measured 60 s soak at maximum coupling
// cannot diverge.
//
// Gains come from the existing BodyModel: two strings couple through the
// soundboard, so G[m][k] is weighted by the bank's admittance magnitude at the
// geometric mean of their pitches. The diagonal is a deliberate
// cross-polarisation term (the two planes of *one* string are coupled at the
// bridge); it feeds V from H, never H from V.
// ---------------------------------------------------------------------------
class SympatheticCoupling
{
public:
    static constexpr int kStrings = kMaxStrings;

    // Base pair coupling at amount = 1. Measured: at 0.008 the first
    // sympathetic ring sits about 35 dB under the played note and becomes
    // visible after the played note's attack, which is what a real guitar does.
    // (At 0.045 the driven strings' resonance buildup was only ~20 dB down and
    // the played note's own fundamental was reinforced: see §11's "what did not
    // work".)
    static constexpr float kPairGain     = 0.008f;
    static constexpr float kSelfCross    = 0.010f;
    static constexpr float kAdmittanceRef = 0.55f;

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        reset();
    }

    void reset() noexcept
    {
        for (int i = 0; i < kStrings; ++i) { hIn[i] = 0.0f; vIn[i] = 0.0f; }
    }

    /** Publish one string's horizontal wave variable for this sample. */
    inline void setHorizontal (int stringIdx, float h) noexcept
    {
        if (stringIdx >= 0 && stringIdx < kStrings)
            hIn[(size_t) stringIdx] = h;
    }

    /** Build the matrix from the body bank and the current open strings. */
    void setGains (const BodyModel& body,
                   const std::array<double, kMaxStrings>& openHz,
                   int nStrings, float amount) noexcept
    {
        amount = juce::jlimit (0.0f, 1.0f, amount);
        nStrings = juce::jlimit (0, kStrings, nStrings);

        const float self = juce::jlimit (0.0f, 0.9f, kSelfCross * amount);

        for (int m = 0; m < kStrings; ++m)
            for (int k = 0; k < kStrings; ++k)
            {
                float g = 0.0f;

                if (m == k)
                {
                    g = self;
                }
                else if (m < nStrings && k < nStrings
                         && openHz[(size_t) m] > 1.0 && openHz[(size_t) k] > 1.0)
                {
                    const float f = (float) std::sqrt (openHz[(size_t) m]
                                                       * openHz[(size_t) k]);
                    const float adm = body.bridgeAdmittance (f);
                    const float w   = adm / (adm + kAdmittanceRef);   // 0..1
                    g = kPairGain * amount * (0.35f + 0.65f * w);
                }

                G[(size_t) m][(size_t) k] = juce::jlimit (0.0f, 0.9f, g);
            }
    }

    /** One sample of the matrix: v = G * h. Fixed-size, no allocation. */
    inline void computeInputs() noexcept
    {
        for (int m = 0; m < kStrings; ++m)
        {
            float acc = 0.0f;
            for (int k = 0; k < kStrings; ++k)
                acc += G[(size_t) m][(size_t) k] * hIn[(size_t) k];
            vIn[(size_t) m] = acc;
        }
    }

    inline float verticalInput (int stringIdx) const noexcept
    {
        return (stringIdx >= 0 && stringIdx < kStrings) ? vIn[(size_t) stringIdx] : 0.0f;
    }

    float gain (int m, int k) const noexcept
    {
        if (m < 0 || m >= kStrings || k < 0 || k >= kStrings) return 0.0f;
        return G[(size_t) m][(size_t) k];
    }

    float maxGain() const noexcept
    {
        float mx = 0.0f;
        for (int m = 0; m < kStrings; ++m)
            for (int k = 0; k < kStrings; ++k)
                mx = juce::jmax (mx, G[(size_t) m][(size_t) k]);
        return mx;
    }

    double sampleRate() const noexcept { return sr; }

private:
    float G[kStrings][kStrings] {};
    float hIn[kStrings] {};
    float vIn[kStrings] {};
    double sr = 48000.0;
};

// ---------------------------------------------------------------------------
// 12-string course pairing (docs/REFERENCE_MATCH.md §12).
//
// A 12-string guitar has six *courses*, each carrying two strings. The physical
// convention (and the one this model uses) is:
//
//   course 1 E2 / E3   octave      course 4 B3 / B3   unison
//   course 2 A2 / A3   octave      course 5 E4 / E4   unison
//   course 3 D3 / D4   octave
//   course 4 G3 / G4   octave
//
// i.e. the four bass-side courses are octave pairs and the two treble courses
// are unison. That is what a real set of 12-string strings is, and it is what
// the reference layer does for the notes that are actually an octave pair
// (C3/E3/G3: the group region plays the high-E sample an octave up).
//
// The reference's SFZ doubles E2 and G2 at *two* octaves (it maps key 52/55 to
// ohe1 with pitch_keycenter 52 and +3 semitones, not down an octave). That is a
// limitation of a 32-sample set, not a property of the instrument; the model
// uses the physically correct +12 for those courses and §12 records the
// measurement, including that deliberate difference.
//
// Detune: +5 cents on the octave partner, taken from the reference's `tune=5`
// on the 12-string group regions and confirmed from the beat rate in §12. The
// unison courses have no reference layer (the set has no unison double), so
// they get +4 cents, a musical chorus choice, measured the same way.
// ---------------------------------------------------------------------------
struct CoursePairing
{
    bool  paired     = false;
    int   semitones  = 0;      // partner offset from the primary
    float cents      = 0.0f;   // additional deterministic detune (partner only)
    float level      = 1.0f;   // partner output trim (relative to primary)
    int   bStringIdx = 0;      // string index whose gauge sets the partner's B
};

inline CoursePairing coursePairing (int instrument, int courseIdx, int stringMode) noexcept
{
    CoursePairing p;

    // 12-string mode is a guitar feature; the 4-string bass has no courses.
    if (stringMode <= 0 || instrument == 2)
        return p;

    courseIdx = juce::jlimit (0, 5, courseIdx);
    p.paired = true;

    if (courseIdx <= 3)
    {
        p.semitones  = 12;
        p.cents      = 5.0f;
        p.level      = 0.65f;      // measured reference layer is -5..0 dB on C3/E3/G3
        p.bStringIdx = 5;          // octave strings are the thin plain strings
    }
    else
    {
        p.semitones  = 0;
        p.cents      = 4.0f;
        p.level      = 0.85f;
        p.bStringIdx = courseIdx;
    }

    return p;
}

// ---------------------------------------------------------------------------
// Magnetic pickup + cable loading.
//
// The coil is an inductor with a little self-capacitance and a lot of cable
// hanging off it, driven from a few kΩ of copper and read by the amp's input
// impedance. That is a damped series resonance:
//
//   f0 = 1 / (2*pi*sqrt(L*C))          C = coil + cable + plug
//   Z0 = sqrt(L/C)                     impedance at resonance
//   Q  = 1 / (Rs/Z0 + Z0/Rload)        Rs = copper + eddy/proximity loss
//
// so the two panel controls behave the way the hardware does: more cable
// capacitance lowers the corner, lowers the peak (Z0 falls faster than Rs) and
// shaves a little level; a lower-impedance input loads the coil down the same
// way. Rdc alone would predict a Q of 20+, which is why the AC loss term
// (eddy currents and proximity effect in the coil) carries the damping.
// ---------------------------------------------------------------------------
class PickupModel
{
public:
    static constexpr float kCoilSelfCap = 155.0e-12f;   // coil + lead dress
    static constexpr float kCableMinCap = 120.0e-12f;   // plug + short lead
    static constexpr float kCableMaxCap = 1000.0e-12f;  // extra from a long cable

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        coil.reset();
        aperture.reset();
    }

    // heightNorm      : pole-piece distance (flux + sensing aperture)
    // inductanceNorm  : 1.55 H .. 4.2 H of coil
    // cableNorm       : 0 .. 1, roughly 3 m .. 10 m of instrument cable
    // loadOhm         : what the pickup output sees (amp input || pot track)
    // seriesOhm       : extra series loss (pot wiper, switch contacts)
    void set (float heightNorm, float inductanceNorm, float cableNorm, float level,
              float coupling, float loadOhm = 1.0e6f, float seriesOhm = 0.0f)
    {
        const float ind = juce::jlimit (0.0f, 1.0f, inductanceNorm);
        const float cab = juce::jlimit (0.0f, 1.0f, cableNorm);

        // Body coupling: how much string signal enters the pickup (bridge feedback path).
        this->coupling = coupling;

        const float L = 1.55f + 2.65f * ind;
        const float C = kCoilSelfCap + kCableMinCap + kCableMaxCap * cab;

        const float f0 = juce::jlimit (500.0f, 12000.0f,
                                       1.0f / (2.0f * juce::MathConstants<float>::pi
                                               * std::sqrt (L * C)));
        const float z0 = std::sqrt (L / C);
        const float rs = 4200.0f + 2600.0f * ind + juce::jmax (0.0f, seriesOhm) + 23500.0f;
        const float rl = juce::jmax (1000.0f, loadOhm);

        // Series loss sets the peak height; the load impedance damps it too.
        const float q = juce::jlimit (0.6f, 8.0f, 1.0f / (rs / z0 + z0 / rl));

        coil.set (f0, q, sr);
        residF0 = f0;
        residQ  = q;

        // Insertion loss: the passive divider steals a little level, the cable
        // shunts a slice of the top end before the first stage ever sees it.
        loss = (rl / (rl + rs)) * (1.0f - 0.10f * cab);

        // Closer to the string: more flux, slightly more edge.
        gain  = level * (0.55f + 0.9f * heightNorm);
        drive = 1.0f + 1.4f * heightNorm;

        // Aperture averaging (sensing width) as a short box filter.
        apertureCoef = juce::jlimit (0.25f, 0.95f, 0.92f - 0.4f * heightNorm);
    }

    inline float process (float in) noexcept
    {
        const float shaped = fastTanh (in * drive) / drive;
        const float avg    = aperture.lp (shaped, apertureCoef);
        float bp, lp;
        coil.step (avg, bp, lp);
        return (lp * 0.55f + bp * 0.45f) * gain * loss * (1.0f + coupling);
    }

    void reset() noexcept { coil.reset(); aperture.reset(); }

    // Introspection for tests/telemetry.
    float resonanceHz() const noexcept { return residF0; }
    float resonanceQ() const noexcept  { return residQ; }
    float insertionLoss() const noexcept { return loss; }

private:
    Svf coil;
    OnePole aperture;
    double sr = 48000.0;
    float gain = 1.0f, drive = 1.0f, apertureCoef = 0.6f, coupling = 0.0f;
    float residF0 = 0.0f, residQ = 0.0f, loss = 1.0f;
};

struct PassiveCircuit
{
    OnePole toneLp;

    void reset() noexcept { toneLp.reset(); }

    void set (float toneNorm, float capMicroFarads, double sampleRate)
    {
        const float cap = juce::jmax (0.001f, capMicroFarads) * 1.0e-6f;
        const float r   = 2500.0f + 245000.0f * std::pow (1.0f - juce::jlimit (0.0f, 1.0f, toneNorm), 2.2f);
        const float fc  = 1.0f / (2.0f * juce::MathConstants<float>::pi * r * cap);
        const float nyq = 20000.0f;
        const float f   = juce::jlimit (220.0f, nyq, fc);
        // One-pole coefficient for a 1st order RC lowpass at the host rate.
        const float dt  = 1.0f / juce::jmax (8000.0f, (float) sampleRate);
        const float a   = juce::jlimit (0.002f, 0.999f, dt / (1.0f / (2.0f * juce::MathConstants<float>::pi * f) + dt));
        coef = a;
    }

    inline float process (float x, float volume) noexcept
    {
        const float g = std::pow (juce::jlimit (0.0f, 1.0f, volume), 2.2f);
        return toneLp.lp (x, coef) * g;
    }

    float coef = 0.5f;
};

// ---------------------------------------------------------------------------
// Amplifier / output stage.
//
// This is what a waveguide string is missing: everything between the pickup
// and the recorder. In order:
//
//   valve stage      asymmetric transfer (bias off centre) -> even harmonics
//   coupling cap     interstage DC block, so no standing flux reaches the core
//   power supply     shared rail that sags under program current and recovers
//   VCA              exponential channel gain, CV feedthrough, off isolation
//   noise floor      hiss + gated string/fret noise (only while playing)
//   transformer      LF core saturation (1/f flux), leakage-inductance HF loss
//                    and mains hum; the stage clips at the rails
//
// The transformer is deliberately last and is the piece that carries the
// "weight" at high gain: core flux integrates the voltage, so low frequencies
// saturate first, which is why a cranked amp thickens instead of just clipping
// The stage also applies its own leakage-inductance one-pole ahead of the core,
// with a lower corner than the generic model, because an instrument amp output
// transformer is smaller than a line-output transformer.
// ---------------------------------------------------------------------------
class AnalogAmpStage
{
public:
    void prepare (double sampleRate, juce::uint32 seed = 0x51ED2701u)
    {
        sr = juce::jmax (8000.0f, (float) sampleRate);

        psu.prepare (sr);
        vcaL.reset();
        vcaR.reset();

        dcCoef = std::exp (-analog::kTwoPi * 3.5f / sr);          // interstage cap
        hfCoef = 1.0f - std::exp (-analog::kTwoPi * 17500.0f / sr); // leakage L
        servoCoef = std::exp (-analog::kTwoPi * 3.0f / sr);       // output cap

        for (int c = 0; c < 2; ++c)
        {
            out[c].prepare (sr, 4.5f, 19000.0f);
            out[c].setNoise (-101.0f, c == 0 ? -117.0f : -114.0f);
            out[c].noise.seed (seed + (juce::uint32) c * 0x9E3779B9u);
        }

        finger.seed (seed ^ 0x2545F491u);
        noiseSeed = seed;
        reset();
    }

    void reset() noexcept
    {
        psu.reset();
        vcaL.reset();
        vcaR.reset();
        rail = 1.0f;
        clipFlag = false;

        for (int c = 0; c < 2; ++c)
        {
            couplingX[c] = couplingY[c] = 0.0f;
            hfZ[c] = 0.0f;
            gate[c] = 0.0f;
            servoX[c] = servoY[c] = 0.0;
            out[c].dcX = out[c].dcY = 0.0f;
            out[c].flux = 0.0f;
            out[c].hfZ = 0.0f;
            out[c].humPhase = 0.0f;
            // Reseed so a reset gives the same noise sequence again.
            out[c].noise.seed (noiseSeed + (juce::uint32) c * 0x9E3779B9u);
        }
    }

    // Block rate. inputGain already contains the user output trim, so turning
    // the output up drives the core harder instead of only playing louder.
    void setStage (float inputGain, float driveNorm, float gainCv) noexcept
    {
        inGain = juce::jlimit (0.0f, 16.0f, inputGain);
        drive  = juce::jlimit (0.0f, 1.0f, driveNorm);
        cv     = juce::jlimit (0.0f, 1.0f, gainCv);

        // Hotter stage runs further from the centre of the transfer curve.
        tubeBias = 0.08f + 0.22f * drive;
        biasTanh = analog::fastTanh (tubeBias);
        makeup   = 1.0f / std::sqrt (1.0f + 0.30f * drive);
    }

    inline void process (float inL, float inR, float& outL, float& outR) noexcept
    {
        // 1. valve stage: bias off centre, so the two half-cycles compress
        //    differently (that asymmetry is the even-harmonic family).
        const float xl = inL * inGain;
        const float xr = inR * inGain;
        const float vl = analog::fastTanh (xl + tubeBias) - biasTanh;
        const float vr = analog::fastTanh (xr + tubeBias) - biasTanh;

        // 2. interstage coupling capacitor.
        float hl = vl - couplingX[0] + dcCoef * couplingY[0];
        couplingX[0] = vl; couplingY[0] = hl;
        float hr = vr - couplingX[1] + dcCoef * couplingY[1];
        couplingX[1] = vr; couplingY[1] = hr;

        // 3. shared supply: sag tracks the program current of both channels.
        rail = psu.tick ((std::fabs (hl) + std::fabs (hr)) * 1.8f);
        const float railGain = psu.gainScale();

        // 4. exponential channel gain (AnalogVca): dB law, CV thump, finite
        //    off isolation instead of a linear envelope multiply.
        float yl = vcaL.apply (hl, cv, -94.0f) * makeup * railGain;
        float yr = vcaR.apply (hr, cv, -94.0f) * makeup * railGain;

        // 5. noise floor, gated by the playing level: a deterministic bed that
        //    only exists while the string is actually moving.
        gate[0] += 0.0012f * (std::fabs (yl) - gate[0]);
        gate[1] += 0.0012f * (std::fabs (yr) - gate[1]);
        yl += finger.nextBi() * noiseFloor * (0.10f + 0.90f * juce::jmin (1.0f, gate[0] * 8.0f));
        yr += finger.nextBi() * noiseFloor * (0.10f + 0.90f * juce::jmin (1.0f, gate[1] * 8.0f));

        // 6. leakage inductance: HF loss before the core, worse under drive.
        const float hf = hfCoef * (1.0f - 0.25f * drive);
        hfZ[0] += hf * (yl - hfZ[0]); yl = hfZ[0];
        hfZ[1] += hf * (yr - hfZ[1]); yr = hfZ[1];

        // 7. output transformer: LF core saturation, hiss, hum, supply rails.
        if (std::fabs (yl) > 1.0f || std::fabs (yr) > 1.0f)
            clipFlag = true;

        outL = out[0].process (yl, drive, sr);
        outR = out[1].process (yr, drive, sr);

        // 8. Output coupling capacitor. The secondary is AC coupled, so the
        //    residual core magnetisation (which the flux integrator holds, and
        //    which is what gives the even harmonics) never leaves as a DC
        //    offset on the converter. Double state: the offset here is only a
        //    few microvolts to start with.
        {
            const double hl2 = (double) outL - servoX[0] + (double) servoCoef * servoY[0];
            servoX[0] = (double) outL;
            servoY[0] = hl2;
            outL = (float) hl2;

            const double hr2 = (double) outR - servoX[1] + (double) servoCoef * servoY[1];
            servoX[1] = (double) outR;
            servoY[1] = hr2;
            outR = (float) hr2;
        }

        // Supply rails, last of all: the stage can never exceed them.
        auto sc = [](float x){ const float ax = std::abs(x); return ax <= 1.2f ? x : (x/ax) * (1.2f + (ax-1.2f) / (1.f + (ax-1.2f)*(ax-1.2f)) * 0.35f); };
        outL = sc (outL);
        outR = sc (outR);
    }

    float railLevel() const noexcept { return rail; }

    bool takeClip() noexcept
    {
        const bool c = clipFlag;
        clipFlag = false;
        return c;
    }

private:
    float sr = 48000.0f;
    float inGain = 1.0f, drive = 0.2f, cv = 0.8f;
    float tubeBias = 0.12f, biasTanh = 0.0f, makeup = 1.0f;
    float dcCoef = 0.9995f, hfCoef = 0.9f;

    float couplingX[2] {}, couplingY[2] {};
    float hfZ[2] {}, gate[2] {};
    double servoX[2] {}, servoY[2] {};
    float servoCoef = 0.9996f;
    float rail = 1.0f;
    bool  clipFlag = false;

    analog::PowerSupply psu;
    analog::AnalogVca  vcaL, vcaR;
    analog::OutputStage out[2];
    analog::Rng        finger;
    juce::uint32       noiseSeed = 0x51ED2701u;

    static constexpr float noiseFloor = 2.2e-5f;   // ~-93 dBFS gated bed
};

// ---------------------------------------------------------------------------
// Fretboard assignment
// ---------------------------------------------------------------------------
enum class AssignMode { automatic = 0, lowestPosition, nearestPosition, stringLocked };

struct Assignment { int stringIdx = 0; int fret = -1; };

struct Fretboard
{
    int nStrings = 6;
    int nFrets   = 22;
    std::array<double, kMaxStrings> openHz { 82.41, 110.0, 146.83, 196.0, 246.94, 329.63 };

    static double midiToHz (int note) { return 440.0 * std::pow (2.0, (note - 69) / 12.0); }

    Assignment assign (int midiNote, AssignMode mode, const std::array<int, kMaxStrings>& previous) const
    {
        Assignment best;
        float bestCost = 1.0e9f;

        for (int s = 0; s < nStrings; ++s)
        {
            // Fret for this string, from the string's open pitch.
            const int openNote = (int) std::lround (69.0 + 12.0 * std::log2 (openHz[(size_t) s] / 440.0));
            const int fret = midiNote - openNote;
            if (fret < 0 || fret > nFrets) continue;

            float cost = (float) fret;

            if (mode == AssignMode::automatic)
            {
                cost += (fret == 0) ? 0.6f : 0.0f;             // prefer stopped notes
                cost += 0.28f * (float) s;                      // prefer lower strings
            }
            else if (mode == AssignMode::lowestPosition)
            {
                cost += 0.05f * (float) s;
            }
            else if (mode == AssignMode::nearestPosition)
            {
                const int prev = previous[(size_t) s];
                if (prev >= 0)
                    cost += 1.1f * (float) std::abs (fret - prev);
                else
                    cost += 0.5f * (float) s;
            }
            else // stringLocked: keep to the string used last
            {
                const int prev = previous[(size_t) s];
                cost += (prev >= 0) ? 0.0f : 6.0f;
            }

            if (cost < bestCost)
            {
                bestCost = cost;
                best.stringIdx = s;
                best.fret = fret;
            }
        }

        return best;
    }
};

// ---------------------------------------------------------------------------
// Per-instrument tuning tables
// ---------------------------------------------------------------------------
struct TuningTable
{
    static std::array<double, kMaxStrings> openPitches (int instrument, int tuning, int capo)
    {
        std::array<double, kMaxStrings> out {};

        if (instrument == 2)
        {
            const double bass[4] = { 41.20, 55.00, 73.42, 98.00 };   // E1 A1 D2 G2
            for (int i = 0; i < 4; ++i) out[(size_t) i] = bass[i];
            for (int i = 4; i < kMaxStrings; ++i) out[(size_t) i] = 0.0;
        }
        else
        {
            const double standard[6] = { 82.41, 110.00, 146.83, 196.00, 246.94, 329.63 };
            for (int i = 0; i < 6; ++i) out[(size_t) i] = standard[i];
        }

        const int nStrings = (instrument == 2) ? 4 : 6;

        // Per-string semitone offsets: real tunings are not one uniform shift.
        int semis[kMaxStrings] = { 0, 0, 0, 0, 0, 0 };

        switch (tuning)
        {
            case 1:                                      // Drop D (lowest string down a tone)
                semis[0] = -2;
                break;
            case 2:                                      // Half step down
                for (int i = 0; i < nStrings; ++i) semis[i] = -1;
                break;
            case 3:                                      // Open G
                if (instrument == 2)
                {
                    // 4-string open G: D2 G2 D3 G3
                    semis[0] = 10; semis[1] = 10; semis[2] = 12; semis[3] = 12;
                }
                else
                {
                    // 6-string open G: D2 G2 D3 G3 B3 D4
                    semis[0] = -2; semis[1] = -2; semis[2] = 0;
                    semis[3] = 0;  semis[4] = 0; semis[5] = -2;
                }
                break;
            default:
                break;
        }

        for (int i = 0; i < nStrings; ++i)
        {
            semis[i] += capo;
            out[(size_t) i] *= std::pow (2.0, semis[i] / 12.0);
        }

        return out;
    }
};

} // namespace forme
