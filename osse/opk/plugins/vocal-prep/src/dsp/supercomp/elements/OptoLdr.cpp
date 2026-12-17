#include "OptoLdr.h"

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

void OptoLdr::prepare(double sampleRate) noexcept {
    sampleRate_ = std::max(1.0, sampleRate);
    updateRestGain();
    updateHdCoeff();
    updateCoeffs();
    updateIllumCurve();
    reset();
}

void OptoLdr::updateCoeffs() noexcept {
    const float dt = 1.0f / static_cast<float>(sampleRate_);
    panelCoeff_ = 1.0f - std::exp(-dt / (std::max(0.1f, params_.tauPanelMs) * 0.001f));
    fastCoeff_ = 1.0f - std::exp(-dt / (std::max(1.0f, params_.tauFastMs) * 0.001f));
}

void OptoLdr::updateIllumCurve() noexcept {
    const float gamma = std::max(0.1f, params_.gamma);
    for (int i = 0; i <= kIllumSize; ++i) {
        const float panel = kIllumMaxPanel * static_cast<float>(i) / static_cast<float>(kIllumSize);
        illumCurve_[static_cast<size_t>(i)] = std::pow(std::max(0.0f, panel) * 200.0f, gamma);
    }
}

float OptoLdr::illumFor(float panel) const noexcept {
    const float x = std::clamp(panel, 0.0f, kIllumMaxPanel) *
                    (static_cast<float>(kIllumSize) / kIllumMaxPanel);
    const int i0 = std::min(kIllumSize - 1, static_cast<int>(x));
    const float frac = x - static_cast<float>(i0);
    return illumCurve_[static_cast<size_t>(i0)] +
           frac * (illumCurve_[static_cast<size_t>(i0 + 1)] - illumCurve_[static_cast<size_t>(i0)]);
}

void OptoLdr::updateRestGain() noexcept {
    const float r = std::max(1.0f, params_.rDark);
    restGain_ = std::clamp(r / (r + std::max(1.0f, params_.rSeries)), 1.0e-6f, 1.0f);
}

void OptoLdr::updateHdCoeff() noexcept {
    const float tauHd = std::max(0.5f, params_.hdTauFastMs) * 0.001f;
    hdCoeff_ = 1.0f - std::exp(-1.0f / static_cast<float>(sampleRate_) / tauHd);
}

void OptoLdr::reset() noexcept {
    panelI_ = 0.0f;
    rFast_ = params_.rDark;
    rSlow_ = params_.rDark;
    rHd_ = params_.rDark;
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
    params_.hdBlend = get("opto.hdBlend", params_.hdBlend);
    params_.hdTauFastMs = get("opto.hdTauFastMs", params_.hdTauFastMs);
    updateRestGain();
    updateHdCoeff();
    updateCoeffs();
    reset();
}

float OptoLdr::processSample(float scLevel) noexcept {
    const float dt = static_cast<float>(1.0 / sampleRate_);
    const float drive = std::max(0.0f, scLevel * params_.drive);

    // EL panel (simple one-pole toward drive)
    panelI_ += (drive - panelI_) * panelCoeff_;

    // Target LDR resistance from panel illumination.
    // Scale panelI into an effective illumination range so 0..10 drive maps to useful
    // opto attenuation with default calibration (T2 fidelity fix; calibration may override via alpha/gamma/drive).
    const float illum = params_.alpha * illumFor(panelI_);
    const float targetR = params_.rMin + params_.rDark / (1.0f + illum);

    rFast_ += (targetR - rFast_) * fastCoeff_;

    // Program-dependent slow recovery: sustained exposure increases effective slow time.
    // Attack (more light / lower targetR) tracks quickly; release is slow and memory-dependent.
    exposure_ = std::max(0.0f, exposure_ + panelI_ * dt - exposure_ * dt * 0.05f);
    const float tauSlowRel = std::max(1.0f, params_.tauSlowMs) * 0.001f * (1.0f + params_.kMem * exposure_);
    // Attack reuses the fast coefficient; only the exposure-dependent release needs exp().
    const float slowCoeff = (targetR < rSlow_) ? fastCoeff_ : (1.0f - std::exp(-dt / tauSlowRel));
    rSlow_ += (targetR - rSlow_) * slowCoeff;

    rLdr_ = std::clamp(params_.wFast * rFast_ + (1.0f - params_.wFast) * rSlow_,
                       params_.rMin, params_.rDark);
    const float att = rLdr_ / (rLdr_ + std::max(1.0f, params_.rSeries));
    float gain = std::clamp(att / restGain_, 0.0f, 1.0f);
    if (hd_) {
        // T3: a faster carrier state (trap filling) blended with the main LDR.
        // Both states converge at steady state, so the average gain is preserved;
        // the blend deepens attack/release program dependency.
        rHd_ += (targetR - rHd_) * hdCoeff_;
        const float attHd = rHd_ / (rHd_ + std::max(1.0f, params_.rSeries));
        const float gainHd = std::clamp(attHd / restGain_, 0.0f, 1.0f);
        const float blend = std::clamp(params_.hdBlend, 0.0f, 1.0f);
        gain = (1.0f - blend) * gain + blend * gainHd;
    }
    gain_ = gain;
    return gain_;
}

} // namespace supercomp::dsp
