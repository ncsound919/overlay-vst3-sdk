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

    void setTarget (float target) noexcept { target_ = target; }

    float tick () noexcept
    {
        out_ += (target_ - out_) * k_;
        return out_;
    }

    void reset (float value) noexcept { out_ = value; }

    // Jump to the current target (used after prepare so the first block does
    // not ramp up from stale state).
    void snapToTarget () noexcept { out_ = target_; }

private:
    float target_ = 0.0f;
    float out_    = 0.0f;
    float k_      = 1.0f;
};

} // namespace vocalprep
