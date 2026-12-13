#pragma once

// Thin wrapper around a libspecbleach spectral denoiser instance: one
// instance per channel. Maps the plugin's "Amount" knob to the engine's
// reduction_gain gain-floor and "Floor" to the residue whitening factor.
//
// Processing always runs while an instance exists - even when the stage is
// disabled - so the reported STFT latency stays constant. Disabling sets the
// gain floor to 1.0 (no reduction) rather than bypassing the delay.
//
// The engine is the pinned libspecbleach copy under src/specbleach (the same
// library the JUCE plugin fetched; see PROVENANCE.md).

#include <specbleach_denoiser.h>

namespace vocalprep {

class NoiseReducer {
  public:
    NoiseReducer() = default;
    ~NoiseReducer();
    NoiseReducer(const NoiseReducer&) = delete;
    NoiseReducer& operator=(const NoiseReducer&) = delete;

    void prepare(double sr);
    void setAmount(double percent0to100);
    void setFloor(double percent0to100);
    void setEnabled(bool enabled);
    bool enabled() const noexcept { return enabled_; }
    void process(float* x, int n) noexcept;
    int latency() const noexcept;
    // Flushes the engine's DSP history (message thread; OPK reset()).
    void reset();

  private:
    void syncParams();

    specbleach_denoiser* d_ = nullptr;
    SpecbleachDenoiserParameters params_{};
    double amountPercent_ = 65.0;
    double floorPercent_ = 8.0;
    bool enabled_ = true;
    bool paramsDirty_ = true;
};

} // namespace vocalprep
