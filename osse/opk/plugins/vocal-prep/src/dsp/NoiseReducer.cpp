#include "NoiseReducer.h"

#include <cmath>

namespace vocalprep {

NoiseReducer::~NoiseReducer() {
    if (d_ != nullptr) specbleach_denoiser_free(d_);
}

void NoiseReducer::prepare(double sr) {
    if (d_ != nullptr) {
        specbleach_denoiser_free(d_);
        d_ = nullptr;
    }

    if (sr > 0.0) {
        // Low-latency mode: causal 512-sample frame (~10.7 ms @ 48 kHz),
        // one-frame latency instead of the quality mode.
        const float frameMs = 512.0f * 1000.0f / static_cast<float>(sr);
        d_ = specbleach_denoiser_initialize(static_cast<uint32_t>(sr), frameMs,
                                           SPECBLEACH_INIT_LOW_LATENCY);
    }

    if (d_ != nullptr) {
        params_ = specbleach_denoiser_get_default_parameters();
        paramsDirty_ = true;
        syncParams();
    }
}

void NoiseReducer::setAmount(double percent0to100) {
    if (percent0to100 == amountPercent_) return;

    amountPercent_ = percent0to100;
    paramsDirty_ = true;
    syncParams();
}

void NoiseReducer::setFloor(double percent0to100) {
    if (percent0to100 == floorPercent_) return;

    floorPercent_ = percent0to100;
    paramsDirty_ = true;
    syncParams();
}

void NoiseReducer::setEnabled(bool enabled) {
    if (enabled == enabled_) return;

    enabled_ = enabled;
    paramsDirty_ = true;
    syncParams();
}

void NoiseReducer::process(float* x, int n) noexcept {
    // Always run: the engine's latency must stay constant whether or not the
    // stage is reducing. syncParams() sets the floor to 1.0 when disabled.
    if (d_ != nullptr && n > 0) specbleach_denoiser_process(d_, static_cast<uint32_t>(n), x, x);
}

int NoiseReducer::latency() const noexcept {
    return d_ != nullptr ? static_cast<int>(specbleach_denoiser_get_latency(d_)) : 0;
}

void NoiseReducer::reset() {
    if (d_ != nullptr) specbleach_denoiser_reset_dsp_state(d_);
    // reset_dsp_state drops the loaded parameter block in the pinned engine;
    // re-apply it so a host reset never disables the denoiser.
    paramsDirty_ = true;
    syncParams();
}

void NoiseReducer::syncParams() {
    if (d_ == nullptr || !paramsDirty_) return;

    paramsDirty_ = false;

    const double amount = enabled_ ? std::fmin(100.0, std::fmax(0.0, amountPercent_)) : 0.0;
    const float strength = static_cast<float>(amount / 100.0);

    // Engine: reduction_gain is the linear noise-floor gain floor
    // (1.0 = no reduction, 0.0 = as deep as it gets).
    params_.reduction_gain = 1.0f - strength;
    // Residue noise-floor whitening (0..1).
    params_.whitening_factor = static_cast<float>(std::fmin(1.0, std::fmax(0.0, floorPercent_ / 100.0)));
    // The tonal reducer is left neutral: at the wrapper's original 0.1 it
    // attenuates the vocal itself more than the noise (measured 6 dB off the
    // 500 Hz probe), so broadband suppression does the work instead.
    params_.tonal_reduction_gain = 1.0f;
    // Continuous adaptation of the noise floor while playing.
    params_.adaptive_noise = true;
    // Martin minimum statistics: the pinned engine's SPP-MMSE default leaves
    // stationary broadband noise nearly untouched in low-latency mode, while
    // Martin tracks it (documented deviation; see README).
    params_.noise_estimation_method = SPECBLEACH_NOISE_ESTIMATION_MARTIN;
    // Protect transients (consonants/breaths) from over-reduction.
    params_.transient_protection_enable = true;

    // Perceptual masking veto: leave residue where it would be inaudible
    // under the masking threshold (Virag / Johnston-style), the same idea
    // professional de-noisers use to kill musical noise.
    params_.masking_depth = 0.6f;

    // Joint time-frequency smoothing. NLM 2D + DFTT is libspecbleach's
    // equivalent of an advanced/extreme quality mode: patch-based smoothing of
    // the SNR map, then quefrency refinement. Deeper reduction produces more
    // musical noise, so the refinement scales with the amount.
    params_.smoothing_mode = SPECBLEACH_SMOOTHING_NLM_2D_DFTT;
    params_.dftt_strength = 1.0f + strength * 1.5f;

    // Oversubtraction ramps with the amount instead of jumping to full.
    params_.suppression_strength = strength > 0.001f ? (0.55f + 0.45f * strength) : 0.0f;

    specbleach_denoiser_load_parameters(d_, &params_,
                                        static_cast<uint32_t>(sizeof(params_)));
}

} // namespace vocalprep
