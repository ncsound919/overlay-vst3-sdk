// PhaseVocoderEngine.h
// STFT phase-vocoder pitch shifter with Laroche-Dolson identity phase locking,
// optional cepstral formant control, and a stereo "locked" mode that derives the
// phase plan from the mid channel so inter-channel phase (stereo image) survives.
//
// Latency: exactly fftSize samples (see getLatencySamples()).
// Real-time safe: all memory is allocated in prepare(); process() never allocates.
#pragma once
#include "FFT.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace pitcho {

class PhaseVocoderEngine {
public:
    static constexpr int kMaxChannels = 2;

    void prepare(double sampleRate, int numChannels, int fftSize = 2048, int overlap = 4)
    {
        sr_ = sampleRate;
        nch_ = std::clamp(numChannels, 1, kMaxChannels);
        N_ = fftSize; H_ = N_ / overlap; half_ = N_ / 2; mask_ = N_ - 1;
        fft_.init(N_);
        win_.resize((size_t) N_);
        for (int i = 0; i < N_; ++i) win_[(size_t) i] = 0.5f - 0.5f * (float) std::cos(kTwoPi * i / N_);
        outScale_ = 1.0f / (float) (N_ * overlap * 0.375);   // Hann^2 overlap-add gain
        omegaHop_ = kTwoPi * H_ / N_;
        lifter_ = std::max(8, (int) (sr_ / 800.0));          // envelope detail ~ 800 Hz

        const size_t nb = (size_t) half_ + 1;
        for (int c = 0; c < kMaxChannels; ++c) {
            inRing_[c].assign((size_t) N_, 0.f);  outRing_[c].assign((size_t) N_, 0.f);
            re_[c].assign((size_t) N_, 0.f);      im_[c].assign((size_t) N_, 0.f);
            mag_[c].assign(nb, 0.f);              ph_[c].assign(nb, 0.f);
            env_[c].assign(nb, 1.f);
            lastPh_[c].assign(nb, 0.f);           prevSyn_[c].assign(nb, 0.f);
            planSrc_[c].assign(nb, -1);           planRot_[c].assign(nb, 0.f);
        }
        planBest_.assign(nb, 0.f); newSyn_.assign(nb, 0.f); trueBin_.assign(nb, 0.f);
        refMagBuf_.assign(nb, 0.f); refPhBuf_.assign(nb, 0.f);
        cepRe_.assign((size_t) N_, 0.f); cepIm_.assign((size_t) N_, 0.f);
        peaks_.clear(); peaks_.reserve(nb);
        reset();
    }

    void reset()
    {
        for (int c = 0; c < kMaxChannels; ++c) {
            std::fill(inRing_[c].begin(), inRing_[c].end(), 0.f);
            std::fill(outRing_[c].begin(), outRing_[c].end(), 0.f);
            std::fill(lastPh_[c].begin(), lastPh_[c].end(), 0.f);
            std::fill(prevSyn_[c].begin(), prevSyn_[c].end(), 0.f);
            curRatio_[c] = 1.f;
        }
        inPos_ = outPos_ = hopCount_ = 0;
    }

    int getLatencySamples() const { return N_; }

    void setLockChannels(bool lock)
    {
        if (lock != lock_) {
            lock_ = lock;
            for (int c = 0; c < kMaxChannels; ++c) {   // phase state is per-reference; restart it
                std::fill(lastPh_[c].begin(), lastPh_[c].end(), 0.f);
                std::fill(prevSyn_[c].begin(), prevSyn_[c].end(), 0.f);
            }
        }
    }
    void setPreserveFormants(bool p) { preserve_ = p; }
    void setFormantRatio(float r)    { formantRatio_ = std::clamp(r, 0.25f, 4.f); }

    // ratio: optional per-channel, per-sample pitch ratios (sampled once per hop). nullptr => 1.0
    void process(const float* const* in, float* const* out, int numSamples,
                 const float* const* ratio = nullptr)
    {
        for (int i = 0; i < numSamples; ++i) {
            float x[kMaxChannels] = { 0.f, 0.f };
            for (int c = 0; c < nch_; ++c) x[c] = in[c][i];       // read before write: in-place safe
            for (int c = 0; c < nch_; ++c) {
                out[c][i] = outRing_[c][(size_t) outPos_];
                outRing_[c][(size_t) outPos_] = 0.f;
                inRing_[c][(size_t) inPos_] = x[c];
            }
            outPos_ = (outPos_ + 1) & mask_;
            inPos_  = (inPos_ + 1) & mask_;
            if (++hopCount_ >= H_) {
                hopCount_ = 0;
                for (int c = 0; c < nch_; ++c)
                    curRatio_[c] = ratio ? std::clamp(ratio[c][i], 0.25f, 4.f) : 1.f;
                processFrame();
            }
        }
    }

private:
    static float wrapPi(double x) { return (float) (x - kTwoPi * std::floor(x / kTwoPi + 0.5)); }

    void processFrame()
    {
        const int half = half_;
        for (int c = 0; c < nch_; ++c) {
            float* re = re_[c].data(); float* im = im_[c].data();
            for (int i = 0; i < N_; ++i) {
                re[i] = inRing_[c][(size_t) ((inPos_ + i) & mask_)] * win_[(size_t) i];
                im[i] = 0.f;
            }
            fft_.forward(re, im);
            for (int k = 0; k <= half; ++k) {
                mag_[c][(size_t) k] = std::sqrt(re[k] * re[k] + im[k] * im[k]);
                ph_[c][(size_t) k]  = std::atan2(im[k], re[k]);
            }
        }

        const bool shared = lock_ && nch_ > 1;
        const int refs = shared ? 1 : nch_;
        const float* rm[kMaxChannels]; const float* rp[kMaxChannels];
        if (shared) {                                   // mid reference = L + R (complex sum)
            for (int k = 0; k <= half; ++k) {
                float sr = 0.f, si = 0.f;
                for (int c = 0; c < nch_; ++c) { sr += re_[c][(size_t) k]; si += im_[c][(size_t) k]; }
                refMagBuf_[(size_t) k] = std::sqrt(sr * sr + si * si);
                refPhBuf_[(size_t) k]  = std::atan2(si, sr);
            }
            rm[0] = refMagBuf_.data(); rp[0] = refPhBuf_.data();
        } else {
            for (int r = 0; r < refs; ++r) { rm[r] = mag_[r].data(); rp[r] = ph_[r].data(); }
        }
        for (int r = 0; r < refs; ++r) buildPlan(r, rm[r], rp[r], curRatio_[r]);
        for (int c = 0; c < nch_; ++c) synthesize(c, shared ? 0 : c, curRatio_[shared ? 0 : c]);
    }

    // Laroche-Dolson: find spectral peaks, move each peak's region of influence to the shifted
    // position, advance the peak's synthesis phase by its (shifted) true frequency, and keep the
    // other bins' phase relationship to their peak.
    void buildPlan(int r, const float* refMag, const float* refPh, float ratio)
    {
        const int half = half_;
        float* lastPh = lastPh_[r].data(); float* prevSyn = prevSyn_[r].data();
        int* src = planSrc_[r].data();     float* rot = planRot_[r].data();

        for (int k = 0; k <= half; ++k) {
            const double d = refPh[k] - lastPh[k] - k * omegaHop_;
            trueBin_[(size_t) k] = (float) (k + wrapPi(d) / omegaHop_);
            lastPh[k] = refPh[k];
            src[k] = -1; planBest_[(size_t) k] = 0.f; rot[k] = 0.f;
        }
        peaks_.clear();
        for (int k = 2; k < half - 2; ++k) {
            const float m = refMag[k];
            if (m > 1e-9f && m > refMag[k - 1] && m >= refMag[k + 1] && m > refMag[k - 2] && m >= refMag[k + 2])
                peaks_.push_back(k);
        }
        const int P = (int) peaks_.size();
        for (int pi = 0; pi < P; ++pi) {
            const int kp = peaks_[(size_t) pi];
            const int lo = pi == 0 ? 1 : (peaks_[(size_t) pi - 1] + kp + 1) / 2;
            const int hi = pi == P - 1 ? half - 1 : (kp + peaks_[(size_t) pi + 1]) / 2;
            const float tb = trueBin_[(size_t) kp];
            // Move the whole lobe by an integer number of bins chosen so its true centre lands closest to the
            // shifted frequency (error <= 0.5 bin at any ratio); delta == 0 at ratio 1 for any signal.
            const int kt = kp + (int) std::lrint(tb * (ratio - 1.f));
            if (kt < 1 || kt > half - 1) continue;
            const float peakSyn = wrapPi((double) prevSyn[kt] + (double) tb * ratio * omegaHop_);
            const float rt = wrapPi((double) peakSyn - refPh[kp]);
            const int delta = kt - kp;
            for (int n = lo; n <= hi; ++n) {
                const int dst = n + delta;
                if (dst < 1 || dst > half - 1) continue;
                const float m = refMag[n];
                if (src[dst] < 0 || m > planBest_[(size_t) dst]) { src[dst] = n; planBest_[(size_t) dst] = m; rot[dst] = rt; }
            }
        }
        // Bins with no source keep free-running phase, except when the whole frame has no peaks
        // (silence): then re-sync to the analysis phase so the vocoder is transparent when sound
        // returns (otherwise arbitrary per-bin phase offsets would linger and smear transients).
        for (int k = 1; k < half; ++k)
            newSyn_[(size_t) k] = src[k] >= 0 ? wrapPi((double) refPh[src[k]] + rot[k])
                                : P == 0      ? refPh[k]
                                              : wrapPi((double) prevSyn[k] + k * omegaHop_);
        for (int k = 1; k < half; ++k) prevSyn[k] = newSyn_[(size_t) k];
    }

    // Replace the valleys of the log spectrum by straight lines between neighbouring peaks.
    // Plain cepstral smoothing of a harmonic spectrum is biased by the (arbitrarily deep) valleys
    // between partials; the peak hull follows the true vocal-tract / resonance envelope instead.
    void hullFromPeaks(const float* mag, float* logv)
    {
        const int half = half_;
        int prev = -1;
        for (int k = 2; k < half - 1; ++k) {
            const float m = mag[k];
            if (!(m >= mag[k - 1] && m >= mag[k + 1] && m >= mag[k - 2] && m >= mag[k + 2])) continue;
            if (prev < 0) { for (int j = 0; j < k; ++j) logv[j] = logv[k]; }
            else {
                const float a = logv[prev], b = logv[k]; const float inv = 1.f / (float) (k - prev);
                for (int j = prev + 1; j < k; ++j) logv[j] = a + (b - a) * (float) (j - prev) * inv;
            }
            prev = k;
        }
        if (prev >= 0) for (int j = prev + 1; j <= half; ++j) logv[j] = logv[prev];
    }

    // Spectral envelope by cepstral smoothing (log-magnitude -> cepstrum -> lifter -> exp).
    void computeEnvelope(const float* mag, float* env)
    {
        const int half = half_;
        float* cr = cepRe_.data(); float* ci = cepIm_.data();
        for (int k = 0; k <= half; ++k) { cr[k] = std::log(mag[k] + 1e-7f); ci[k] = 0.f; }
        hullFromPeaks(mag, cr);
        for (int k = 1; k < half; ++k)  { cr[N_ - k] = cr[k]; ci[N_ - k] = 0.f; }
        fft_.forward(cr, ci);
        const float inv = 1.f / (float) N_;
        const int Q = lifter_, Qh = Q / 2;
        for (int n = 0; n < N_; ++n) {
            const int q = std::min(n, N_ - n);
            float w = 0.f;
            if (q < Q) w = q <= Qh ? 1.f : 0.5f + 0.5f * (float) std::cos(kPi * (q - Qh) / (double) (Q - Qh));
            cr[n] *= inv * w; ci[n] = 0.f;
        }
        fft_.forward(cr, ci);
        for (int k = 0; k <= half; ++k) env[k] = std::exp(std::min(cr[k], 30.f));
    }

    void synthesize(int c, int r, float ratio)
    {
        const int half = half_;
        float* re = re_[c].data(); float* im = im_[c].data();
        const float* mag = mag_[c].data(); const float* ph = ph_[c].data();
        const int* src = planSrc_[r].data(); const float* rot = planRot_[r].data();

        const float envRatio = preserve_ ? formantRatio_ : ratio * formantRatio_;
        const bool needEnv = std::fabs(envRatio - ratio) > 1e-4f;
        float* env = env_[c].data();
        if (needEnv) computeEnvelope(mag, env);

        re[0] = im[0] = 0.f; re[half] = im[half] = 0.f;
        for (int k = 1; k < half; ++k) {
            const int s = src[k];
            if (s < 0) { re[k] = im[k] = 0.f; continue; }
            float m = mag[s];
            if (needEnv) {
                const float p = k / envRatio;
                float e;
                if (p >= (float) half) e = env[half];
                else { const int i = (int) p; const float f = p - (float) i; e = env[i] * (1.f - f) + env[i + 1] * f; }
                m = m / (env[s] + 1e-12f) * e;
            }
            const float a = ph[s] + rot[k];
            re[k] = m * std::cos(a); im[k] = m * std::sin(a);
        }
        for (int k = 1; k < half; ++k) { re[N_ - k] = re[k]; im[N_ - k] = -im[k]; }
        fft_.inverse(re, im);
        for (int i = 0; i < N_; ++i)
            outRing_[c][(size_t) ((outPos_ + i) & mask_)] += re[i] * win_[(size_t) i] * outScale_;
    }

    double sr_ = 48000.0;
    int nch_ = 1, N_ = 2048, H_ = 512, half_ = 1024, mask_ = 2047, lifter_ = 60;
    double omegaHop_ = 0.0; float outScale_ = 1.f;
    bool lock_ = true, preserve_ = false; float formantRatio_ = 1.f;
    int inPos_ = 0, outPos_ = 0, hopCount_ = 0; float curRatio_[kMaxChannels] = { 1.f, 1.f };
    FFT fft_;
    std::vector<float> win_;
    std::vector<float> inRing_[kMaxChannels], outRing_[kMaxChannels];
    std::vector<float> re_[kMaxChannels], im_[kMaxChannels], mag_[kMaxChannels], ph_[kMaxChannels], env_[kMaxChannels];
    std::vector<float> lastPh_[kMaxChannels], prevSyn_[kMaxChannels], planRot_[kMaxChannels];
    std::vector<int>   planSrc_[kMaxChannels];
    std::vector<float> planBest_, newSyn_, trueBin_, refMagBuf_, refPhBuf_, cepRe_, cepIm_;
    std::vector<int>   peaks_;
};

} // namespace pitcho
