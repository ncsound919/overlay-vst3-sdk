#pragma once

#include "dsp/Biquad.h"

#include <array>

namespace vocalprep
{

// Dual-capsule condenser front end plus target-mic voicing.
//
// `front` and `back` are the two diaphragm signals. Splitting them into the
// pressure and pressure-gradient components is the standard physical model:
//     pressure = front + back        (omni component)
//     gradient = front - back        (figure-8 component)
//     out      = (1 - a) * pressure + a * gradient
// with a = (1 - pattern) / 2, so pattern -1 is figure-8, 0 is cardioid and +1 is
// omni; values in between are the continuous hypercardioid/subcardioid blend.
// (An earlier matrix, mid + pattern * diff, could not reach figure-8 at all:
// pattern -1 evaluated to the rear-facing cardioid.)
//
// The gradient component is filtered by the measured directional response,
// because a real capsule loses directivity at low frequencies and shows
// frequency-dependent rear rejection. A distance-dependent low shelf adds
// proximity effect, and a voicing profile applies the target mic's coloration.
class MicModel
{
public:
    static constexpr int kMaxBands = 6;

    struct Band
    {
        enum class Type { peaking, shelfLow, shelfHigh };

        Type type = Type::peaking;
        float freq = 1000.0f;
        float gainDb = 0.0f;
        float q = 0.7f;
    };

    struct Profile
    {
        const char* name = "Neutral";
        float hpfHz = 20.0f;
        int numBands = 0;
        Band bands[kMaxBands]{};
    };

    static int numProfiles() noexcept;
    static const Profile& profile (int index) noexcept;

    void prepare (double sampleRate) noexcept;
    void reset () noexcept;

    void setPattern (float pattern) noexcept;   // -1 figure-8 .. 0 cardioid .. +1 omni
    void setDistanceCm (float cm) noexcept;     // 1..100
    void setProfile (int index) noexcept;
    void setOutputGainDb (float db) noexcept;

    /// Enables the voicing/proximity/directivity processing. When disabled the
    /// stage still pays its FIR delay (it outputs the delayed pressure path), so
    /// toggling never changes the reported latency.
    void setEnabled (bool on) noexcept;
    bool isEnabled () const noexcept { return enabled_; }

    /// Group delay of the zero-phase directional filter, in samples.
    int latencySamples () const noexcept { return kFirDelay; }

    // Processes `n` samples. `front`, `back` and `out` may alias.
    void process (const float* front, const float* back, float* out, int n) noexcept;

    // Mono track input, assuming an on-axis source: the rear port is shadowed
    // (back = 0). The dual-capsule process() above stays available for
    // two-diaphragm sources.
    void process (float* x, int n) noexcept;

private:
    void processImpl (const float* front, const float* backOrNull, float* out, int n) noexcept;
    void updateProximity() noexcept;
    void updateVoicing() noexcept;

    double sr_ = 48000.0;
    float pattern_ = 1.0f;
    float distanceCm_ = 15.0f;
    int profileIndex_ = 0;
    float outputGain_ = 1.0f;
    bool enabled_ = true;

    static constexpr int kFirTaps = 129;
    static constexpr int kFirDelay = kFirTaps / 2;

    float diffHistory_[kFirTaps]{};
    int historyPos_ = 0;
    float pressureDelay_[kFirDelay]{};
    int pressureDelayPos_ = 0;

    Biquad proximity_;
    Biquad hpf_;
    std::array<Biquad, kMaxBands> bands_;
};

} // namespace vocalprep
