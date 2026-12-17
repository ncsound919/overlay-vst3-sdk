#include "FetVvr.h"

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

void FetVvr::prepare(double sampleRate) noexcept {
    sampleRate_ = std::max(1.0, sampleRate);
    updateHdCoeff();
    updateCurve();
    reset();
    updateRestGain();
}

void FetVvr::updateCurve() noexcept {
    const float a = std::max(0.1f, params_.alpha);
    for (int i = 0; i <= kCurveSize; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kCurveSize);
        curve_[static_cast<size_t>(i)] = std::pow(t, a);
    }
}

float FetVvr::curvePow(float t) const noexcept {
    const float x = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(kCurveSize);
    const int i0 = std::min(kCurveSize - 1, static_cast<int>(x));
    const float frac = x - static_cast<float>(i0);
    return curve_[static_cast<size_t>(i0)] +
           frac * (curve_[static_cast<size_t>(i0 + 1)] - curve_[static_cast<size_t>(i0)]);
}

void FetVvr::updateHdCoeff() noexcept {
    const float tauSec = std::max(1.0e-5f, params_.hdMemMs) * 0.001f;
    hdMemCoeff_ = 1.0f - std::exp(-1.0f / static_cast<float>(sampleRate_) / tauSec);
}

void FetVvr::reset() noexcept { lastVc_ = 0.0f; lastGain_ = 1.0f; vcMem_ = 0.0f; }

void FetVvr::updateRestGain() noexcept {
    // Normalize so vc=0 (with current bias) is unity gain, eliminating rest-loss artifact.
    const float g = rawAttenuation(0.0f);
    restGain_ = (g > 1.0e-6f) ? g : 1.0f;
}

float FetVvr::rawAttenuation(float vc) const noexcept {
    const float eps = 1.0e-6f;
    const float v = std::clamp(vc + params_.bias, 0.0f, params_.vpEff * 0.999f);
    // Higher control => lower Rds => more shunt attenuation (1176-style compression).
    const float t = std::max(eps, 1.0f - v / std::max(eps, params_.vpEff));
    const float rds = std::clamp(params_.r0 * curvePow(t), params_.minRds, params_.maxRds);
    return rds / (params_.rIn + rds);
}

void FetVvr::setCalibration(const CalibrationProfile& profile) {
    params_.r0 = profile.gainElement.count("fet.r0") ? profile.gainElement.at("fet.r0") : params_.r0;
    params_.rIn = profile.gainElement.count("fet.rIn") ? profile.gainElement.at("fet.rIn") : params_.rIn;
    params_.vpEff = profile.gainElement.count("fet.vpEff") ? profile.gainElement.at("fet.vpEff") : params_.vpEff;
    params_.alpha = profile.gainElement.count("fet.alpha") ? profile.gainElement.at("fet.alpha") : params_.alpha;
    params_.d2 = profile.gainElement.count("fet.d2") ? profile.gainElement.at("fet.d2") : params_.d2;
    params_.bias = profile.gainElement.count("fet.bias") ? profile.gainElement.at("fet.bias") : params_.bias;
    updateCurve();
    if (profile.gainElement.count("fet.hdMemMs")) params_.hdMemMs = profile.gainElement.at("fet.hdMemMs");
    if (profile.gainElement.count("fet.hdD3")) params_.hdD3 = profile.gainElement.at("fet.hdD3");
    if (profile.gainElement.count("fet.hdCubic")) params_.hdCubic = profile.gainElement.at("fet.hdCubic");
    updateHdCoeff();
    updateRestGain();
}

float FetVvr::attenuation(float vc) const noexcept {
    return std::clamp(rawAttenuation(vc) / restGain_, 0.0f, 1.0f);
}

float FetVvr::controlForGain(float gain) const noexcept {
    const float vMax = params_.vpEff * 0.999f;
    const float gMax = attenuation(0.0f);
    const float gMin = attenuation(vMax);
    if (gain >= gMax) return 0.0f;
    if (gain <= gMin) return vMax;
    // attenuation() is monotone decreasing in vc; bisection is exact enough at 16 steps.
    float lo = 0.0f;
    float hi = vMax;
    for (int i = 0; i < 16; ++i) {
        const float mid = 0.5f * (lo + hi);
        if (attenuation(mid) > gain) lo = mid; else hi = mid;
    }
    return 0.5f * (lo + hi);
}

float FetVvr::processSample(float x, float vc) noexcept {
    // Control is expected to be smoothed by the model; keep only a safety clamp here.
    lastVc_ = vc;
    const float eps = 1.0e-6f;
    float v = std::clamp(vc + params_.bias, 0.0f, params_.vpEff * 0.999f);
    if (hd_) {
        // T3: gate-junction charge memory gives the FET control path its own lag.
        vcMem_ += (v - vcMem_) * hdMemCoeff_;
        v = std::clamp(vcMem_, 0.0f, params_.vpEff * 0.999f);
    }
    // Higher control => lower Rds => more shunt attenuation (1176-style compression).
    const float t = std::max(eps, 1.0f - v / std::max(eps, params_.vpEff));
    float rds = std::clamp(params_.r0 * curvePow(t), params_.minRds, params_.maxRds);
    // Signal-dependent modulation: T2 keeps the symmetric term; HD adds the
    // asymmetric channel term that produces the FET's even/odd harmonic mix.
    rds = rds * (1.0f + params_.d2 * x * x + (hd_ ? params_.hdD3 * x : 0.0f));
    rds = std::clamp(rds, params_.minRds, params_.maxRds);
    const float g = (rds / (params_.rIn + rds)) / restGain_;
    float gain = std::clamp(g, 0.0f, 1.0f);
    float y = x * gain;
    if (hd_) {
        // T3: class-A line-amp softness, normalized so small signals stay unity.
        float satGain = 1.0f - params_.hdCubic * y * y;
        satGain = std::clamp(satGain, 0.25f, 1.0f);
        y *= satGain;
        gain *= satGain;
    }
    lastGain_ = gain;
    return y;
}

} // namespace supercomp::dsp
