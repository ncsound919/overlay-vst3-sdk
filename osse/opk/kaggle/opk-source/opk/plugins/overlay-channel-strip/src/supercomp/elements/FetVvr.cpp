#include "FetVvr.h"

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

void FetVvr::prepare(double sampleRate) noexcept {
    sampleRate_ = std::max(1.0, sampleRate);
    reset();
    updateRestGain();
}

void FetVvr::reset() noexcept { lastVc_ = 0.0f; }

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
    const float rds = std::clamp(params_.r0 * std::pow(t, std::max(0.1f, params_.alpha)),
                                  params_.minRds, params_.maxRds);
    return rds / (params_.rIn + rds);
}

void FetVvr::setCalibration(const CalibrationProfile& profile) {
    params_.r0 = profile.gainElement.count("fet.r0") ? profile.gainElement.at("fet.r0") : params_.r0;
    params_.rIn = profile.gainElement.count("fet.rIn") ? profile.gainElement.at("fet.rIn") : params_.rIn;
    params_.vpEff = profile.gainElement.count("fet.vpEff") ? profile.gainElement.at("fet.vpEff") : params_.vpEff;
    params_.alpha = profile.gainElement.count("fet.alpha") ? profile.gainElement.at("fet.alpha") : params_.alpha;
    params_.d2 = profile.gainElement.count("fet.d2") ? profile.gainElement.at("fet.d2") : params_.d2;
    params_.bias = profile.gainElement.count("fet.bias") ? profile.gainElement.at("fet.bias") : params_.bias;
    updateRestGain();
}

float FetVvr::attenuation(float vc) const noexcept {
    return std::clamp(rawAttenuation(vc) / restGain_, 0.0f, 1.0f);
}

float FetVvr::processSample(float x, float vc) noexcept {
    // Control is expected to be smoothed by the model; keep only a safety clamp here.
    lastVc_ = vc;
    const float eps = 1.0e-6f;
    const float v = std::clamp(vc + params_.bias, 0.0f, params_.vpEff * 0.999f);
    // Higher control => lower Rds => more shunt attenuation (1176-style compression).
    const float t = std::max(eps, 1.0f - v / std::max(eps, params_.vpEff));
    float rds = std::clamp(params_.r0 * std::pow(t, std::max(0.1f, params_.alpha)),
                           params_.minRds, params_.maxRds);
    // Mild signal-dependent modulation (calibrated); keeps T2 nonlinearity hook.
    rds = rds * (1.0f + params_.d2 * x * x);
    rds = std::clamp(rds, params_.minRds, params_.maxRds);
    const float g = (rds / (params_.rIn + rds)) / restGain_;
    return x * std::clamp(g, 0.0f, 1.0f);
}

} // namespace supercomp::dsp
