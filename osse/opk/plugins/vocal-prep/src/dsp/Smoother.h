#pragma once

#include <cmath>

namespace vocalprep
{

// One-pole smoother: moves a linear value toward a target with a time
// constant expressed in milliseconds.
class Smoother
{
public:
    Smoother () = default;

    void set (double ms, double sr) noexcept
    {
        if (ms <= 0.0)
        {
            k_ = 1.0f;
            return;
        }
        const double samples = ms * sr / 1000.0;
        k_                   = (samples <= 0.0) ? 1.0f : (float) (1.0 - std::exp (-1.0 / samples));
    }

    void setTarget (float target) noexcept
    {
        target_ = target;
        active_ = target != out_;
    }

    float tick () noexcept
    {
        // Most of the time the target is static, so skip the multiply-add
        // once the one-pole has settled (1e-9 is far below float audio
        // resolution). The snap keeps the state exactly on target.
        if (! active_)
            return out_;

        out_ += (target_ - out_) * k_;
        if (std::fabs (target_ - out_) < 1.0e-9f)
        {
            out_    = target_;
            active_ = false;
        }
        return out_;
    }

    void reset (float value) noexcept
    {
        out_    = value;
        active_ = target_ != out_;
    }

    // Jump to the current target (used after prepare so the first block does
    // not ramp up from stale state).
    void snapToTarget () noexcept
    {
        out_    = target_;
        active_ = false;
    }

    // Current smoothed value without advancing the state.
    float current () const noexcept { return out_; }

private:
    float target_ = 0.0f;
    float out_    = 0.0f;
    float k_      = 1.0f;
    bool  active_ = false;
};

} // namespace vocalprep
