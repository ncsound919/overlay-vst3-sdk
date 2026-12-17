#include "DiodeBridge.h"

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

void DiodeBridge::prepare(double sampleRate) noexcept {
    sampleRate_ = std::max(1.0, sampleRate);
    updateHdCoeff();
    updateRestGain();
    reset();
}

void DiodeBridge::updateHdCoeff() noexcept {
    const float tau = std::max(1.0e-5f, params_.hdIcMs) * 0.001f;
    hdIcCoeff_ = 1.0f - std::exp(-1.0f / static_cast<float>(sampleRate_) / tau);
}

void DiodeBridge::reset() noexcept {
    lastIc_ = params_.restIc;
    icMem_ = params_.restIc;
    lastGain_ = 1.0f;
}

void DiodeBridge::updateRestGain() noexcept {
    const float rd = params_.nVt / std::max(params_.iMin, params_.restIc);
    restGain_ = std::clamp(rd / (rd + std::max(1.0f, params_.rSeries)), 1.0e-6f, 1.0f);
}

void DiodeBridge::setCalibration(const CalibrationProfile& profile) {
    const auto& g = profile.gainElement;
    auto get = [&](const char* k, float fb) { auto it = g.find(k); return it == g.end() ? fb : it->second; };
    params_.rd0 = get("diode.rd0", params_.rd0);
    params_.nVt = get("diode.nVt", params_.nVt);
    params_.rSeries = get("diode.rSeries", params_.rSeries);
    params_.iMin = get("diode.iMin", params_.iMin);
    params_.nl = get("diode.nl", params_.nl);
    params_.balance = get("diode.balance", params_.balance);
    params_.restIc = get("diode.restIc", params_.restIc);
    params_.hdIcMs = get("diode.hdIcMs", params_.hdIcMs);
    params_.hdCubic = get("diode.hdCubic", params_.hdCubic);
    updateRestGain();
    updateHdCoeff();
}

float DiodeBridge::attenuation(float ic) const noexcept {
    const float icClamped = std::max(params_.iMin, ic);
    const float rd = params_.nVt / icClamped;
    return std::clamp(rd / (rd + std::max(1.0f, params_.rSeries)), 0.0f, 1.0f);
}

float DiodeBridge::processSample(float x, float ic) noexcept {
    lastIc_ += 0.02f * (ic - lastIc_);
    float icEff = lastIc_;
    if (hd_) {
        // T3: diode junction charge memory converges to the control current,
        // preserving the average attenuation while adding control lag.
        icMem_ += (ic - icMem_) * hdIcCoeff_;
        icEff = icMem_;
    }
    const float icClamped = std::max(params_.iMin, icEff);
    float rd = params_.nVt / icClamped;
    rd *= (1.0f + params_.nl * x * x + (hd_ ? params_.hdCubic * x * x * x : 0.0f));
    rd = std::max(1.0f, rd);
    const float att = rd / (rd + std::max(1.0f, params_.rSeries));
    lastGain_ = std::clamp(att, 0.0f, 1.0f);
    float y = x * lastGain_;
    // Bridge balance introduces mild even-harmonic asymmetry when calibrated.
    if (std::abs(params_.balance) > 1.0e-6f)
        y += params_.balance * y * y;
    return std::clamp(y, -4.0f, 4.0f);
}

} // namespace supercomp::dsp
