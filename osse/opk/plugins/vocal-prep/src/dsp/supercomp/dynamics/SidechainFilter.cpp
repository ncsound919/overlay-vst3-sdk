#include "SidechainFilter.h"

#include "../core/DenormalGuard.h"

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

namespace {
constexpr float kPi = 3.14159265358979323846f;
inline float clampf(float v, float lo, float hi) { return std::max(lo, std::min(hi, v)); }
} // namespace

void SidechainFilter::prepare(double sampleRate, int maxBlockSize) noexcept {
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 44100.0;
    maxBlockSize_ = maxBlockSize;
    reset();
    recalcCoeffs();
}

void SidechainFilter::reset() noexcept {
    for (auto& b : hpf_) b.reset();
    lpf_.reset();
    bell_.reset();
}

void SidechainFilter::update(const SidechainParams& params) noexcept {
    // Called every block (and again from each model's process loop): only rebuild
    // coefficients when a shaping parameter actually changed, since recalcCoeffs()
    // runs trig/pow on the audio thread.
    const bool coeffsChanged =
        params.hpfHz != params_.hpfHz || params.hpfSlope != params_.hpfSlope ||
        params.lpfHz != params_.lpfHz || params.bellHz != params_.bellHz ||
        params.bellDb != params_.bellDb || params.bellQ != params_.bellQ;
    params_ = params;
    if (coeffsChanged)
        recalcCoeffs();
}

SidechainFilter::Biquad SidechainFilter::makeHighPass(double sr, double hz) noexcept {
    // RBJ high-pass, Q=1/sqrt(2) for Butterworth 12dB/oct stage.
    Biquad b{};
    const double w0 = 2.0 * kPi * std::min(hz, sr * 0.49) / sr;
    const double c = std::cos(w0);
    const double s = std::sin(w0);
    const double alpha = s / (2.0 * 0.7071067811865476);
    const double a0 = 1.0 + alpha;
    b.b0 = static_cast<float>(((1.0 + c) * 0.5) / a0);
    b.b1 = static_cast<float>((-(1.0 + c)) / a0);
    b.b2 = b.b0;
    b.a1 = static_cast<float>((-2.0 * c) / a0);
    b.a2 = static_cast<float>((1.0 - alpha) / a0);
    return b;
}

SidechainFilter::Biquad SidechainFilter::makeLowPass(double sr, double hz) noexcept {
    Biquad b{};
    const double w0 = 2.0 * kPi * std::min(hz, sr * 0.49) / sr;
    const double c = std::cos(w0);
    const double s = std::sin(w0);
    const double alpha = s / (2.0 * 0.7071067811865476);
    const double a0 = 1.0 + alpha;
    b.b0 = static_cast<float>(((1.0 - c) * 0.5) / a0);
    b.b1 = static_cast<float>((1.0 - c) / a0);
    b.b2 = b.b0;
    b.a1 = static_cast<float>((-2.0 * c) / a0);
    b.a2 = static_cast<float>((1.0 - alpha) / a0);
    return b;
}

SidechainFilter::Biquad SidechainFilter::makePeak(double sr, double hz, double db, double q) noexcept {
    Biquad b{};
    if (std::abs(db) < 1e-6) return b;
    const double A = std::pow(10.0, db / 40.0);
    const double w0 = 2.0 * kPi * std::min(hz, sr * 0.49) / sr;
    const double c = std::cos(w0);
    const double s = std::sin(w0);
    const double alpha = s / (2.0 * std::max(q, 0.1));
    const double a0 = 1.0 + alpha / A;
    b.b0 = static_cast<float>((1.0 + alpha * A) / a0);
    b.b1 = static_cast<float>((-2.0 * c) / a0);
    b.b2 = static_cast<float>((1.0 - alpha * A) / a0);
    b.a1 = b.b1;
    b.a2 = static_cast<float>((1.0 - alpha / A) / a0);
    return b;
}

void SidechainFilter::recalcCoeffs() noexcept {
    const double sr = sampleRate_;
    const double hpHz = std::max(10.0, static_cast<double>(clampf(params_.hpfHz, 10.0f, 2000.0f)));

    for (auto& b : hpf_) b.setCoefficients(Biquad{});
    hpfStages_ = 0;

    // HPF slope: 6dB = one-pole, 12dB = one Butterworth biquad, 24dB = two Butterworth biquads.
    if (params_.hpfHz > 10.5f) {
        if (params_.hpfSlope == ScHpfSlope::Slope6) {
            // One-pole HP: H(z) = (1-z^-1)/(1-a*z^-1) normalized.
            const double x = std::exp(-2.0 * kPi * hpHz / sr);
            Biquad b{};
            b.b0 = static_cast<float>((1.0 + x) * 0.5);
            b.b1 = -b.b0;
            b.b2 = 0.0f;
            b.a1 = static_cast<float>(-x);
            b.a2 = 0.0f;
            hpf_[0] = b;
            hpfStages_ = 1;
        } else if (params_.hpfSlope == ScHpfSlope::Slope12) {
            hpf_[0] = makeHighPass(sr, hpHz);
            hpfStages_ = 1;
        } else { // Slope24
            // Two cascaded Butterworth biquads (Q values for 4th order).
            const double q1 = 0.541196100146197;
            const double q2 = 1.3065629648763766;
            auto makeHpQ = [&](double q) {
                Biquad b{};
                const double w0 = 2.0 * kPi * std::min(hpHz, sr * 0.49) / sr;
                const double c = std::cos(w0);
                const double s = std::sin(w0);
                const double alpha = s / (2.0 * q);
                const double a0 = 1.0 + alpha;
                b.b0 = static_cast<float>(((1.0 + c) * 0.5) / a0);
                b.b1 = static_cast<float>((-(1.0 + c)) / a0);
                b.b2 = b.b0;
                b.a1 = static_cast<float>((-2.0 * c) / a0);
                b.a2 = static_cast<float>((1.0 - alpha) / a0);
                return b;
            };
            hpf_[0] = makeHpQ(q1);
            hpf_[1] = makeHpQ(q2);
            hpfStages_ = 2;
        }
    }

    const double lpHz = std::min(static_cast<double>(clampf(params_.lpfHz, 1000.0f, 20000.0f)), sr * 0.49);
    lpfActive_ = params_.lpfHz < 19500.0f;
    lpf_.setCoefficients(lpfActive_ ? makeLowPass(sr, lpHz) : Biquad{});

    bellActive_ = std::abs(params_.bellDb) > 1e-4f;
    bell_.setCoefficients(bellActive_ ? makePeak(sr, std::max(20.0, static_cast<double>(params_.bellHz)), params_.bellDb, params_.bellQ)
                                     : Biquad{});
}

void SidechainFilter::processBlock(float* left, float* right, int numSamples) noexcept {
    if (!params_.enabled || numSamples <= 0) return;
    DenormalGuard guard;
    for (int i = 0; i < numSamples; ++i) processSample(left[i], right[i]);
}

void SidechainFilter::processSample(float& left, float& right) noexcept {
    if (!params_.enabled) return;
    DenormalGuard guard;

    const float bal = clampf(params_.msBalancePct, -100.0f, 100.0f) / 100.0f; // -1=S only, +1=M only
    const float mGain = bal <= 0.0f ? 1.0f : 1.0f - bal;
    const float sGain = bal >= 0.0f ? 1.0f : 1.0f + bal;
    const bool useMs = std::abs(bal) > 1e-4f;

    float l = left;
    float r = right;

    if (useMs) {
        const float m = 0.5f * (l + r) * mGain;
        const float s = 0.5f * (l - r) * sGain;
        l = m + s;
        r = m - s;
    }

    for (int sIdx = 0; sIdx < hpfStages_; ++sIdx) hpf_[static_cast<size_t>(sIdx)].processStereo(l, r);
    if (lpfActive_) lpf_.processStereo(l, r);
    if (bellActive_) bell_.processStereo(l, r);

    left = flushDenormal(l);
    right = flushDenormal(r);
}

} // namespace supercomp::dsp