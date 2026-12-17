#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace supercomp::dsp {

// Baseline lookahead delay line with PDC reporting.
// RT-safe in process() after prepare(); prepare() allocates buffers.
class LookaheadDelay {
public:
    void prepare(double sampleRate, int maxBlockSize, int numChannels, float maxLookaheadMs);
    void reset() noexcept;
    void setLookaheadMs(float ms) noexcept;

    // Delays audio in-place by current lookahead. Returns latency samples (PDC).
    void processBlock(float* const* channels, int numChannels, int numSamples) noexcept;

    // Pushes one sample and returns the delayed sample for the given channel.
    // Call for all channels at the same sample index, then call advance().
    // RT-safe; use for per-sample true-lookahead GR alignment.
    [[nodiscard]] float pushSample(int ch, float input) noexcept;
    void advance() noexcept;

    [[nodiscard]] int latencySamples() const noexcept { return delaySamples_; }
    [[nodiscard]] float lookaheadMs() const noexcept { return lookaheadMs_; }

private:
    double sampleRate_ = 44100.0;
    int maxBlockSize_ = 0;
    int channels_ = 0;
    int capacity_ = 1;
    int writePos_ = 0;
    int delaySamples_ = 0;
    float lookaheadMs_ = 0.0f;
    float maxLookaheadMs_ = 0.0f;
    std::vector<float> buffer_; // interleaved by channel: [ch0..., ch1...] blocks of capacity
};

} // namespace supercomp::dsp