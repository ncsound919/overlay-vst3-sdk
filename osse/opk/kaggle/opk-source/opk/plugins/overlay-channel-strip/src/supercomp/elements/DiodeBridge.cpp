#include "DiodeBridge.h"

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

void DiodeBridge::prepare(double sampleRate) noexcept { sampleRate_ = std::max(1.0, sampleRate); reset(); }
void DiodeBridge::reset() noexcept { lastIc_ = 1.0e-3f; }

void DiodeBridge::setCalibration(const CalibrationProfile& profile) {
    const auto& g = profile.gainElement;
    auto get = [&](const char* k, float fb) { auto it = g.find(k); return it == g.end() ? fb : it->second; };
    params_.rd0 = get("diode.rd0", params_.rd0);
    params_.nVt = get("diode.nVt", params_.nVt);
    params_.rSeries = get("diode.rSeries", params_.rSeries);
    params_.iMin = get("diode.iMin", params_.iMin);
    params_.nl = get("diode.nl", params_.nl);
    params_.balance = get("diode.balance", params_.balance);
}

float DiodeBridge::attenuation(float ic) const noexcept {
    const float icClamped = std::max(params_.iMin, ic);
    const float rd = params_.nVt / icClamped;
    return std::clamp(rd / (rd + std::max(1.0f, params_.rSeries)), 0.0f, 1.0f);
}

float DiodeBridge::processSample(float x, float ic) noexcept {
    lastIc_ += 0.02f * (ic - lastIc_);
    const float icClamped = std::max(params_.iMin, lastIc_);
    float rd = params_.nVt / icClamped;
    rd *= (1.0f + params_.nl * x * x);
    rd = std::max(1.0f, rd);
    const float att = rd / (rd + std::max(1.0f, params_.rSeries));
    float y = x * std::clamp(att, 0.0f, 1.0f);
    // Bridge balance introduces mild even-harmonic asymmetry when calibrated.
    if (std::abs(params_.balance) > 1.0e-6f)
        y += params_.balance * y * y;
    return std::clamp(y, -4.0f, 4.0f);
}

} // namespace supercomp::dsp
