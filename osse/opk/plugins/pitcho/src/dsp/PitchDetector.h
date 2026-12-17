// PitchDetector.h - monophonic YIN pitch tracker on a ~12 kHz decimated copy of the input.
// ~10 ms update rate, ~43 ms analysis window, allocation-free after prepare().
#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace pitcho {

class PitchDetector {
public:
    void prepare(double sampleRate, float minHz = 70.f, float maxHz = 1000.f, float threshold = 0.15f)
    {
        D_ = std::max(1, (int) std::lround(sampleRate / 12000.0));
        fsd_ = sampleRate / D_; thr_ = threshold;
        tauMin_ = std::max(2, (int) (fsd_ / maxHz)); tauMax_ = (int) (fsd_ / minHz) + 2;
        L_ = W_ + tauMax_;
        buf_.assign((size_t) L_, 0.f); d_.assign((size_t) tauMax_ + 1, 0.f); cm_.assign((size_t) tauMax_ + 1, 0.f);
        hopInput_ = hop_ * D_;
        reset();
    }
    void reset() { std::fill(buf_.begin(), buf_.end(), 0.f); fill_ = 0; acc_ = 0.f; cnt_ = 0; voiced_ = false; midi_ = 0.f; hz_ = 0.f; estimates_ = 0; }

    void push(const float* mono, int n)
    {
        for (int i = 0; i < n; ++i) {
            acc_ += mono[i];
            if (++cnt_ < D_) continue;
            buf_[(size_t) fill_++] = acc_ / (float) D_; acc_ = 0.f; cnt_ = 0;
            if (fill_ == L_) {
                estimate();
                std::memmove(buf_.data(), buf_.data() + hop_, (size_t) (L_ - hop_) * sizeof(float));
                fill_ = L_ - hop_;
            }
        }
    }

    bool  voiced() const { return voiced_; }
    float hz() const { return hz_; }
    float midi() const { return midi_; }                 // last voiced estimate (fractional MIDI note)
    long  estimateCount() const { return estimates_; }   // increments on every estimate (voiced or not)
    int   hopInputSamples() const { return hopInput_; }

private:
    void estimate()
    {
        ++estimates_;
        const float* x = buf_.data();
        double energy = 0; for (int j = 0; j < W_; ++j) energy += (double) x[j] * x[j];
        if (energy / W_ < 1e-7) { voiced_ = false; return; }
        for (int t = 1; t < tauMax_; ++t) {
            double s = 0; for (int j = 0; j < W_; ++j) { const float v = x[j] - x[j + t]; s += (double) v * v; }
            d_[(size_t) t] = (float) s;
        }
        float run = 0.f; cm_[0] = 1.f;
        for (int t = 1; t < tauMax_; ++t) { run += d_[(size_t) t]; cm_[(size_t) t] = run > 0.f ? d_[(size_t) t] * (float) t / run : 1.f; }
        int tau = -1;
        for (int t = tauMin_; t < tauMax_ - 1; ++t)
            if (cm_[(size_t) t] < thr_) { while (t + 1 < tauMax_ - 1 && cm_[(size_t) t + 1] < cm_[(size_t) t]) ++t; tau = t; break; }
        if (tau < 0) { voiced_ = false; return; }
        float tp = (float) tau;
        const float a = cm_[(size_t) tau - 1], b = cm_[(size_t) tau], c = cm_[(size_t) tau + 1], den = a - 2.f * b + c;
        if (std::fabs(den) > 1e-9f) tp += 0.5f * (a - c) / den;
        hz_ = (float) (fsd_ / tp); midi_ = 69.f + 12.f * std::log2(hz_ / 440.f); voiced_ = true;
    }

    int D_ = 4, W_ = 512, hop_ = 128, hopInput_ = 512, tauMin_ = 12, tauMax_ = 175, L_ = 687, fill_ = 0, cnt_ = 0;
    double fsd_ = 12000.0; float thr_ = 0.15f, acc_ = 0.f, hz_ = 0.f, midi_ = 0.f; bool voiced_ = false; long estimates_ = 0;
    std::vector<float> buf_, d_, cm_;
};

} // namespace pitcho
