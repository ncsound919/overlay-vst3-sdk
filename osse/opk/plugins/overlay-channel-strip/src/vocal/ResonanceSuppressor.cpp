#include "ResonanceSuppressor.h"

#include <algorithm>
#include <cmath>

namespace vocalprep
{

void ResonanceSuppressor::prepare (double sampleRate) noexcept
{
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
    reset ();
}

void ResonanceSuppressor::reset () noexcept
{
    for (auto& b : bands_)
    {
        b.freqHz        = 0.0f;
        b.targetGainDb  = 0.0f;
        b.currentGainDb = 0.0f;
        b.appliedGainDb = 0.0f;

        b.filterL.setSampleRate (sampleRate_);
        b.filterR.setSampleRate (sampleRate_);
        b.filterL.setIdentity ();
        b.filterR.setIdentity ();
        b.filterL.reset ();
        b.filterR.reset ();
    }

    attackSamples_  = 0.042f * (float) sampleRate_; // ResSpeed 50
    releaseSamples_ = 0.340f * (float) sampleRate_;
}

void ResonanceSuppressor::setBands (const ResonanceBand* bands, int numBands,
                                    float depthDb, float sensitivityDb, float sharpness,
                                    float speedPercent, float mixPercent) noexcept
{
    const float speed = std::max (0.0f, std::min (100.0f, speedPercent));
    attackSamples_    = std::max (1.0f, (80.0f - 0.75f * speed) * 0.001f * (float) sampleRate_);
    releaseSamples_   = std::max (1.0f, (600.0f - 5.2f * speed) * 0.001f * (float) sampleRate_);
    sharpness_        = std::max (0.1f, sharpness);

    const float mix = std::max (0.0f, std::min (100.0f, mixPercent)) / 100.0f;

    bool  claimed[kMaxBands] {};
    float newFreq[kMaxBands] {};
    float newTarget[kMaxBands] {};
    float newQ[kMaxBands] {};

    const int incoming = bands != nullptr ? std::min (numBands, kMaxBands) : 0;
    for (int n = 0; n < incoming; ++n)
    {
        const ResonanceBand& in = bands[n];
        if (in.freqHz <= 0.0f)
            continue;

        // Keep a slot on the same resonance across hops; a band that moved
        // less than 1/6 octave is the same peak.
        int   slot = -1;
        float best = 1.0e9f;
        for (int s = 0; s < kMaxBands; ++s)
        {
            if (claimed[s] || bands_[(size_t) s].freqHz <= 0.0f)
                continue;
            const float dist = std::fabs (std::log2 (in.freqHz / bands_[(size_t) s].freqHz));
            if (dist < 1.0f / 6.0f && dist < best)
            {
                best = dist;
                slot = s;
            }
        }

        if (slot < 0)
            for (int s = 0; s < kMaxBands; ++s)
                if (! claimed[s] && bands_[(size_t) s].freqHz <= 0.0f)
                {
                    slot = s;
                    break;
                }

        if (slot < 0)
            for (int s = 0; s < kMaxBands; ++s)
                if (! claimed[s] && bands_[(size_t) s].appliedGainDb == 0.0f)
                {
                    slot = s;
                    break;
                }

        if (slot < 0)
            continue;

        claimed[slot] = true;
        newFreq[slot] = in.freqHz;
        newQ[slot]    = in.q;

        const float excess = std::max (0.0f, in.excessDb - sensitivityDb);
        // Soft-knee engagement: a band eases in instead of switching on.
        constexpr float knee = 3.0f;
        float amount;
        if (excess <= 0.0f)
            amount = 0.0f;
        else if (excess < knee)
            amount = (excess * excess) / (2.0f * knee * 12.0f);
        else
            amount = (excess - 0.5f * knee) / 12.0f;
        amount             = std::min (1.0f, amount);
        newTarget[slot]    = -std::max (0.0f, depthDb) * amount * mix;
    }

    for (int s = 0; s < kMaxBands; ++s)
    {
        Band& b = bands_[(size_t) s];
        if (! claimed[s])
        {
            b.targetGainDb = 0.0f;
            if (std::fabs (b.currentGainDb) < 0.001f)
            {
                b.freqHz = 0.0f;
                b.q      = 0.0f;
            }
            continue;
        }

        b.targetGainDb = newTarget[s];
        b.q            = newQ[s];

        // Small detector wobble should not retune the filter; a real move
        // (or a fresh band) does.
        if (b.freqHz <= 0.0f || std::fabs (newFreq[s] - b.freqHz) > 0.01f * b.freqHz)
            b.freqHz = newFreq[s];
    }
}

void ResonanceSuppressor::tickControls (int numSamples) noexcept
{
    const float attack  = 1.0f - std::exp (-(float) numSamples / attackSamples_);
    const float release = 1.0f - std::exp (-(float) numSamples / releaseSamples_);

    for (auto& b : bands_)
    {
        const float k = b.targetGainDb < b.currentGainDb ? attack : release;
        b.currentGainDb += (b.targetGainDb - b.currentGainDb) * k;

        if (b.targetGainDb == 0.0f && std::fabs (b.currentGainDb) < 0.01f)
        {
            b.currentGainDb = 0.0f;
            if (b.appliedGainDb != 0.0f)
            {
                b.appliedGainDb = 0.0f;
                b.filterL.setIdentity ();
                b.filterR.setIdentity ();
                b.freqHz = 0.0f;
            }
        }

        if (b.freqHz > 0.0f && std::fabs (b.currentGainDb - b.appliedGainDb) > 0.05f)
        {
            b.appliedGainDb = b.currentGainDb;
            // The measured width sets the base Q; Sharpness biases selectivity
            // around it (6.0 is the neutral setting).
            const double bandQ =
                b.q > 0.0f ? std::max (0.3, std::min (18.0, (double) b.q * ((double) sharpness_ / 6.0)))
                           : (double) sharpness_;
            b.filterL.setPeaking ((double) b.freqHz, bandQ, (double) b.appliedGainDb);
            b.filterR.setPeaking ((double) b.freqHz, bandQ, (double) b.appliedGainDb);
        }
    }
}

void ResonanceSuppressor::process (float* left, float* right, int numSamples) noexcept
{
    if (left == nullptr || numSamples <= 0)
        return;

    int pos = 0;
    while (pos < numSamples)
    {
        const int chunk = std::min (kControlBlock, numSamples - pos);
        tickControls (chunk);

        for (auto& b : bands_)
        {
            if (b.appliedGainDb == 0.0f)
                continue;

            b.filterL.process (left + pos, chunk);
            if (right != nullptr)
                b.filterR.process (right + pos, chunk);
        }

        pos += chunk;
    }
}

int ResonanceSuppressor::numBands () const noexcept
{
    int n = 0;
    for (const auto& b : bands_)
        if (b.appliedGainDb != 0.0f)
            ++n;
    return n;
}

float ResonanceSuppressor::bandFreqHz (int slot) const noexcept
{
    return bands_[(size_t) (slot % kMaxBands)].freqHz;
}

float ResonanceSuppressor::bandReductionDb (int slot) const noexcept
{
    return -bands_[(size_t) (slot % kMaxBands)].appliedGainDb;
}

} // namespace vocalprep
