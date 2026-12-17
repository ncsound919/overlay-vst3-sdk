#include "MpmModel.h"

#include <algorithm>
#include <cassert>
#include <cmath>

namespace vocalprep
{

MpmModel::MpmModel (const Config& cfg)
    : config_ (cfg)
{
    prepare (cfg.sampleRate, cfg.maxBlockSize, cfg.numChannels);
}

void MpmModel::prepare (double sampleRate, int maxBlockSize, int numChannels)
{
    config_.sampleRate = sampleRate;
    config_.maxBlockSize = maxBlockSize;
    config_.numChannels = numChannels;

    // Validate oversampling factor (power of two, 1..16)
    assert (config_.oversamplingFactor >= 1 && config_.oversamplingFactor <= 16);
    assert ((config_.oversamplingFactor & (config_.oversamplingFactor - 1)) == 0);

    const double osRate = sampleRate * config_.oversamplingFactor;

    mpm::ProcessSpec spec;
    spec.sampleRate = osRate;
    spec.maxBlockSize = maxBlockSize * config_.oversamplingFactor;  // os-rate block

    // Resize component and scratch arrays
    components_.resize (static_cast<size_t> (numChannels));
    scratch_.resize (static_cast<size_t> (numChannels));

    // Create default SaturationStage for each channel if not already set
    for (int ch = 0; ch < numChannels; ++ch)
    {
        if (! components_[static_cast<size_t> (ch)])
        {
            components_[static_cast<size_t> (ch)] = std::make_unique<mpm::SaturationStage> (config_.saturationParams);
        }
        components_[static_cast<size_t> (ch)]->prepare (spec);

        // Scratch buffer sized for host-rate block (float<->double conversion)
        scratch_[static_cast<size_t> (ch)].resize (static_cast<size_t> (maxBlockSize * config_.oversamplingFactor));
    }

    // Compute base-rate latency (ceiling of os latency / oversamplingFactor)
    int maxLatencyOs = 0;
    int minOs = 1;
    for (const auto& comp : components_)
    {
        if (comp)
        {
            maxLatencyOs = std::max (maxLatencyOs, comp->latencySamples());
            minOs = std::max (minOs, comp->minOversampling());
        }
    }

    // Ceiling division for base-rate latency
    latencyBase_ = (maxLatencyOs + config_.oversamplingFactor - 1) / config_.oversamplingFactor;
    minOs_ = minOs;

    // Assert that minOversampling is 1 inside the 4x domain (per §5.6 contract)
    // The component's minOversampling is relative to its *own* running rate.
    // Since we run at 4x, a component requiring 4x internally would need 16x total.
    // The contract requires minOversampling() == 1 at the 4x rate.
    assert (minOs_ == 1 && "mpm component requires additional oversampling beyond the 4x domain");
}

void MpmModel::reset()
{
    for (auto& comp : components_)
    {
        if (comp) comp->reset();
    }
    for (auto& buf : scratch_)
    {
        std::fill (buf.begin(), buf.end(), mpm::Sample{0});
    }
}

void MpmModel::process (const float* const* in, float* const* out, int numSamples, int numChannels)
{
    assert (numChannels == config_.numChannels);
    assert (numSamples >= 0);

    if (numSamples == 0) return;

    const int maxChunk = config_.maxBlockSize * config_.oversamplingFactor;

    for (int ch = 0; ch < numChannels; ++ch)
    {
        auto& comp = components_[static_cast<size_t> (ch)];
        auto& scratch = scratch_[static_cast<size_t> (ch)];

        if (! comp) continue;

        const float* inCh = in[ch];
        float* outCh = out[ch];

        int done = 0;
        while (done < numSamples)
        {
            const int chunk = std::min (numSamples - done, maxChunk);

            // Float -> double conversion (input)
            for (int i = 0; i < chunk; ++i)
            {
                scratch[static_cast<size_t> (i)] = static_cast<mpm::Sample> (inCh[done + i]);
            }

            // Process through the component at oversampled rate
            comp->process (scratch.data(), chunk);

            // Double -> float conversion (output)
            for (int i = 0; i < chunk; ++i)
            {
                outCh[done + i] = static_cast<float> (scratch[static_cast<size_t> (i)]);
            }

            done += chunk;
        }
    }
}

void MpmModel::process (float* const* io, int numSamples, int numChannels)
{
    process (const_cast<const float* const*> (io), io, numSamples, numChannels);
}

int MpmModel::latencySamplesBaseRate() const noexcept
{
    return latencyBase_;
}

int MpmModel::minOversampling() const noexcept
{
    return minOs_;
}

void MpmModel::setComponent (int channel, std::unique_ptr<mpm::Component> comp)
{
    assert (channel >= 0 && channel < config_.numChannels);
    assert (comp != nullptr);

    // The new component must already be prepared at the current oversampled spec
    comp->reset();
    components_[static_cast<size_t> (channel)] = std::move (comp);

    // Recompute latency and minOversampling
    int maxLatencyOs = 0;
    int minOs = 1;
    for (const auto& c : components_)
    {
        if (c)
        {
            maxLatencyOs = std::max (maxLatencyOs, c->latencySamples());
            minOs = std::max (minOs, c->minOversampling());
        }
    }
    latencyBase_ = (maxLatencyOs + config_.oversamplingFactor - 1) / config_.oversamplingFactor;
    minOs_ = minOs;

    // Assert contract: minOversampling() == 1 at the 4x rate
    assert (minOs_ == 1 && "mpm component requires additional oversampling beyond the 4x domain");
}

} // namespace vocalprep