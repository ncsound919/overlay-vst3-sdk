// GranularEngine.h
// Two-tap sweeping delay-line pitch shifter (Hann-crossfaded grains) with optional
// waveform alignment: when a tap wraps (window weight ~0) it re-picks its read offset to
// best correlate with the other tap, which removes the comb/ripple that plain grains
// produce on tonal material. Short grains keep transients crisp -> percussion engine.
//
// Latency: not a fixed delay; the tap delay sweeps [base, base+grain]. getLatencySamples()
// returns the mean (base + grain/2).
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace pitcho {

class GranularEngine {
public:
    static constexpr int kMaxChannels = 2;

    void prepare(double sampleRate, int numChannels, float grainMs = 12.f,
                 int searchSamples = 64, int corrLen = 192)
    {
        nch_ = std::clamp(numChannels, 1, kMaxChannels);
        G_ = std::max(64, (int) std::lround(grainMs * 0.001 * sampleRate));
        S_ = searchSamples; L_ = corrLen; base_ = S_ + 4;
        int need = base_ + G_ + S_ + L_ + 16, size = 1;
        while (size < need) size <<= 1;
        mask_ = size - 1;
        for (int c = 0; c < kMaxChannels; ++c) buf_[c].assign((size_t) size, 0.f);
        reset();
    }

    void reset()
    {
        for (int c = 0; c < kMaxChannels; ++c) {
            std::fill(buf_[c].begin(), buf_[c].end(), 0.f);
            ph_[c][0] = 0.0; ph_[c][1] = 0.5; off_[c][0] = off_[c][1] = 0;
        }
        w_ = 0;
    }

    void setAlignment(bool on) { align_ = on; }
    int  getLatencySamples() const { return base_ + G_ / 2; }

    void process(const float* const* in, float* const* out, int numSamples,
                 const float* const* ratio = nullptr)
    {
        for (int i = 0; i < numSamples; ++i) {
            for (int c = 0; c < nch_; ++c) {
                float* b = buf_[c].data();
                b[w_] = in[c][i];
                const double r = ratio ? std::clamp((double) ratio[c][i], 0.25, 4.0) : 1.0;
                float y = 0.f;
                for (int k = 0; k < 2; ++k) {
                    const double d = base_ + ph_[c][k] * G_ + off_[c][k];
                    const float s = std::sin((float) (kPi * ph_[c][k]));
                    y += read(b, (double) w_ - d) * s * s;
                }
                out[c][i] = y;
                const double dph = (1.0 - r) / G_;
                for (int k = 0; k < 2; ++k) {
                    double& p = ph_[c][k]; p += dph;
                    bool wrapped = false;
                    if (p >= 1.0) { p -= 1.0; wrapped = true; }
                    else if (p < 0.0) { p += 1.0; wrapped = true; }
                    if (wrapped && align_) alignTap(c, k);
                }
            }
            w_ = (w_ + 1) & mask_;
        }
    }

private:
    static constexpr double kPi = 3.14159265358979323846;

    float read(const float* b, double pos) const
    {
        const double fl = std::floor(pos);
        const float f = (float) (pos - fl);
        const int i0 = (int) fl;
        const float y0 = b[(i0 - 1) & mask_], y1 = b[i0 & mask_], y2 = b[(i0 + 1) & mask_], y3 = b[(i0 + 2) & mask_];
        const float c1 = 0.5f * (y2 - y0);
        const float c2 = y0 - 2.5f * y1 + 2.f * y2 - 0.5f * y3;
        const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * f + c2) * f + c1) * f + y1;
    }

    void alignTap(int c, int k)
    {
        const float* b = buf_[c].data();
        const int j = 1 - k;
        const int rj = w_ - (int) std::lround(base_ + ph_[c][j] * G_ + off_[c][j]);
        float best = -1e30f; int bestO = 0;
        for (int o = -S_; o <= S_; o += 2) {
            const int rk = w_ - (int) std::lround(base_ + ph_[c][k] * G_ + o);
            float dot = 0.f, e = 0.f;
            for (int m = 1; m <= L_; ++m) {
                const float a = b[(rk - m) & mask_], bb = b[(rj - m) & mask_];
                dot += a * bb; e += a * a;
            }
            const float score = dot / std::sqrt(e + 1e-9f);
            if (score > best) { best = score; bestO = o; }
        }
        off_[c][k] = bestO;
    }

    int nch_ = 1, G_ = 576, S_ = 64, L_ = 192, base_ = 68, mask_ = 1023, w_ = 0;
    bool align_ = true;
    std::vector<float> buf_[kMaxChannels];
    double ph_[kMaxChannels][2] = {};
    int off_[kMaxChannels][2] = {};
};

} // namespace pitcho
