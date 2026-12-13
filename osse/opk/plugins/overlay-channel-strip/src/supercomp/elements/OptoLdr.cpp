#include "OptoLdr.h"

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

void OptoLdr::prepare(double sampleRate) noexcept {
    sampleRate_ = std::max(1.0, sampleRate);
    reset();
}

void OptoLdr::reset() noexcept {
    panelI_ = 0.0f;
    rFast_ = params_.rDark;
    rSlow_ = params_.rDark;
    exposure_ = 0.0f;
    rLdr_ = params_.rDark;
    gain_ = 1.0f;
}

void OptoLdr::setCalibration(const CalibrationProfile& profile) {
    const auto& g = profile.gainElement;
    auto get = [&](const char* k, float fb) { auto it = g.find(k); return it == g.end() ? fb : it->second; };
    params_.rDark = get("opto.rDark", params_.rDark);
    params_.rMin = get("opto.rMin", params_.rMin);
    params_.rSeries = get("opto.rSeries", params_.rSeries);
    params_.alpha = get("opto.alpha", params_.alpha);
    params_.gamma = get("opto.gamma", params_.gamma);
    params_.tauPanelMs = get("opto.tauPanelMs", params_.tauPanelMs);
    params_.tauFastMs = get("opto.tauFastMs", params_.tauFastMs);
    params_.tauSlowMs = get("opto.tauSlowMs", params_.tauSlowMs);
    params_.kMem = get("opto.kMem", params_.kMem);
    params_.wFast = get("opto.wFast", params_.wFast);
    params_.drive = get("opto.drive", params_.drive);
    reset();
}

float OptoLdr::processSample(float scLevel) noexcept {
    const float dt = static_cast<float>(1.0 / sampleRate_);
    const float drive = std::max(0.0f, scLevel * params_.drive);

    // EL panel (simple one-pole toward drive)
    const float tauPanel = std::max(0.1f, params_.tauPanelMs) * 0.001f;
    panelI_ += (drive - panelI_) * (1.0f - std::exp(-dt / tauPanel));

    // Target LDR resistance from panel illumination.
    // Scale panelI into an effective illumination range so 0..10 drive maps to useful
    // opto attenuation with default calibration (T2 fidelity fix; calibration may override via alpha/gamma/drive).
    const float illum = params_.alpha * std::pow(std::max(0.0f, panelI_) * 200.0f, std::max(0.1f, params_.gamma));
    const float targetR = params_.rMin + params_.rDark / (1.0f + illum);

    const float tauFast = std::max(1.0f, params_.tauFastMs) * 0.001f;
    rFast_ += (targetR - rFast_) * (1.0f - std::exp(-dt / tauFast));

    // Program-dependent slow recovery: sustained exposure increases effective slow time.
    // Attack (more light / lower targetR) tracks quickly; release is slow and memory-dependent.
    exposure_ = std::max(0.0f, exposure_ + panelI_ * dt - exposure_ * dt * 0.05f);
    const float tauSlowRel = std::max(1.0f, params_.tauSlowMs) * 0.001f * (1.0f + params_.kMem * exposure_);
    const float tauSlowAtk = std::max(1.0f, params_.tauFastMs) * 0.001f;
    const float tauSlow = (targetR < rSlow_) ? tauSlowAtk : tauSlowRel;
    rSlow_ += (targetR - rSlow_) * (1.0f - std::exp(-dt / tauSlow));

    rLdr_ = std::clamp(params_.wFast * rFast_ + (1.0f - params_.wFast) * rSlow_,
                       params_.rMin, params_.rDark);
    gain_ = std::clamp(rLdr_ / (rLdr_ + std::max(1.0f, params_.rSeries)), 0.0f, 1.0f);
    return gain_;
}

} // namespace supercomp::dsp
