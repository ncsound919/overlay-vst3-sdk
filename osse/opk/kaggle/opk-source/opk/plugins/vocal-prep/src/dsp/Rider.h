#pragma once

#include <algorithm>
#include <cmath>

namespace vocalprep
{

enum class RideMode
{
    down = 0, // only reduce loud parts
    both = 1, // reduce loud and lift quiet
    up   = 2  // only lift quiet parts toward the target
};

enum class RideDetector
{
    peak = 0,
    rms  = 1
};

// Vocal rider: holds the vocal at a target level with a configurable
// direction, amount, movement range and detector. Attack/release are time
// constants in milliseconds.
//
// The rider is driven through gainForLevel(), which takes a detector value
// shared by every channel. The host calls it once per sample with the loudest
// channel so left and right receive exactly the same gain (no image drift).
class Rider
{
public:
    Rider () = default;

    void prepare (double sr) noexcept;
    void setTarget (double targetDb) noexcept { targetLevel_ = std::pow (10.0, targetDb / 20.0); }
    void setAttack (double ms) noexcept;
    void setRelease (double ms) noexcept;
    void setAmount (double percent0to100) noexcept;
    void setRange (double db) noexcept;
    void setMode (RideMode mode) noexcept { mode_ = mode; }
    void setDetector (RideDetector detector) noexcept { detector_ = detector; }
    void setEnabled (bool enabled) noexcept
    {
        if (enabled_ && !enabled)
        {
            gainSmooth_ = 1.0f;
            env_        = 0.0;
        }
        enabled_ = enabled;
    }
    bool enabled () const noexcept { return enabled_; }
    void reset () noexcept
    {
        env_        = 0.0;
        gainSmooth_ = 1.0f;
    }

    // Current gain applied by the rider (1.0 = no movement). UI telemetry.
    float currentGain () const noexcept { return gainSmooth_; }

    // Advance the detector/ballistics and return the gain for this sample.
    // `level` is the shared (linked) detector input in linear amplitude.
    float gainForLevel (float level) noexcept;

    // Convenience for mono use/tests.
    float process (float x) noexcept { return x * gainForLevel (std::fabs (x)); }

private:
    void updateCoefficients () noexcept;

    static double coefficient (double ms, double sr) noexcept
    {
        if (ms <= 0.0) return 1.0;
        const double tau = ms * sr / 1000.0;
        return tau <= 0.0 ? 1.0 : 1.0 - std::exp (-1.0 / tau);
    }

    // Below this linear level (~ -80 dBFS) the rider freezes: silence must not
    // be lifted toward the target, which would pump up breaths and room noise.
    static constexpr float kSilenceLevel = 1.0e-4f;

    double       targetLevel_ = 0.25; // -12 dB
    double       attackMs_    = 5.0;
    double       releaseMs_   = 250.0;
    double       sr_          = 48000.0;
    double       kAtk_ = 1.0, kRel_ = 1.0;
    double       amount_     = 1.0;
    double       rangeDb_    = 12.0;
    RideMode     mode_       = RideMode::down;
    RideDetector detector_   = RideDetector::rms;
    bool         enabled_    = true;
    double       env_        = 0.0;
    float        gainSmooth_ = 1.0f;
};

} // namespace vocalprep
