#include "StaticResonance.h"

#include <algorithm>
#include <cmath>

namespace vocalprep
{

void StaticResonance::prepare (double sampleRate, int hopSize) noexcept
{
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
    hopSize_    = hopSize > 0 ? hopSize : 512;
    maxFrames_  = std::max (1, (int) std::ceil (4.0 * sampleRate_ / (double) hopSize_));

    const double hi = std::min (18000.0, sampleRate_ * 0.45);
    tableBands_     = 0;
    for (int n = 0; n < kMaxTableBands; ++n)
    {
        const double f = 31.5 * std::pow (2.0, (double) n / 12.0);
        if (f > hi)
            break;
        centreHz_[(size_t) tableBands_] = (float) f;
        ++tableBands_;
    }

    binHz_   = 0.0;
    numBins_ = 0;
    reset ();
}

void StaticResonance::reset () noexcept
{
    frames_ = 0;
    sumDb_.fill (0.0f);
    averageDb_.fill (-200.0f);

    capturing_.store (false, std::memory_order_relaxed);
    startRequest_.store (false, std::memory_order_relaxed);
    stopRequest_.store (false, std::memory_order_relaxed);
    progress_.store (-1.0f, std::memory_order_relaxed);

    publishAnalyzed (nullptr, 0);
}

void StaticResonance::startCapture () noexcept
{
    startRequest_.store (true, std::memory_order_release);
    stopRequest_.store (false, std::memory_order_release);
    capturing_.store (true, std::memory_order_release);
    progress_.store (0.0f, std::memory_order_relaxed);
}

void StaticResonance::stopCapture () noexcept
{
    stopRequest_.store (true, std::memory_order_release);
}

void StaticResonance::beginCapture () noexcept
{
    frames_ = 0;
    sumDb_.fill (0.0f);
    capturing_.store (true, std::memory_order_relaxed);
    progress_.store (0.0f, std::memory_order_relaxed);
}

void StaticResonance::mapBins (double binHz, int numBins) noexcept
{
    binHz_   = binHz > 0.0 ? binHz : 1.0;
    numBins_ = std::min (numBins, kMaxBins);

    const double halfBand = std::pow (2.0, 1.0 / 24.0);
    for (int b = 0; b < tableBands_; ++b)
    {
        const double f0 = (double) centreHz_[(size_t) b] / halfBand;
        const double f1 = (double) centreHz_[(size_t) b] * halfBand;

        int s = (int) std::floor (f0 / binHz_);
        int e = (int) std::ceil (f1 / binHz_);

        s = std::max (1, std::min (numBins_ - 1, s));
        e = std::max (s + 1, std::min (numBins_, e));

        binStart_[(size_t) b] = s;
        binEnd_[(size_t) b]   = e;
    }
}

void StaticResonance::update (const float* magnitudeDb, int numBins, double binHz,
                              float levelDb, float sensitivityDb,
                              float rangeLoHz, float rangeHiHz) noexcept
{
    if (startRequest_.exchange (false, std::memory_order_acq_rel))
        beginCapture ();

    if (stopRequest_.exchange (false, std::memory_order_acq_rel)
        && capturing_.load (std::memory_order_relaxed))
        finishCapture (sensitivityDb, rangeLoHz, rangeHiHz);

    if (! capturing_.load (std::memory_order_relaxed))
        return;

    if (magnitudeDb == nullptr || numBins <= 0 || levelDb <= -50.0f)
        return;

    if (numBins != numBins_ || binHz != binHz_)
        mapBins (binHz, numBins);

    for (int k = 0; k < numBins_; ++k)
        sumDb_[(size_t) k] += magnitudeDb[k];

    ++frames_;
    progress_.store (std::min (1.0f, (float) frames_ / (float) maxFrames_),
                     std::memory_order_relaxed);

    if (frames_ >= maxFrames_)
        finishCapture (sensitivityDb, rangeLoHz, rangeHiHz);
}

void StaticResonance::finishCapture (float sensitivityDb, float rangeLoHz,
                                     float rangeHiHz) noexcept
{
    capturing_.store (false, std::memory_order_relaxed);
    progress_.store (-1.0f, std::memory_order_relaxed);

    StaticBand picked[kMaxBands];
    int        numPicked = 0;

    if (frames_ > 0 && tableBands_ > 0)
    {
        const float inv = 1.0f / (float) frames_;
        for (int k = 0; k < numBins_; ++k)
            averageDb_[(size_t) k] = sumDb_[(size_t) k] * inv;

        // Fold the average spectrum onto the 1/12-octave grid.
        for (int b = 0; b < tableBands_; ++b)
        {
            const int s = binStart_[(size_t) b];
            const int e = binEnd_[(size_t) b];

            float sum = 0.0f;
            for (int k = s; k < e; ++k)
                sum += averageDb_[(size_t) k];

            tableLevel_[(size_t) b] = sum / (float) (e - s);
        }

        // Local envelope: median of the +/-1 octave neighbourhood.
        for (int b = 0; b < tableBands_; ++b)
        {
            float window[2 * kMedianRadius + 1];
            int   count = 0;
            for (int d = -kMedianRadius; d <= kMedianRadius; ++d)
            {
                const int j = std::min (tableBands_ - 1, std::max (0, b + d));
                window[count++] = tableLevel_[(size_t) j];
            }

            for (int i = 1; i < count; ++i)
            {
                const float v = window[i];
                int         j = i - 1;
                while (j >= 0 && window[j] > v)
                {
                    window[j + 1] = window[j];
                    --j;
                }
                window[j + 1] = v;
            }

            tableEnvelope_[(size_t) b]  = window[count / 2];
            tableDeviation_[(size_t) b] = tableLevel_[(size_t) b] - tableEnvelope_[(size_t) b];
        }

        struct Candidate
        {
            float freqHz   = 0.0f;
            float excessDb = 0.0f;
        };

        Candidate candidates[kMaxBands];
        int       numCandidates = 0;

        for (int b = 1; b < tableBands_ - 1; ++b)
        {
            const float f = centreHz_[(size_t) b];
            if (f < rangeLoHz || f > rangeHiHz)
                continue;
            if (tableLevel_[(size_t) b] < -90.0f)
                continue;

            const float d = tableDeviation_[(size_t) b];
            if (d <= sensitivityDb)
                continue;
            if (d < tableDeviation_[(size_t) (b - 1)]
                || d < tableDeviation_[(size_t) (b + 1)])
                continue;

            // Parabolic interpolation on the 1/12-octave grid.
            const float y0    = tableDeviation_[(size_t) (b - 1)];
            const float y1    = d;
            const float y2    = tableDeviation_[(size_t) (b + 1)];
            const float denom = y0 - 2.0f * y1 + y2;

            float delta = 0.0f;
            if (std::fabs (denom) > 1.0e-6f)
                delta = 0.5f * (y0 - y2) / denom;
            delta = std::max (-0.5f, std::min (0.5f, delta));

            Candidate c;
            c.freqHz   = f * std::exp2 (delta / 12.0f);
            c.excessDb = y1 - 0.25f * (y0 - y2) * delta;

            // Keep the strongest candidates, sorted descending.
            if (numCandidates < kMaxBands)
            {
                int pos = numCandidates;
                while (pos > 0 && candidates[pos - 1].excessDb < c.excessDb)
                {
                    candidates[pos] = candidates[pos - 1];
                    --pos;
                }
                candidates[pos] = c;
                ++numCandidates;
            }
            else if (c.excessDb > candidates[kMaxBands - 1].excessDb)
            {
                int pos = kMaxBands - 1;
                while (pos > 0 && candidates[pos - 1].excessDb < c.excessDb)
                {
                    candidates[pos] = candidates[pos - 1];
                    --pos;
                }
                candidates[pos] = c;
            }
        }

        // At least 1/6 octave between accepted peaks (strongest wins).
        Candidate accepted[kMaxBands];
        int       numAccepted = 0;
        for (int i = 0; i < numCandidates; ++i)
        {
            bool ok = true;
            for (int j = 0; j < numAccepted; ++j)
                if (std::fabs (std::log2 (candidates[i].freqHz / accepted[j].freqHz)) < 1.0f / 6.0f)
                {
                    ok = false;
                    break;
                }
            if (ok)
                accepted[numAccepted++] = candidates[i];
        }

        // Stable order for the state and the band list: frequency ascending.
        for (int i = 1; i < numAccepted; ++i)
        {
            const Candidate v = accepted[i];
            int             j = i - 1;
            while (j >= 0 && accepted[j].freqHz > v.freqHz)
            {
                accepted[j + 1] = accepted[j];
                --j;
            }
            accepted[j + 1] = v;
        }

        for (int i = 0; i < numAccepted; ++i)
        {
            picked[i].freqHz   = accepted[i].freqHz;
            picked[i].strength = std::max (0.0f, std::min (1.0f,
                                                         (accepted[i].excessDb - sensitivityDb) / 12.0f));
            ++numPicked;
        }
    }

    frames_ = 0;
    publishAnalyzed (picked, numPicked);
}

void StaticResonance::publishAnalyzed (const StaticBand* bands, int count) noexcept
{
    const int n = std::max (0, std::min (count, kMaxBands));

    analyzedSeq_.fetch_add (1, std::memory_order_release);
    for (int i = 0; i < kMaxBands; ++i)
    {
        analyzedFreq_[(size_t) i].store (i < n ? bands[i].freqHz : 0.0f, std::memory_order_relaxed);
        analyzedStrength_[(size_t) i].store (i < n ? bands[i].strength : 0.0f, std::memory_order_relaxed);
    }
    analyzedCount_.store (n, std::memory_order_relaxed);
    analyzedSeq_.fetch_add (1, std::memory_order_release);
}

int StaticResonance::readAnalyzed (StaticBand* dest, int maxBands) const noexcept
{
    if (dest == nullptr || maxBands <= 0)
        return 0;

    for (int attempt = 0; attempt < 8; ++attempt)
    {
        const unsigned s1 = analyzedSeq_.load (std::memory_order_acquire);
        if ((s1 & 1u) != 0)
            continue;

        const int n = std::min (analyzedCount_.load (std::memory_order_relaxed), maxBands);
        for (int i = 0; i < n; ++i)
        {
            dest[i].freqHz   = analyzedFreq_[(size_t) i].load (std::memory_order_relaxed);
            dest[i].strength = analyzedStrength_[(size_t) i].load (std::memory_order_relaxed);
        }

        if (analyzedSeq_.load (std::memory_order_acquire) == s1)
            return n;
    }

    return 0; // a capture finished underneath us; try again on the next call
}

void StaticResonance::applyAnalyzed () noexcept
{
    StaticBand bands[kMaxBands];
    const int  n = readAnalyzed (bands, kMaxBands);
    publishHeld (bands, n);
}

void StaticResonance::clearHeld () noexcept
{
    publishHeld (nullptr, 0);
}

StaticBand StaticResonance::heldBand (int index) const noexcept
{
    if (index < 0 || index >= heldCount_.load (std::memory_order_acquire))
        return StaticBand {};

    StaticBand band;
    band.freqHz   = uiHeldFreq_[(size_t) index].load (std::memory_order_relaxed);
    band.strength = uiHeldStrength_[(size_t) index].load (std::memory_order_relaxed);
    return band;
}

void StaticResonance::setHeld (const StaticBand* bands, int numBands) noexcept
{
    publishHeld (bands, numBands);
}

void StaticResonance::publishHeld (const StaticBand* bands, int count) noexcept
{
    Snapshot s;
    s.count = std::max (0, std::min (count, kMaxBands));
    for (int i = 0; i < s.count; ++i)
    {
        s.bands[(size_t) i].freqHz   = std::max (0.0f, bands[i].freqHz);
        s.bands[(size_t) i].strength = std::max (0.0f, std::min (1.0f, bands[i].strength));
    }

    for (int i = 0; i < kMaxBands; ++i)
    {
        uiHeldFreq_[(size_t) i].store (i < s.count ? s.bands[(size_t) i].freqHz : 0.0f,
                                      std::memory_order_relaxed);
        uiHeldStrength_[(size_t) i].store (i < s.count ? s.bands[(size_t) i].strength : 0.0f,
                                          std::memory_order_relaxed);
    }
    heldCount_.store (s.count, std::memory_order_release);

    // Claim a free ring slot for the audio side. At most two slots are in use
    // (one published, one being read), so a four-slot ring always has one.
    unsigned mask = heldFreeMask_.load (std::memory_order_acquire);
    int      slot = -1;
    while (mask != 0)
    {
        int candidate = 0;
        while (((mask >> candidate) & 1u) == 0)
            ++candidate;

        if (heldFreeMask_.compare_exchange_weak (mask, mask & ~(1u << candidate),
                                                std::memory_order_acq_rel))
        {
            slot = candidate;
            break;
        }
    }

    if (slot < 0)
        return;

    heldSlots_[(size_t) slot] = s;
    const int old = heldPublished_.exchange (slot, std::memory_order_acq_rel);
    if (old >= 0)
        heldFreeMask_.fetch_or (1u << old, std::memory_order_release);
}

int StaticResonance::fetchHeldBands (StaticBand* dest, int maxBands) noexcept
{
    if (dest == nullptr || maxBands <= 0)
        return 0;

    const int slot = heldPublished_.exchange (-1, std::memory_order_acq_rel);
    if (slot >= 0)
    {
        heldCache_ = heldSlots_[(size_t) slot];
        heldFreeMask_.fetch_or (1u << slot, std::memory_order_release);
    }

    const int n = std::min (maxBands, heldCache_.count);
    for (int i = 0; i < n; ++i)
        dest[i] = heldCache_.bands[(size_t) i];
    return n;
}

} // namespace vocalprep
