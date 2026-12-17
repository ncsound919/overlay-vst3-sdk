#include "ResonanceDetector.h"

#include <algorithm>
#include <cmath>

namespace vocalprep
{

void ResonanceDetector::prepare (double sampleRate) noexcept
{
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;

    // Hop is fixed at 512 samples (FFT 2048, 75 % overlap); hysteresis is
    // specified in time so it survives every sample rate.
    const double hopSeconds = 512.0 / sampleRate_;
    attackFrames_  = std::max (1, (int) std::ceil (0.2 / hopSeconds));
    releaseFrames_ = attackFrames_;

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

void ResonanceDetector::reset () noexcept
{
    for (auto& s : slots_)
        s = Slot {};
    for (auto& b : packed_)
        b = ResonanceBand {};
    for (auto& v : levelDb_)
        v = -200.0f;
    for (auto& v : envelopeDb_)
        v = -200.0f;
    for (auto& v : deviationDb_)
        v = 0.0f;
    numActive_ = 0;
}

void ResonanceDetector::mapBins (double binHz, int numBins) noexcept
{
    binHz_   = binHz > 0.0 ? binHz : 1.0;
    numBins_ = numBins;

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

void ResonanceDetector::update (const float* magnitudeDb, int numBins, double binHz,
                                float sensitivityDb, float rangeLoHz, float rangeHiHz) noexcept
{
    if (magnitudeDb == nullptr || numBins < 8 || tableBands_ == 0)
        return;

    if (binHz != binHz_ || numBins != numBins_)
        mapBins (binHz, numBins);

    // 1/12-octave level: mean dB over each band's bins, smoothed over time so
    // a single noisy FFT frame cannot masquerade as a resonance.
    for (int b = 0; b < tableBands_; ++b)
    {
        const int s = binStart_[(size_t) b];
        const int e = binEnd_[(size_t) b];

        float sum = 0.0f;
        for (int k = s; k < e; ++k)
            sum += magnitudeDb[k];

        const float raw = sum / (float) (e - s);
        if (levelDb_[(size_t) b] < -199.0f)
            levelDb_[(size_t) b] = raw;
        else
            levelDb_[(size_t) b] += 0.35f * (raw - levelDb_[(size_t) b]);
    }

    // Masking baseline (Supa-Level Bark model): spread the band levels on the
    // Bark scale so a band under the masking threshold of its neighbours is
    // never treated as a resonance.
    constexpr int kBarkBands = 24;
    std::array<double, kBarkBands> barkPower {};
    std::array<int, kMaxTableBands> bandBark {};
    for (int b = 0; b < tableBands_; ++b)
    {
        const double hz   = centreHz_[(size_t) b];
        const double bark = 13.0 * std::atan (0.00076 * hz)
                            + 3.5 * std::atan ((hz / 7500.0) * (hz / 7500.0));
        const int index = std::clamp ((int) std::lround (bark), 0, kBarkBands - 1);
        bandBark[(size_t) b] = index;
        barkPower[(size_t) index] += std::pow (10.0, levelDb_[(size_t) b] / 10.0);
    }
    std::array<double, kBarkBands> maskThreshold {};
    for (int target = 0; target < kBarkBands; ++target)
    {
        double masked = 0.0;
        for (int masker = 0; masker < kBarkBands; ++masker)
        {
            const double dz = (double) (target - masker) + 0.474;
            const double spreadDb = 15.81 + 7.5 * dz - 17.5 * std::sqrt (1.0 + dz * dz);
            masked += barkPower[(size_t) masker] * std::pow (10.0, spreadDb / 10.0);
        }
        maskThreshold[(size_t) target] = 10.0 * std::log10 (std::max (masked, 1.0e-20)) - 12.0;
    }

    // Envelope: median of the +/-1 octave neighbourhood around each band,
    // raised to the masking threshold where that is higher.
    for (int b = 0; b < tableBands_; ++b)
    {
        float window[2 * kMedianRadius + 1];
        int   count = 0;
        for (int d = -kMedianRadius; d <= kMedianRadius; ++d)
        {
            const int j = std::min (tableBands_ - 1, std::max (0, b + d));
            window[count++] = levelDb_[(size_t) j];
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

        envelopeDb_[(size_t) b] = std::max (window[count / 2],
                                           (float) maskThreshold[(size_t) bandBark[(size_t) b]]);
        deviationDb_[(size_t) b] = levelDb_[(size_t) b] - envelopeDb_[(size_t) b];
    }

    // Candidate peaks on the 1/12-octave grid, strongest first.
    Candidate candidates[kMaxBands];
    int       numCandidates = 0;

    for (int b = 1; b < tableBands_ - 1; ++b)
    {
        const float f = centreHz_[(size_t) b];
        if (f < rangeLoHz || f > rangeHiHz)
            continue;
        if (levelDb_[(size_t) b] < -85.0f)
            continue;

        const float d = deviationDb_[(size_t) b];
        if (d <= sensitivityDb)
            continue;
        if (d < deviationDb_[(size_t) (b - 1)] || d < deviationDb_[(size_t) (b + 1)])
            continue;

        // Parabolic interpolation on the 1/12-octave grid.
        const float y0    = deviationDb_[(size_t) (b - 1)];
        const float y1    = d;
        const float y2    = deviationDb_[(size_t) (b + 1)];
        const float denom = y0 - 2.0f * y1 + y2;

        float delta = 0.0f;
        if (std::fabs (denom) > 1.0e-6f)
            delta = 0.5f * (y0 - y2) / denom;
        delta = std::max (-0.5f, std::min (0.5f, delta));

        const float freq = f * std::exp2 (delta / 12.0f);
        const float peak = y1 - 0.25f * (y0 - y2) * delta;

        // Half-power width of this peak on the smoothed band curve, so each
        // resonance gets a Q of its own instead of one global sharpness.
        const float half = levelDb_[(size_t) b] - 3.0f;
        int         lo   = b;
        int         hi   = b;
        while (lo > 0 && levelDb_[(size_t) (lo - 1)] >= half) --lo;
        while (hi < tableBands_ - 1 && levelDb_[(size_t) (hi + 1)] >= half) ++hi;
        const float bandwidth = std::max (1.0f, centreHz_[(size_t) hi] - centreHz_[(size_t) lo]);
        const float q         = std::max (0.7f, std::min (12.0f, freq / bandwidth));

        // Keep the strongest candidates, sorted descending.
        if (numCandidates < kMaxBands)
        {
            int pos = numCandidates;
            while (pos > 0 && candidates[pos - 1].excessDb < peak)
            {
                candidates[pos] = candidates[pos - 1];
                --pos;
            }
            candidates[pos].freqHz   = freq;
            candidates[pos].excessDb = peak;
            candidates[pos].q        = q;
            ++numCandidates;
        }
        else if (peak > candidates[kMaxBands - 1].excessDb)
        {
            int pos = kMaxBands - 1;
            while (pos > 0 && candidates[pos - 1].excessDb < peak)
            {
                candidates[pos] = candidates[pos - 1];
                --pos;
            }
            candidates[pos].freqHz   = freq;
            candidates[pos].excessDb = peak;
            candidates[pos].q        = q;
        }
    }

    // Enforce at least 1/6 octave between accepted peaks (strongest wins).
    Candidate accepted[kMaxBands];
    int       numAccepted = 0;
    for (int i = 0; i < numCandidates; ++i)
    {
        bool ok = true;
        for (int j = 0; j < numAccepted; ++j)
        {
            const float dist = std::fabs (std::log2 (candidates[i].freqHz / accepted[j].freqHz));
            if (dist < 1.0f / 6.0f)
            {
                ok = false;
                break;
            }
        }
        if (ok)
            accepted[numAccepted++] = candidates[i];
    }

    track (accepted, numAccepted);
}

void ResonanceDetector::track (const Candidate* candidates, int numCandidates) noexcept
{
    bool matched[kMaxBands] {};

    for (int i = 0; i < numCandidates; ++i)
    {
        int   best     = -1;
        float bestDist = 1.0e9f;

        for (int s = 0; s < kMaxBands; ++s)
        {
            if (matched[s] || (slots_[(size_t) s].hold <= 0 && ! slots_[(size_t) s].active))
                continue;

            const float dist = std::fabs (std::log2 (candidates[i].freqHz / slots_[(size_t) s].freqHz));
            if (dist < 1.0f / 6.0f && dist < bestDist)
            {
                bestDist = dist;
                best     = s;
            }
        }

        if (best < 0)
        {
            for (int s = 0; s < kMaxBands; ++s)
            {
                if (slots_[(size_t) s].hold <= 0 && ! slots_[(size_t) s].active)
                {
                    best = s;
                    break;
                }
            }
        }

        if (best < 0)
            continue;

        Slot& slot = slots_[(size_t) best];
        slot.freqHz = slot.hits > 0 ? slot.freqHz + 0.35f * (candidates[i].freqHz - slot.freqHz)
                                   : candidates[i].freqHz;
        slot.excessDb = candidates[i].excessDb;
        slot.q        = slot.hits > 0 ? slot.q + 0.35f * (candidates[i].q - slot.q)
                                      : candidates[i].q;
        slot.hits     = std::min (slot.hits + 1, 1000);
        slot.hold     = releaseFrames_;
        matched[best] = true;
    }

    for (int s = 0; s < kMaxBands; ++s)
    {
        Slot& slot = slots_[(size_t) s];
        if (matched[s])
        {
            if (slot.hits >= attackFrames_)
                slot.active = true;
            continue;
        }

        if (slot.hold > 0)
            --slot.hold;
        if (slot.hold <= 0)
            slot = Slot {};
    }

    // Publish only active bands, sorted by frequency.
    numActive_ = 0;
    for (int s = 0; s < kMaxBands; ++s)
    {
        if (! slots_[(size_t) s].active)
            continue;

        int pos = numActive_;
        while (pos > 0 && packed_[(size_t) (pos - 1)].freqHz > slots_[(size_t) s].freqHz)
        {
            packed_[(size_t) pos] = packed_[(size_t) (pos - 1)];
            --pos;
        }
        packed_[(size_t) pos].freqHz   = slots_[(size_t) s].freqHz;
        packed_[(size_t) pos].excessDb = slots_[(size_t) s].excessDb;
        packed_[(size_t) pos].active   = true;
        packed_[(size_t) pos].q        = slots_[(size_t) s].q;
        ++numActive_;
    }
    for (int i = numActive_; i < kMaxBands; ++i)
        packed_[(size_t) i] = ResonanceBand {};
}

} // namespace vocalprep
