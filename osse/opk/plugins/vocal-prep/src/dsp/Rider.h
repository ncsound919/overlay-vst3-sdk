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

// BS.1770 K-weighting (high shelf + high pass), used to make the rider's RMS
// detector perceptual. Coefficients follow Supa-Level's LoudnessMatcher.
class KWeighting
{
public:
    void prepare (double sr)
    {
        sr_ = sr > 0.0 ? sr : 48000.0;
        design (shelf_, true, 1681.9744509555319, 0.7071752369554196, 3.99984385397);
        design (hp_, false, 38.13547087602444, 0.5003270373238773, 0.0);
        reset ();
    }

    void reset () noexcept
    {
        shelf_.reset ();
        hp_.reset ();
    }

    float process (float x) noexcept
    {
        return (float) hp_.process (shelf_.process ((double) x));
    }

private:
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        double process (double x) noexcept
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
        void reset () noexcept { z1 = z2 = 0.0; }
    };

    void design (Biquad& bq, bool shelf, double f0, double q, double gainDb)
    {
        const double A  = std::pow (10.0, gainDb / 40.0);
        const double w0 = 2.0 * 3.14159265358979323846 * std::min (f0, sr_ * 0.49) / sr_;
        const double cw = std::cos (w0);
        const double sw = std::sin (w0);
        const double alpha = sw / (2.0 * q);
        double b0, b1, b2, a0, a1, a2;
        if (shelf)
        {
            const double sqA = 2.0 * std::sqrt (A) * alpha;
            b0 = A * ((A + 1.0) + (A - 1.0) * cw + sqA);
            b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cw);
            b2 = A * ((A + 1.0) + (A - 1.0) * cw - sqA);
            a0 = (A + 1.0) - (A - 1.0) * cw + sqA;
            a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cw);
            a2 = (A + 1.0) - (A - 1.0) * cw - sqA;
        }
        else
        {
            b0 = (1.0 + cw) / 2.0;
            b1 = -(1.0 + cw);
            b2 = (1.0 + cw) / 2.0;
            a0 = 1.0 + alpha;
            a1 = -2.0 * cw;
            a2 = 1.0 - alpha;
        }
        bq = { b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0, 0.0, 0.0 };
    }

    Biquad shelf_, hp_;
    double sr_ = 48000.0;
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
    void setTarget (double targetDb) noexcept
    {
        targetLevel_ = std::pow (10.0, targetDb / 20.0);
        targetDb_    = 20.0f * std::log10 ((float) targetLevel_ + 1e-9f);
    }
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
    float        targetDb_    = 20.0f * std::log10 (0.25f + 1e-9f);
    double       attackMs_    = 5.0;
    double       releaseMs_   = 250.0;
    double       sr_          = 48000.0;
    double       kAtk_ = 1.0, kRel_ = 1.0;
    double       kRelSlow_ = 1.0; // second release stage, for a natural tail
    // Ignore gain moves this small: stops flutter around the target.
    static constexpr float kDeadbandDb = 0.15f;
    double       amount_     = 1.0;
    double       rangeDb_    = 12.0;
    RideMode     mode_       = RideMode::down;
    RideDetector detector_   = RideDetector::rms;
    bool         enabled_    = true;
    double       env_        = 0.0;
    float        gainSmooth_ = 1.0f;
};

} // namespace vocalprep
