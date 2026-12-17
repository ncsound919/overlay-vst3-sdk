#pragma once

#include "mpm/Component.h"
#include "mpm/SaturationStage.h"
#include "mpm/Types.h"

#include <vector>
#include <memory>

namespace vocalprep
{

/// Adapter that runs an mpm::Component per channel at a fixed oversampled rate.
/// - Prepares once at construction/prepare with the oversampled spec.
/// - process() converts float -> double, runs component, converts double -> float.
/// - No allocations after prepare().
/// - Exposes base-rate latency and minOversampling() for PDC.
class MpmModel
{
public:
    struct Config
    {
        double sampleRate = 48000.0;      // base sample rate
        int maxBlockSize = 512;           // base max block size
        int numChannels = 2;
        int oversamplingFactor = 4;       // must be 1, 2, 4, 8, or 16
        mpm::SaturationStage::Params saturationParams = {};
    };

    explicit MpmModel (const Config& cfg);
    ~MpmModel() = default;

    MpmModel (const MpmModel&) = delete;
    MpmModel& operator= (const MpmModel&) = delete;
    MpmModel (MpmModel&&) = default;
    MpmModel& operator= (MpmModel&&) = default;

    /// Re-prepare if sample rate or block size changes.
    void prepare (double sampleRate, int maxBlockSize, int numChannels);

    /// Reset all component states (call when model changes or on transport stop).
    void reset();

    /// Process `numSamples` frames from `in` to `out` (interleaved or deinterleaved).
    /// `in` and `out` may alias for in-place processing.
    /// `numChannels` must match the prepared channel count.
    void process (const float* const* in, float* const* out, int numSamples, int numChannels);

    /// In-place version for single-channel or already-deinterleaved buffers.
    void process (float* const* io, int numSamples, int numChannels);

    /// Latency in *base-rate* samples (ceil of oversampled latency / oversamplingFactor).
    int latencySamplesBaseRate() const noexcept;

    /// Minimum oversampling factor required by the current component (1, 2, 4, 8, 16).
    int minOversampling() const noexcept;

    /// Get the oversampled sample rate.
    double oversampledSampleRate() const noexcept { return config_.sampleRate * config_.oversamplingFactor; }

    /// Get the oversampled max block size.
    int oversampledMaxBlockSize() const noexcept { return config_.maxBlockSize * config_.oversamplingFactor; }

    /// Access the per-channel components (for model switching, etc.).
    const std::vector<std::unique_ptr<mpm::Component>>& components() const noexcept { return components_; }
    std::vector<std::unique_ptr<mpm::Component>>& components() noexcept { return components_; }

    /// Set a new component for a specific channel (must be pre-prepared at the same spec).
    void setComponent (int channel, std::unique_ptr<mpm::Component> comp);

private:
    Config config_;
    std::vector<std::unique_ptr<mpm::Component>> components_;
    std::vector<std::vector<mpm::Sample>> scratch_;  // per-channel double scratch buffers
    int latencyBase_ = 0;
    int minOs_ = 1;
};

} // namespace vocalprep