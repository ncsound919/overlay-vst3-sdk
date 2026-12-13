#pragma once
// Oversampled saturation stage: Kaiser-windowed halfband FIR up/down samplers
// (linear phase, so latency is an exact integer) around a memoryless/near-
// memoryless waveshaper.
//
// Curves are hand-tuned waveshapers. They are NOT measurements or circuit
// models of any hardware.
//
// Latency: 2x = 33 samples, 4x = 38 samples at the base rate (see
// latencySamples()). Report it to the host.

#include "Svf.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace dyneq {

namespace detail {
inline double besselI0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 60; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
    }
    return sum;
}

// Halfband lowpass (cutoff = fs/4), length N = 4M+3, Kaiser window.
// h[c] = 0.5, h[j] = 0 whenever (j - c) is even and j != c. DC gain 1.
inline std::vector<double> designHalfband(int taps, double beta) {
    std::vector<double> h(static_cast<size_t>(taps), 0.0);
    const int c = (taps - 1) / 2;
    const double i0b = besselI0(beta);
    for (int j = 0; j < taps; ++j) {
        const int k = j - c;
        double v;
        if (k == 0) v = 0.5;
        else if (k % 2 == 0) v = 0.0;
        else v = std::sin(kPi * k / 2.0) / (kPi * k);
        const double r = static_cast<double>(k) / c;
        const double w = besselI0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0b;
        h[static_cast<size_t>(j)] = v * w;
    }
    // Normalise DC gain to exactly 1 (centre stays 0.5 by symmetry of the rest).
    double sum = 0.0;
    for (double v : h) sum += v;
    for (double& v : h) v /= sum;
    return h;
}
} // namespace detail

// One 2x stage (up and down halves keep separate state).
class HalfbandStage {
public:
    void prepare(int taps, double beta) {
        taps_ = taps;
        c_ = (taps - 1) / 2;
        h_ = detail::designHalfband(taps, beta);
        // taps at even j are the non-zero ones (j - c odd), plus centre.
        evenH_.clear();
        for (int j = 0; j < taps; j += 2) evenH_.push_back(h_[static_cast<size_t>(j)]);
        hc_ = h_[static_cast<size_t>(c_)];
        len_ = static_cast<int>(evenH_.size()); // = 2M+2
        upBuf_.assign(static_cast<size_t>(len_), 0.0);
        dnE_.assign(static_cast<size_t>(len_), 0.0);
        dnO_.assign(static_cast<size_t>((c_ + 1) / 2 + 1), 0.0);
        upW_ = dnW_ = dnOW_ = 0;
    }
    void reset() {
        std::fill(upBuf_.begin(), upBuf_.end(), 0.0);
        std::fill(dnE_.begin(), dnE_.end(), 0.0);
        std::fill(dnO_.begin(), dnO_.end(), 0.0);
        upW_ = dnW_ = dnOW_ = 0;
    }
    // Delay of one up OR one down pass, in samples at the HIGH rate.
    int delayHigh() const { return c_; }

    // x[n] -> y[2n], y[2n+1] (gain compensated).
    inline void up(double x, double& y0, double& y1) {
        upBuf_[static_cast<size_t>(upW_)] = x;
        double acc = 0.0;
        int idx = upW_;
        for (int k = 0; k < len_; ++k) { // x[n-k] * h[2k]
            acc += evenH_[static_cast<size_t>(k)] * upBuf_[static_cast<size_t>(idx)];
            if (--idx < 0) idx = len_ - 1;
        }
        y0 = 2.0 * acc;
        const int m = (c_ - 1) / 2; // x[n - m]
        int r = upW_ - m;
        if (r < 0) r += len_;
        // 2x compensation: the ideal odd-phase output is 2*h[c]*x[n-m].
        y1 = 2.0 * hc_ * upBuf_[static_cast<size_t>(r)];
        if (++upW_ == len_) upW_ = 0;
    }

    // u[2n], u[2n+1] -> out[n].
    inline double down(double u0, double u1) {
        dnE_[static_cast<size_t>(dnW_)] = u0;
        const int ol = static_cast<int>(dnO_.size());
        dnO_[static_cast<size_t>(dnOW_)] = u1;
        double acc = 0.0;
        int idx = dnW_;
        for (int k = 0; k < len_; ++k) { // e[n-k] * h[2k]
            acc += evenH_[static_cast<size_t>(k)] * dnE_[static_cast<size_t>(idx)];
            if (--idx < 0) idx = len_ - 1;
        }
        const int d = (c_ + 1) / 2; // o[n - d] * h[c]
        int r = dnOW_ - d;
        if (r < 0) r += ol;
        acc += hc_ * dnO_[static_cast<size_t>(r)];
        if (++dnW_ == len_) dnW_ = 0;
        if (++dnOW_ == ol) dnOW_ = 0;
        return acc;
    }

private:
    int taps_ = 0, c_ = 0, len_ = 0, upW_ = 0, dnW_ = 0, dnOW_ = 0;
    double hc_ = 0.5;
    std::vector<double> h_, evenH_, upBuf_, dnE_, dnO_;
};

// ----------------------------------------------------------------------------
enum class SatMode { Clean, Console, Tube, Transformer };

struct SatParams {
    SatMode mode = SatMode::Console;
    int oversample = 4;     // 1, 2 or 4
    double driveDb = 12.0;  // pre-gain into the curve, small-signal gain stays 1
    double mix = 1.0;       // 0..1 wet, dry is latency-aligned
};

class OversampledSaturator {
public:
    static constexpr int kMaxChannels = 2;

    void prepare(double sampleRate, int numChannels) {
        fs_ = sampleRate;
        numCh_ = std::clamp(numChannels, 1, kMaxChannels);
        for (int c = 0; c < kMaxChannels; ++c) {
            ch_[c].a.prepare(67, 7.86); // base <-> 2x: 80 dB, passband ~0.85 Nyquist
            ch_[c].b.prepare(19, 7.86); // 2x <-> 4x
        }
        // Preallocate the dry-alignment ring for the worst case (4x). Switching
        // oversampling at runtime then only changes the logical latency; the
        // audio thread never touches container storage.
        const int cA = ch_[0].a.delayHigh(), cB = ch_[0].b.delayHigh();
        const int maxLatency = (4 * cA + 2 * cB + 2) / 4;
        dry_.assign(static_cast<size_t>(numCh_), std::vector<float>(static_cast<size_t>(maxLatency + 1), 0.0f));
        dryW_ = 0;
        lastLatency_ = -1;
        setParams(params_);
    }

    void setParams(const SatParams& p) {
        params_ = p;
        const int os = (p.oversample >= 4) ? 4 : (p.oversample >= 2 ? 2 : 1);
        params_.oversample = os;
        params_.mix = std::clamp(p.mix, 0.0, 1.0);
        if (os != lastOs_) {
            // The halfband history belongs to the old rate: reusing it clicks
            // and leaves the 4x pad misaligned.
            lastOs_ = os;
            for (auto& c : ch_) {
                c.a.reset(); c.b.reset();
                c.pad[0] = c.pad[1] = 0.0;
            }
        }
        drive_ = std::pow(10.0, p.driveDb / 20.0);
        const double fsHi = fs_ * os;
        dcCoef_ = std::exp(-2.0 * kPi * 8.0 / fsHi);          // 8 Hz DC blocker
        loCoef_ = 1.0 - std::exp(-2.0 * kPi * 150.0 / fsHi);   // transformer LF split
        const double tb = std::tanh(kBias * drive_);
        tubeNorm_ = 1.0 / (drive_ * (1.0 - tb * tb));
        tubeOff_ = tb;
        // total latency in base-rate samples
        const int cA = ch_[0].a.delayHigh(), cB = ch_[0].b.delayHigh();
        latency_ = (os == 1) ? 0 : (os == 2 ? cA : (4 * cA + 2 * cB + 2) / 4);
        // The ring is preallocated for the maximum; on a latency change only
        // the write position and stale content are reset.
        if (latency_ != lastLatency_) {
            lastLatency_ = latency_;
            for (auto& d : dry_) std::fill(d.begin(), d.end(), 0.0f);
            dryW_ = 0;
        }
    }

    int latencySamples() const { return latency_; }

    void reset() {
        for (auto& c : ch_) {
            c.a.reset(); c.b.reset();
            c.dcX = c.dcY = c.lo = 0.0;
            c.pad[0] = c.pad[1] = 0.0;
        }
        for (auto& d : dry_) std::fill(d.begin(), d.end(), 0.0f);
        dryW_ = 0;
    }

    void process(float* const* audio, int n) {
        const int os = params_.oversample;
        const double mix = params_.mix;
        for (int i = 0; i < n; ++i) {
            for (int c = 0; c < numCh_; ++c) {
                Chan& ch = ch_[c];
                const double x = audio[c][i];
                double wet;
                if (os == 1) {
                    wet = shape(ch, x);
                } else if (os == 2) {
                    double u0, u1;
                    ch.a.up(x, u0, u1);
                    wet = ch.a.down(shape(ch, u0), shape(ch, u1));
                } else {
                    double h0, h1;
                    ch.a.up(x, h0, h1);
                    double q[4];
                    ch.b.up(h0, q[0], q[1]);
                    ch.b.up(h1, q[2], q[3]);
                    for (double& v : q) v = shape(ch, v);
                    // 2-sample pad at 4x keeps total latency an integer in base samples.
                    const double s[4] = {ch.pad[0], ch.pad[1], q[0], q[1]};
                    ch.pad[0] = q[2]; ch.pad[1] = q[3];
                    const double m0 = ch.b.down(s[0], s[1]);
                    const double m1 = ch.b.down(s[2], s[3]);
                    wet = ch.a.down(m0, m1);
                }
                // dry path aligned to the wet latency
                auto& d = dry_[static_cast<size_t>(c)];
                d[static_cast<size_t>(dryW_)] = static_cast<float>(x);
                int r = dryW_ - latency_;
                if (r < 0) r += latency_ + 1;
                const double dry = d[static_cast<size_t>(r)];
                audio[c][i] = static_cast<float>(mix * wet + (1.0 - mix) * dry);
            }
            if (++dryW_ == latency_ + 1) dryW_ = 0;
        }
    }

private:
    static constexpr double kBias = 0.35;

    struct Chan {
        HalfbandStage a, b;
        double dcX = 0, dcY = 0, lo = 0;
        double pad[2] = {0, 0};
    };

    inline double shape(Chan& ch, double x) {
        switch (params_.mode) {
        case SatMode::Clean:
            return x;
        case SatMode::Console: // odd harmonics
            return std::tanh(drive_ * x) / drive_;
        case SatMode::Tube: { // asymmetric -> even harmonics, DC removed
            // The slope-normalised asymmetric curve is not bounded on the
            // negative side: at 24 dB drive it can reach thousands of times
            // full scale. tanh keeps the unity small-signal slope but bounds
            // the output to +/-1.
            const double y = std::tanh((std::tanh(drive_ * (x + kBias)) - tubeOff_) * tubeNorm_);
            const double o = y - ch.dcX + dcCoef_ * ch.dcY;
            ch.dcX = y;
            ch.dcY = o;
            return o;
        }
        case SatMode::Transformer: { // low band saturates, highs pass
            ch.lo += loCoef_ * (x - ch.lo);
            const double hi = x - ch.lo;
            return hi + std::tanh(2.0 * drive_ * ch.lo) / (2.0 * drive_);
        }
        }
        return x;
    }

    SatParams params_;
    Chan ch_[kMaxChannels];
    std::vector<std::vector<float>> dry_;
    double fs_ = 48000.0, drive_ = 4.0, dcCoef_ = 0.999, loCoef_ = 0.02, tubeNorm_ = 1.0, tubeOff_ = 0.0;
    int numCh_ = 1, latency_ = 0, lastLatency_ = -1, lastOs_ = -1, dryW_ = 0;
};

} // namespace dyneq
