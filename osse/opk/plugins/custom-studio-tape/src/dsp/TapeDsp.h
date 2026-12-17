#pragma once

// Tape-machine DSP primitives, ported from
// Custom-Studio-Tape/native/Source/TapeMachine/Dsp.h.
//
// The algorithms are unchanged; only the JUCE scaffolding is replaced by
// Compat.h (buffer, smoother, RNG, scalar helpers). Everything here is
// allocation-free once prepared.

#include <array>
#include <cmath>
#include <string>
#include <vector>

#include "Compat.h"

#if defined(_MSC_VER)
    #define TAPE_RESTRICT __restrict
#else
    #define TAPE_RESTRICT __restrict__
#endif

namespace tape::dsp
{
    constexpr double kPi = juce::MathConstants<double>::pi;
    constexpr double kTwoPi = juce::MathConstants<double>::twoPi;

    inline double sinc (double x)
    {
        return std::abs (x) < 1e-12 ? 1.0 : std::sin (x) / x;
    }

    /* Modified Bessel I0, used by the Kaiser window. Series converges quickly
       for the beta values used here (<= 12). */
    inline double besselI0 (double x)
    {
        double sum = 1.0;
        double term = 1.0;
        const double halfX = x * 0.5;

        for (int m = 1; m < 48; ++m)
        {
            const double r = halfX / (double) m;
            term *= r * r;
            sum += term;

            if (term < 1e-16 * sum)
                break;
        }

        return sum;
    }

    inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }
    inline double gainToDb (double gain) { return 20.0 * std::log10 (juce::jmax (gain, 1e-12)); }

    /* Reproduce high-frequency time constant for a standard/speed pair. The
       values are the published ones (AES 17.5 us at 30 ips, IEC/CCIR 35 us at
       15 ips, NAB 50 us at 15 ips, IEC 70 us at 7.5, NAB 90 us at 7.5). */
    inline double replayTauUs (const std::string& standard, double speedIps)
    {
        if (standard == "aes")
            return 17.5;

        if (standard == "iec" || standard == "ccir")
        {
            if (speedIps >= 30.0) return 17.5;
            if (speedIps >= 15.0) return 35.0;
            if (speedIps >= 7.5)  return 70.0;
            return 140.0;
        }

        // NAB / IEC1
        if (speedIps >= 30.0) return 25.0;
        if (speedIps >= 15.0) return 50.0;
        if (speedIps >= 7.5)  return 90.0;
        return 180.0;
    }

    struct OnePoleHP
    {
        double a = 1.0, yPrev = 0.0, xPrev = 0.0;

        void setCutoff (double hz, double sr)
        {
            a = 1.0 / (1.0 + kTwoPi * hz / sr);
        }

        float process (float x)
        {
            const double y = a * (yPrev + x - xPrev);
            xPrev = x;
            yPrev = y;
            return (float) y;
        }

        void reset() { yPrev = xPrev = 0.0; }
    };

    struct OnePoleLP
    {
        double b = 1.0, y = 0.0;

        void setCutoff (double hz, double sr)
        {
            b = 1.0 - std::exp (-kTwoPi * hz / sr);
        }

        void setCoefficient (double coefficient) { b = juce::jlimit (0.0001, 1.0, coefficient); }

        float process (float x)
        {
            y += b * ((double) x - y);
            return (float) y;
        }

        void reset() { y = 0.0; }
    };

    /* A one-pole low-pass whose pole is fitted so its magnitude matches the
       analog corner at `referenceHz`. Real transformer corners sit above
       Nyquist (42 kHz at 48 kHz), where the impulse-invariant coefficient
       would read almost flat instead of the expected -0.9 dB. */
    inline double onePoleLowpassCoefficient (double fc, double sr, double referenceHz)
    {
        const double T = 1.0 / std::sqrt (1.0 + std::pow (referenceHz / juce::jmax (1.0, fc), 2.0));
        const double w = kTwoPi * referenceHz / sr;
        const double a = 1.0 - T * T;

        if (a < 1e-9)
            return 1.0 - std::exp (-kTwoPi * fc / sr);

        const double b = -2.0 + 2.0 * T * T * std::cos (w);
        const double disc = b * b - 4.0 * a * a;
        const double pole = (-b - std::sqrt (juce::jmax (0.0, disc))) / (2.0 * a);

        return juce::jlimit (0.0001, 0.9999, 1.0 - pole);
    }

    /* RBJ biquad: peaking and high-shelf are all the head/preamp stages need. */
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;

        void reset() { x1 = x2 = y1 = y2 = 0.0; }

        float process (float x)
        {
            const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1;
            x1 = x;
            y2 = y1;
            y1 = y;
            return (float) y;
        }

        void designPeaking (double hz, double q, double gainDb, double sr)
        {
            const double A = std::pow (10.0, gainDb / 40.0);
            const double w = kTwoPi * hz / sr;
            const double alpha = std::sin (w) / (2.0 * juce::jmax (0.1, q));
            const double cw = std::cos (w);
            const double a0 = 1.0 + alpha / A;

            b0 = (1.0 + alpha * A) / a0;
            b1 = (-2.0 * cw) / a0;
            b2 = (1.0 - alpha * A) / a0;

            a1 = (-2.0 * cw) / a0;
            a2 = (1.0 - alpha / A) / a0;
        }

        void designLowpass (double hz, double q, double sr)
        {
            const double w = kTwoPi * hz / sr;
            const double alpha = std::sin (w) / (2.0 * juce::jmax (0.05, q));
            const double cw = std::cos (w);
            const double a0 = 1.0 + alpha;

            b0 = ((1.0 - cw) / 2.0) / a0;
            b1 = (1.0 - cw) / a0;
            b2 = ((1.0 - cw) / 2.0) / a0;

            a1 = (-2.0 * cw) / a0;
            a2 = (1.0 - alpha) / a0;
        }

        void designHighShelf (double hz, double gainDb, double sr)
        {
            const double A = std::pow (10.0, gainDb / 40.0);
            const double w = kTwoPi * hz / sr;
            const double cw = std::cos (w);
            const double sw = std::sin (w);
            const double alpha = sw / 2.0 * std::sqrt (2.0);
            const double twoSqrtAalpha = 2.0 * std::sqrt (A) * alpha;

            const double a0 = (A + 1.0) - (A - 1.0) * cw + twoSqrtAalpha;

            b0 = A * ((A + 1.0) + (A - 1.0) * cw + twoSqrtAalpha) / a0;
            b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cw) / a0;
            b2 = A * ((A + 1.0) + (A - 1.0) * cw - twoSqrtAalpha) / a0;

            a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cw) / a0;
            a2 = ((A + 1.0) - (A - 1.0) * cw - twoSqrtAalpha) / a0;
        }
    };

    /* Asymmetric soft clip. `asym` is a small bias about the operating point:
       with 0 the curve is odd and only H3/H5 appear, which is what a biased tape
       or a push-pull stage produces; a small positive value adds the residual
       even order that survives bias-waveform and core asymmetry. It is a
       residual, not the main character: a large static offset gives an H2 floor
       that grows 1 dB per dB and is a bias fault, not tape. Divided by `drive`
       so the stage keeps unity small-signal gain: drive sets how early it bends,
       not how loud it is. */
    inline float asymTanh (float x, double drive, double asym)
    {
        const double d = juce::jmax (1e-6, drive);
        const double t = std::tanh (asym);

        // Dividing by the slope at the bias point keeps unity small-signal
        // gain: the offset only decides how H2 and H3 are weighted.
        return (float) ((std::tanh (d * (double) x + asym) - t) / (d * (1.0 - t * t)));
    }

    /* First-order ADAA for the normalized asymTanh above. The antiderivative of
       g(x) = (tanh(d*x + asym) - t) / (d*(1-t*t)) is
       G(x) = (ln(cosh(d*x + asym)) / d - t*x) / (d*(1-t*t)).
       Evaluating (G(x)-G(xPrev))/(x-xPrev) removes the discontinuity that
       point-sampled tanh creates at high curvature, which is what folds back as
       nonharmonic alias when HF-pre-emphasised material hits the stage. Falls
       back to the midpoint sample when consecutive samples are nearly identical. */
    struct AsymTanhADAA1
    {
        void reset()
        {
            xPrev = 0.0;
            fPrev = 0.0;
            dPrev = 0.0;
            asymPrev = 0.0;
            primed = false;
        }

        float process (float x, double drive, double asym)
        {
            const double d = juce::jmax (1e-6, drive);
            const double t = std::tanh (asym);
            const double denom = d * (1.0 - t * t);
            const double xCur = (double) x;

            if (! primed)
            {
                primed = true;
                xPrev = xCur;
                dPrev = d;
                asymPrev = asym;
                fPrev = antiderivative (xCur, d, t, asym);
                return (float) ((std::tanh (d * xCur + asym) - t) / denom);
            }

            // The cached antiderivative belongs to the curve it was evaluated
            // on. When drive or bias moves between blocks, recompute it at the
            // same xPrev on the new curve: otherwise (fCur - fPrev) mixes two
            // curves and a near-zero dx turns the mismatch into a huge spike.
            if (d != dPrev || asym != asymPrev)
            {
                fPrev = antiderivative (xPrev, d, t, asym);
                dPrev = d;
                asymPrev = asym;
            }

            const double dx = xCur - xPrev;

            // The antiderivative at xPrev is last sample's xCur: reuse it
            // instead of paying for the transcendental twice per sample.
            const double fCur = antiderivative (xCur, d, t, asym);
            float y;

            if (std::abs (dx) > 1.0e-6)
            {
                y = (float) ((fCur - fPrev) / (dx * denom));
            }
            else
            {
                const double xm = 0.5 * (xCur + xPrev);
                y = (float) ((std::tanh (d * xm + asym) - t) / denom);
            }

            xPrev = xCur;
            fPrev = fCur;
            return y;
        }

        double xPrev = 0.0;
        double fPrev = 0.0;
        double dPrev = 0.0;
        double asymPrev = 0.0;
        bool primed = false;

    private:
        static double antiderivative (double v, double d, double t, double asym)
        {
            const double z = d * v + asym;
            const double az = std::abs (z);

            // log(cosh z) = log1p(sinh(z)^2) / 2: sinh is accurate for small
            // z, where cosh rounds to 1 + eps and the direct log loses every
            // significant digit. The asymptotic form is used only where sinh
            // would overflow.
            double logCosh;

            if (az < 12.0)
            {
                const auto s = std::sinh (z);
                logCosh = 0.5 * std::log1p (s * s);
            }
            else
            {
                logCosh = az + std::log1p (std::exp (-2.0 * az)) - 0.69314718055994530942;
            }

            return logCosh / d - t * v;
        }
    };

    /* Smooth tanh whose fundamental compresses by exactly 1 dB when the input
       peak reaches `ceiling`. Solving (2/pi) * integral(tanh(k sin t) sin t)
       / k = 10^(-1/20) gives k = 0.712697. */
    inline double tanhCeiling (double ceiling)
    {
        return ceiling / 0.71269713;
    }

    /* Drive-independent tape-style saturator: y = A*tanh(x/A + asym), with A
       set so the fundamental compresses by 1 dB at the ceiling. `asym` is the
       oxide's residual B-H offset about the bias point after AC bias has
       averaged the loop: 0 reproduces the purely odd-order curve exactly, and a
       small positive value adds the even order that a real machine still shows
       near MOL. It must stay small - a large static offset gives a 1 dB/dB H2
       floor and makes the tape sound like a rectifier at line level.
       This is asymTanh with the same bias written as a ceiling, so the record
       amplifier and the oxide share one transfer function. */
    inline float tapeSaturate (float x, double ceiling, double asym = 0.0)
    {
        return asymTanh (x, 1.0 / juce::jmax (1e-6, tanhCeiling (ceiling)), asym);
    }

    /* Gap loss as an FIR: the ideal response is sinc(f * gap / v), so the
       kernels are designed once in the frequency domain and windowed. */
    struct GapLossFilter
    {
        std::vector<float> taps;
        std::vector<float> history;
        int pos = 0;

        void design (double gapMicrons, double speedIps, double sr, int numTaps = 129)
        {
            const int L = juce::jmax (9, numTaps | 1);
            const int M = 512;
            const double tau = (gapMicrons * 1.0e-6) / juce::jmax (0.01, speedIps * 0.0254);
            const double centre = (L - 1) / 2.0;

            std::vector<double> h ((size_t) L, 0.0);

            for (int k = 0; k < L; ++k)
            {
                double acc = 0.0;

                for (int m = 0; m < M; ++m)
                {
                    const double f = 0.5 * sr * (double) m / (double) (M - 1);
                    const double H = std::abs (sinc (kPi * f * tau));
                    const double w = (m == 0 || m == M - 1) ? 0.5 : 1.0;
                    acc += w * H * std::cos (kTwoPi * f * (k - centre) / sr);
                }

                const double hann = 0.5 - 0.5 * std::cos (kTwoPi * (double) k / (double) (L - 1));
                h[(size_t) k] = acc * hann;
            }

            double sum = 0.0;
            for (auto v : h) sum += v;
            if (std::abs (sum) < 1e-12) sum = 1.0;

            taps.assign ((size_t) L, 0.0f);
            for (int k = 0; k < L; ++k)
                taps[(size_t) k] = (float) (h[(size_t) k] / sum);

            history.assign ((size_t) L, 0.0f);
            pos = 0;
        }

        void reset() { std::fill (history.begin(), history.end(), 0.0f); pos = 0; }

        float process (float x)
        {
            if (taps.empty())
                return x;

            history[(size_t) pos] = x;
            double acc = 0.0;
            int idx = pos;

            for (size_t k = 0; k < taps.size(); ++k)
            {
                acc += taps[k] * history[(size_t) idx];
                idx = idx == 0 ? (int) taps.size() - 1 : idx - 1;
            }

            pos = pos + 1 == (int) taps.size() ? 0 : pos + 1;
            return (float) acc;
        }

        /* Group delay in samples, for latency bookkeeping. */
        int latencySamples() const { return taps.empty() ? 0 : (int) taps.size() / 2; }
    };

    /* 2x oversampler: zero-stuff, half-band interpolate, run the nonlinearity
       at the doubled rate, then low-pass and decimate. Without it a hard-driven
       stage folds its upper harmonics straight back into the audio band.

       The kernel is an odd-length (191-tap) Kaiser-windowed sinc with cutoff
       0.25 of the upsampled rate. That is a half-band filter: every even tap is
       zero except the centre. Running the full convolution on the zero-stuffed
       stream wasted most of its work, so the phases are evaluated directly.

         up:   even phase = 96 taps, odd phase = one centre tap
         down: even phase = 96 taps, odd phase = one centre tap

       The output is the same convolution as before; only the arithmetic that
       multiplies zeros is gone. 191 taps + Kaiser beta 10 gives >100 dB
       stopband rejection at 27 kHz when downsampling 96k->48k (the 9 kHz
       alias probe's 3rd harmonic), which keeps non-harmonic alias below the
       noise floor. */
    struct Oversampler2x
    {
        static constexpr int kTaps = 191;
        static constexpr int kHalfTaps = (kTaps + 1) / 2;   // even phase length
        static constexpr int kRing = 128;                  // power of two, > kHalfTaps
        static constexpr double kCutoff = 0.25;

        void design()
        {
            taps.assign ((size_t) kTaps, 0.0f);
            const double centre = (kTaps - 1) / 2.0;
            double sum = 0.0;

            // Kaiser window: beta 10 gives ~100 dB stopband attenuation, which
            // keeps nonlinear alias comfortably below the noise floor (target
            // >= 90 dB down on the 9 kHz alias probe). The previous Blackman
            // window leaked at ~-58 dB and left audible/measureable inharmonic
            // alias even at 8x oversampling.
            constexpr double kKaiserBeta = 10.0;
            const double invDenom = 1.0 / besselI0 (kKaiserBeta);

            for (int k = 0; k < kTaps; ++k)
            {
                const double t = (double) k - centre;
                // Ideal lowpass with unity DC gain, windowed by Kaiser.
                const double s = 2.0 * kCutoff * sinc (kTwoPi * kCutoff * t);

                const double x = (double) k / centre - 1.0;
                const double w = besselI0 (kKaiserBeta * std::sqrt (juce::jmax (0.0, 1.0 - x * x))) * invDenom;

                taps[(size_t) k] = (float) (s * w);
                sum += taps[(size_t) k];
            }

            for (auto& t : taps)
                t = (float) (t / juce::jmax (1e-9, sum));

            // Split the half-band kernel into its two phases. The odd phase has
            // a single non-zero tap (the centre); keep its value and index so
            // the per-sample path does not have to walk 47 zeros.
            evenTaps.assign ((size_t) kHalfTaps, 0.0f);

            for (int i = 0; i < kHalfTaps; ++i)
                evenTaps[(size_t) i] = taps[(size_t) (2 * i)];

            // dot() reads the history forward, so the kernel is stored reversed.
            evenTapsRev.assign ((size_t) kHalfTaps, 0.0f);

            for (int i = 0; i < kHalfTaps; ++i)
                evenTapsRev[(size_t) i] = evenTaps[(size_t) (kHalfTaps - 1 - i)];

            oddCentre = 0.0f;
            oddCentreIndex = (kTaps - 1) / 4;
            float largest = 0.0f;

            for (int i = 0; i < kHalfTaps - 1; ++i)
            {
                const auto v = std::abs (taps[(size_t) (2 * i + 1)]);

                if (v > largest)
                {
                    largest = v;
                    oddCentre = taps[(size_t) (2 * i + 1)];
                    oddCentreIndex = i;
                }
            }

            reset();
        }

        void reset()
        {
            // The history is stored twice (see dot()) so the convolution can
            // read a contiguous ascending window without wrapping.
            inputHist.assign ((size_t) (2 * kRing), 0.0f);
            evenHist.assign ((size_t) (2 * kRing), 0.0f);
            oddHist.assign ((size_t) (2 * kRing), 0.0f);
            head = 0;
        }

        template <typename Fn>
        float process (float x, Fn&& nonlinearity)
        {
            if (evenTaps.empty())
                return x;

            inputHist[(size_t) head] = x;
            inputHist[(size_t) (head + kRing)] = x;

            // Interpolate the two high-rate phases.
            const auto even = dot (evenTapsRev.data(),
                                   inputHist.data() + kRing + head - (kHalfTaps - 1));

            const double odd = (double) oddCentre
                * inputHist[(size_t) (kRing + head - oddCentreIndex)];

            // Zero-stuffing halves the level; the filter's DC gain is unity.
            const auto na = nonlinearity ((float) (even * 2.0));
            const auto nb = nonlinearity ((float) (odd * 2.0));

            evenHist[(size_t) head] = na;
            evenHist[(size_t) (head + kRing)] = na;
            oddHist[(size_t) head] = nb;
            oddHist[(size_t) (head + kRing)] = nb;

            // Decimate: the output at this base-rate sample is
            //   sum_j h[2j] * even[n-j] + sum_j h[2j+1] * odd[n-1-j].
            // Writing the new phases before the dots is what makes the even
            // term use even[n] instead of a stale ring value.
            const auto downEven = dot (evenTapsRev.data(),
                                       evenHist.data() + kRing + head - (kHalfTaps - 1));

            const double downOdd = (double) oddCentre
                * oddHist[(size_t) (kRing + head - 1 - oddCentreIndex)];

            head = (head + 1) & (kRing - 1);

            return (float) (downEven + downOdd);
        }

    private:
        /* Eight independent float accumulators: the products are tiny (float
           coefficients and history), and the eight partial sums are combined
           pairwise. The kernel is reversed at design time so this loop reads
           forward through both arrays and can vectorise. */
        static float dot (const float* TAPE_RESTRICT kernelRev,
                          const float* TAPE_RESTRICT history)
        {
            float a0 = 0.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
            float a4 = 0.0f, a5 = 0.0f, a6 = 0.0f, a7 = 0.0f;
            int i = 0;

            for (; i + 7 < kHalfTaps; i += 8)
            {
                a0 += kernelRev[i]     * history[i];
                a1 += kernelRev[i + 1] * history[i + 1];
                a2 += kernelRev[i + 2] * history[i + 2];
                a3 += kernelRev[i + 3] * history[i + 3];
                a4 += kernelRev[i + 4] * history[i + 4];
                a5 += kernelRev[i + 5] * history[i + 5];
                a6 += kernelRev[i + 6] * history[i + 6];
                a7 += kernelRev[i + 7] * history[i + 7];
            }

            for (; i < kHalfTaps; ++i)
                a0 += kernelRev[i] * history[i];

            return ((a0 + a1) + (a2 + a3)) + ((a4 + a5) + (a6 + a7));
        }

        std::vector<float> taps, evenTaps, evenTapsRev;
        std::vector<float> inputHist, evenHist, oddHist;
        int head = 0;
        float oddCentre = 0.0f;
        int oddCentreIndex = (kTaps - 1) / 4;
    };

    /* 2x/4x/8x/16x by cascading 2x stages: each stage halves the band, so
       harmonics up to `factor` times Nyquist are computed before they can fold. */
    struct Oversampler
    {
        void prepare (int requestedFactor)
        {
            stages = requestedFactor >= 16 ? 4
                   : requestedFactor >= 8  ? 3
                   : requestedFactor >= 4  ? 2 : 1;

            for (auto& s : blocks)
                s.design();
        }

        void reset()
        {
            for (auto& s : blocks)
                s.reset();
        }

        int stageCount() const { return stages; }

        /* Group delay in base-rate samples. The first 2x block costs halfTaps
           at the base rate; every following block runs at twice the rate of the
           one before it, so its delay halves when referred to the base rate. */
        int latencySamples() const
        {
            const double halfTaps = (Oversampler2x::kTaps - 1) * 0.5;
            double delay = 0.0;
            double rate = 1.0;

            for (int i = 0; i < stages; ++i)
            {
                delay += halfTaps / rate;
                rate *= 2.0;
            }

            return (int) std::lround (delay);
        }

        template <typename Fn>
        float process (float x, Fn&& nonlinearity)
        {
            if (stages <= 1)
                return blocks[0].process (x, nonlinearity);

            if (stages == 2)
                return blocks[0].process (x, [this, &nonlinearity] (float a)
                {
                    return blocks[1].process (a, nonlinearity);
                });

            if (stages == 3)
                return blocks[0].process (x, [this, &nonlinearity] (float a)
                {
                    return blocks[1].process (a, [this, &nonlinearity] (float b)
                    {
                        return blocks[2].process (b, nonlinearity);
                    });
                });

            return blocks[0].process (x, [this, &nonlinearity] (float a)
            {
                return blocks[1].process (a, [this, &nonlinearity] (float b)
                {
                    return blocks[2].process (b, [this, &nonlinearity] (float c)
                    {
                        return blocks[3].process (c, nonlinearity);
                    });
                });
            });
        }

    private:
        std::array<Oversampler2x, 4> blocks;
        int stages = 2;
    };

    /* Block-rate one-pole smoother. Automation moves a continuous control once
       per block; jumping the derived gain or drive at the block boundary clicks.
       This reaches ~63% of a step in the time constant and is cheap enough to
       run once per block. */
    struct BlockSmoother
    {
        double value = 0.0;
        double coefficient = 1.0;

        void prepare (double sampleRate, int blockSize, double seconds = 0.02)
        {
            const auto n = (double) juce::jmax (1, blockSize);
            coefficient = 1.0 - std::exp (-n / (juce::jmax (0.001, seconds) * sampleRate));
        }

        void reset (double v) { value = v; }

        double next (double target)
        {
            value += coefficient * (target - value);
            return value;
        }
    };

    /* White / pink / brown noise at a target wideband RMS, in dBFS. */
    struct NoiseGen
    {
        juce::Random rng;
        double b0 = 0, b1 = 0, b2 = 0;   // pink filter state
        double brownState = 0;

        void seed (juce::int64 s) { rng.setSeed (s); }

        float next (const std::string& colour, double rmsGain)
        {
            const double white = rng.nextDouble() * 2.0 - 1.0;
            double v = white;

            if (colour == "pink")
            {
                // Paul Kellet's economy pink filter
                b0 = 0.99765 * b0 + white * 0.0990460;
                b1 = 0.96300 * b1 + white * 0.2965164;
                b2 = 0.57000 * b2 + white * 1.0526913;
                v = (b0 + b1 + b2 + white * 0.1848) * 0.25;
            }
            else if (colour == "brown")
            {
                brownState = juce::jlimit (-1.0, 1.0, brownState * 0.995 + white * 0.08);
                v = brownState;
            }

            return (float) (v * rmsGain * std::sqrt (3.0));
        }

        void reset() { b0 = b1 = b2 = brownState = 0.0; }
    };
} // namespace tape::dsp
