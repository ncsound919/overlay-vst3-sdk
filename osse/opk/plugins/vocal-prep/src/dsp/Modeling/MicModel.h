#pragma once

#include "dsp/Biquad.h"
#include "MicCapsuleProfiles.generated.h"

namespace vocalprep
{

// Measured capsule front end.
//
// Each profile carries one anchor per measured polar pattern:
//
//   V(f)   complex on-axis voicing (minimum-phase FIR, 512 taps)
//   A(f)   real pattern coefficient (6-section IIR + shelves)
//
// On-axis the output is V times the proximity term, so the measured on-axis
// response is reproduced exactly. The pattern control interpolates between the
// measured anchors and is clamped to the patterns the real capsule supports.
//
// Proximity is the exact first-order spherical-wave transfer
//     (1/r + jk) / (1/r_ref + jk)
// applied to the gradient path before A. It is 1 at the reference distance
// (50 cm) and follows the physical 1/r term below the capsule's kd corner.
class MicModel
{
public:
    using Profile = capsule::Profile;

    static constexpr int kFirTaps = capsule::kFirTaps;
    static constexpr int kAParams = capsule::kAParams;
    static constexpr int kMaxASections = 8;

    static int numProfiles() noexcept;
    static const Profile& profile (int index) noexcept;

    void prepare (double sampleRate) noexcept;
    void reset () noexcept;

    void setPattern (float pattern) noexcept;   // -1 figure-8 .. 0 cardioid .. +1 omni
    void setDistanceCm (float cm) noexcept;     // 1..100
    void setProfile (int index) noexcept;
    void setOutputGainDb (float db) noexcept;

    void setEnabled (bool on) noexcept;
    bool isEnabled () const noexcept { return enabled_; }

    // The capsule is causal and minimum-phase: no PDC-relevant delay.
    int latencySamples () const noexcept { return 0; }

    void process (const float* front, const float* back, float* out, int n) noexcept;
    void process (float* x, int n) noexcept;

private:
    void updateIfNeeded() noexcept;
    void updateProximity() noexcept;
    void resetFilterState() noexcept;
    void processImpl (const float* front, const float* backOrNull, float* out, int n) noexcept;
    float processSample (float front, float rear) noexcept;

    double sr_ = 48000.0;
    float pattern_ = 0.0f;
    float distanceCm_ = 15.0f;
    int profileIndex_ = 0;
    float outputGain_ = 1.0f;
    bool enabled_ = true;
    bool neutral_ = true;
    bool dirty_ = true;
    bool resetPending_ = true;

    float vTaps_[kFirTaps]{};
    float vTapsRev_[kFirTaps]{};
    int rateIndex_ = 1;
    float aParams_[kAParams]{};
    Biquad aSections_[kMaxASections];
    int numASections_ = 0;

    float proxB0_ = 1.0f, proxB1_ = 0.0f, proxA1_ = 0.0f;
    float proxX1_ = 0.0f, proxY1_ = 0.0f;

    float vHistory_[2 * kFirTaps]{};
    int vPos_ = 0;
};

} // namespace vocalprep
