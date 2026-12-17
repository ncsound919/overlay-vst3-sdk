#include "Rider.h"

namespace vocalprep
{

void Rider::prepare (double sr) noexcept
{
    sr_ = sr > 0.0 ? sr : 48000.0;
    updateCoefficients ();
}

void Rider::setAttack (double ms) noexcept
{
    attackMs_ = ms;
    updateCoefficients ();
}

void Rider::setRelease (double ms) noexcept
{
    releaseMs_ = ms;
    updateCoefficients ();
}

void Rider::setAmount (double percent0to100) noexcept
{
    amount_ = std::fmax (0.0, std::fmin (1.0, percent0to100 / 100.0));
}

void Rider::setRange (double db) noexcept
{
    rangeDb_ = std::fmax (0.0, db);
}

void Rider::updateCoefficients () noexcept
{
    kAtk_ = coefficient (attackMs_, sr_);
    kRel_ = coefficient (releaseMs_, sr_);
    // Release is program dependent: a quick first stage, then a slower tail.
    kRelSlow_ = coefficient (releaseMs_ * 2.5, sr_);
}

float Rider::gainForLevel (float level) noexcept
{
    if (!enabled_) return 1.0f;

    level = std::fabs (level);

    const bool rms    = detector_ == RideDetector::rms;
    const bool silent = level < kSilenceLevel;

    // In silence the detector and the gain are frozen: an Up/Both rider must
    // not chase the disappearing signal up to the range cap.
    if (!silent)
    {
        const float detected = rms ? level * level : level;
        env_ += (detected - env_) * (detected > env_ ? kAtk_ : kRel_);
    }

    const float measured = rms ? (float) std::sqrt (std::fmax (0.0, env_)) : (float) env_;

    // Hold the current gain while the measured level is at or below the noise
    // floor (-100 dBFS) so residue never commands a boost.
    if (silent || measured < 1.0e-5f)
        return gainSmooth_;

    // Desired gain in dB to reach the target, restricted by direction/range.
    // The target dB term is precomputed in setTarget().
    float desiredDb = targetDb_ - 20.0f * std::log10 (measured + 1e-9f);

    if (mode_ == RideMode::down)
        desiredDb = std::min (0.0f, desiredDb);
    else if (mode_ == RideMode::up)
        desiredDb = std::max (0.0f, desiredDb);

    desiredDb = std::max (-(float) rangeDb_, std::min ((float) rangeDb_, desiredDb));
    if (std::fabs (desiredDb) < kDeadbandDb)
        desiredDb = 0.0f;

    // 10^(desiredDb/20) == 2^(desiredDb * log2(10)/20)
    float desired = std::exp2 (desiredDb * 0.16609640474436812f);
    desired       = 1.0f + (desired - 1.0f) * (float) amount_;

    // Reducing uses the attack; returning uses a fast release while the gain
    // is far from unity and a slower tail once it is close.
    const float k = desired < gainSmooth_
                        ? (float) kAtk_
                        : (gainSmooth_ < 0.985f ? (float) kRel_ : (float) kRelSlow_);
    gainSmooth_ += (desired - gainSmooth_) * k;

    return gainSmooth_;
}

} // namespace vocalprep
