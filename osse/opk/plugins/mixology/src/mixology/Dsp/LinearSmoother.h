#pragma once

// Linear parameter ramp with the same contract as `juce::SmoothedValue`
// (linear smoothing over a fixed number of samples). The JUCE plugin used
// `juce::SmoothedValue` for the master gain, pan and A/B crossfade; the
// fleet's `synth_foundation::SmoothedValue` is a one-pole exponential
// smoother, which would change the ramps, so this small linear ramp keeps the
// original behaviour. Own implementation, no JUCE code.

#include <algorithm>
#include <cmath>

namespace mixology
{
    class LinearSmoothedValue
    {
    public:
        void reset (double sampleRate, double rampSeconds) noexcept
        {
            stepsToTarget_ = std::max (1, static_cast<int> (std::lround (
                                              (sampleRate > 0.0 ? sampleRate : 48000.0) * rampSeconds)));
        }

        void setCurrentAndTargetValue (float value) noexcept
        {
            current_ = value;
            target_ = value;
            step_ = 0.0f;
            countdown_ = 0;
        }

        void setTargetValue (float value) noexcept
        {
            if (value == target_)
                return;
            target_ = value;
            countdown_ = stepsToTarget_;
            step_ = (target_ - current_) / static_cast<float> (countdown_);
        }

        bool isSmoothing() const noexcept { return countdown_ > 0; }
        float getCurrentValue() const noexcept { return current_; }
        float getTargetValue() const noexcept { return target_; }

        float getNextValue() noexcept
        {
            if (countdown_ <= 0)
                return target_;
            current_ += step_;
            if (--countdown_ == 0)
                current_ = target_;
            return current_;
        }

        void skip (int numSamples) noexcept
        {
            if (numSamples <= 0 || countdown_ <= 0)
                return;
            if (numSamples >= countdown_)
            {
                current_ = target_;
                countdown_ = 0;
                return;
            }
            current_ += step_ * static_cast<float> (numSamples);
            countdown_ -= numSamples;
        }

    private:
        float current_ { 0.0f };
        float target_ { 0.0f };
        float step_ { 0.0f };
        int countdown_ { 0 };
        int stepsToTarget_ { 1 };
    };
}
