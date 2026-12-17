#pragma once

// Polyphase halfband FIR up/down sampler (one 2x stage), used by the preamp's
// 4x oversampled non-linear section.
//
// Adopted from the fleet's JUCE-free dyneq iteration:
//   plugins/overlay-channel-strip/src/dyneq/OversampledSaturator.h
//   (sha256 8991E67C38F56D1531438AB65D8D0E3B58864CD2CB0782FDB9FFE74D7A5772D0)
// The Kaiser-windowed halfband design and the polyphase up/down structure are
// kept verbatim; only the surrounding saturator was dropped.
//
// Latency: one up pass plus one down pass, each `(taps - 1) / 2` samples at the
// high rate.

#include <algorithm>
#include <cmath>
#include <vector>

namespace vocalprep {

namespace halfband_detail {

inline constexpr double kPi = 3.14159265358979323846;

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
        if (k == 0)
            v = 0.5;
        else if (k % 2 == 0)
            v = 0.0;
        else
            v = std::sin(kPi * k / 2.0) / (kPi * k);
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

} // namespace halfband_detail

// One 2x stage (up and down halves keep separate state).
class HalfbandStage {
  public:
    void prepare(int taps, double beta) {
        taps_ = taps;
        c_ = (taps - 1) / 2;
        h_ = halfband_detail::designHalfband(taps, beta);
        // taps at even j are the non-zero ones (j - c odd), plus centre.
        evenH_.clear();
        for (int j = 0; j < taps; j += 2) evenH_.push_back(h_[static_cast<size_t>(j)]);
        hc_ = h_[static_cast<size_t>(c_)];
        len_ = static_cast<int>(evenH_.size()); // = 2M+2
        ol_ = (c_ + 1) / 2 + 1;
        // The history buffers are mirrored (value written twice, one length
        // apart), so the dot-product window is contiguous backwards and the
        // inner loops need no wrap-around branch.
        upBuf_.assign(static_cast<size_t>(2 * len_), 0.0);
        dnE_.assign(static_cast<size_t>(2 * len_), 0.0);
        dnO_.assign(static_cast<size_t>(2 * ol_), 0.0);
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

    // False until prepare() has sized the state.
    bool ready() const { return len_ > 0; }

    // x[n] -> y[2n], y[2n+1] (gain compensated).
    inline void up(double x, double& y0, double& y1) {
        upBuf_[static_cast<size_t>(upW_)] = x;
        upBuf_[static_cast<size_t>(upW_ + len_)] = x;
        // x[n], x[n-1], ... without wrapping. Unrolled 8x while keeping the
        // exact summation order of the scalar loop.
        const double* history = upBuf_.data() + upW_ + len_;
        const double* h = evenH_.data();
        double acc = 0.0;
        int k = 0;
        for (; k + 7 < len_; k += 8) {
            const double* hk = h + k;
            const double* p = history - k;
            acc += hk[0] * p[0];
            acc += hk[1] * p[-1];
            acc += hk[2] * p[-2];
            acc += hk[3] * p[-3];
            acc += hk[4] * p[-4];
            acc += hk[5] * p[-5];
            acc += hk[6] * p[-6];
            acc += hk[7] * p[-7];
        }
        for (; k < len_; ++k) { // x[n-k] * h[2k]
            acc += h[k] * history[-k];
        }
        y0 = 2.0 * acc;
        const int m = (c_ - 1) / 2; // x[n - m]
        // 2x compensation: the ideal odd-phase output is 2*h[c]*x[n-m].
        y1 = 2.0 * hc_ * history[-m];
        if (++upW_ == len_) upW_ = 0;
    }

    // u[2n], u[2n+1] -> out[n].
    inline double down(double u0, double u1) {
        dnE_[static_cast<size_t>(dnW_)] = u0;
        dnE_[static_cast<size_t>(dnW_ + len_)] = u0;
        dnO_[static_cast<size_t>(dnOW_)] = u1;
        dnO_[static_cast<size_t>(dnOW_ + ol_)] = u1;
        const double* history = dnE_.data() + dnW_ + len_;
        const double* h = evenH_.data();
        double acc = 0.0;
        int k = 0;
        for (; k + 7 < len_; k += 8) {
            const double* hk = h + k;
            const double* p = history - k;
            acc += hk[0] * p[0];
            acc += hk[1] * p[-1];
            acc += hk[2] * p[-2];
            acc += hk[3] * p[-3];
            acc += hk[4] * p[-4];
            acc += hk[5] * p[-5];
            acc += hk[6] * p[-6];
            acc += hk[7] * p[-7];
        }
        for (; k < len_; ++k) { // e[n-k] * h[2k]
            acc += h[k] * history[-k];
        }
        const int d = (c_ + 1) / 2; // o[n - d] * h[c]
        acc += hc_ * dnO_[static_cast<size_t>(dnOW_ + ol_ - d)];
        if (++dnW_ == len_) dnW_ = 0;
        if (++dnOW_ == ol_) dnOW_ = 0;
        return acc;
    }

  private:
    int taps_ = 0, c_ = 0, len_ = 0, ol_ = 0, upW_ = 0, dnW_ = 0, dnOW_ = 0;
    double hc_ = 0.5;
    std::vector<double> h_, evenH_, upBuf_, dnE_, dnO_;
};

// Fixed 4x oversampler for one channel: two cascaded 2x stages plus the
// 2-sample pad that keeps the round-trip latency an integer in base samples.
class Oversampler4x {
  public:
    void prepare() {
        a_.prepare(67, 7.86); // base <-> 2x: 80 dB, passband ~0.85 Nyquist
        b_.prepare(19, 7.86); // 2x <-> 4x
        pad_[0] = pad_[1] = 0.0;
    }

    void reset() {
        a_.reset();
        b_.reset();
        pad_[0] = pad_[1] = 0.0;
    }

    // Round-trip latency in base-rate samples.
    int latencySamples() const {
        return (4 * a_.delayHigh() + 2 * b_.delayHigh() + 2) / 4;
    }

    // Upsamples one base-rate sample to four, hands them to `shape`, and
    // returns the downsampled result.
    template <typename Shape>
    inline float process(float x, Shape&& shape) {
        if (!a_.ready() || !b_.ready()) return x; // prepare() not called yet

        double h0, h1;
        a_.up(static_cast<double>(x), h0, h1);

        double q[4];
        b_.up(h0, q[0], q[1]);
        b_.up(h1, q[2], q[3]);
        for (double& v : q) v = shape(v);

        // 2-sample pad at 4x keeps total latency an integer in base samples.
        const double s[4] = {pad_[0], pad_[1], q[0], q[1]};
        pad_[0] = q[2];
        pad_[1] = q[3];

        const double m0 = b_.down(s[0], s[1]);
        const double m1 = b_.down(s[2], s[3]);
        return static_cast<float>(a_.down(m0, m1));
    }

    // Block form for models that shape a whole buffer at the high rate.
    // upBlock writes the 4x signal; downBlock applies the same 2-sample pad
    // and decimation as process(), so the pair keeps the fixed latency.
    void upBlock(const float* x, float* y, int n) {
        for (int i = 0; i < n; ++i) {
            double h0, h1;
            a_.up(static_cast<double>(x[i]), h0, h1);
            double q[4];
            b_.up(h0, q[0], q[1]);
            b_.up(h1, q[2], q[3]);
            y[4 * i + 0] = static_cast<float>(q[0]);
            y[4 * i + 1] = static_cast<float>(q[1]);
            y[4 * i + 2] = static_cast<float>(q[2]);
            y[4 * i + 3] = static_cast<float>(q[3]);
        }
    }

    void downBlock(const float* y, float* out, int n) {
        for (int i = 0; i < n; ++i) {
            const double s[4] = {pad_[0], pad_[1], static_cast<double>(y[4 * i + 0]),
                                static_cast<double>(y[4 * i + 1])};
            pad_[0] = static_cast<double>(y[4 * i + 2]);
            pad_[1] = static_cast<double>(y[4 * i + 3]);
            const double m0 = b_.down(s[0], s[1]);
            const double m1 = b_.down(s[2], s[3]);
            out[i] = static_cast<float>(a_.down(m0, m1));
        }
    }

  private:
    HalfbandStage a_, b_;
    double pad_[2] = {0.0, 0.0};
};

} // namespace vocalprep
