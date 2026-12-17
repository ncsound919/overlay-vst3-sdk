#include "MicModel.h"

#include <algorithm>
#include <cmath>

namespace vocalprep
{

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kSpeedOfSound = 343.0;
constexpr double kRefDistanceM = 0.5;

static_assert ((MicModel::kFirTaps & (MicModel::kFirTaps - 1)) == 0,
               "V FIR length must be a power of two");
} // namespace

int MicModel::numProfiles() noexcept
{
    return capsule::kNumProfiles;
}

const MicModel::Profile& MicModel::profile (int index) noexcept
{
    return capsule::kProfiles[std::clamp (index, 0, capsule::kNumProfiles - 1)];
}

void MicModel::prepare (double sampleRate) noexcept
{
    sr_ = sampleRate > 0.0 ? sampleRate : 48000.0;
    for (auto& s : aSections_)
        s.setSampleRate (sr_);

    int best = 0;
    double bestErr = 1.0e30;
    for (int i = 0; i < capsule::kNumRates; ++i)
    {
        const double e = std::abs (std::log (sr_ / (double) capsule::kRates[i]));
        if (e < bestErr)
        {
            bestErr = e;
            best = i;
        }
    }
    rateIndex_ = best;

    dirty_ = true;
    resetPending_ = true;
    updateIfNeeded();
}

void MicModel::reset() noexcept
{
    resetFilterState();
    resetPending_ = false;
}

void MicModel::setPattern (float pattern) noexcept
{
    const float p = std::clamp (pattern, -1.0f, 1.0f);
    if (std::abs (p - pattern_) > 1.0e-6f)
    {
        pattern_ = p;
        dirty_ = true;
    }
}

void MicModel::setDistanceCm (float cm) noexcept
{
    const float d = std::clamp (cm, 1.0f, 100.0f);
    if (std::abs (d - distanceCm_) > 1.0e-6f)
    {
        distanceCm_ = d;
        dirty_ = true;
    }
}

void MicModel::setProfile (int index) noexcept
{
    const int i = std::clamp (index, 0, numProfiles() - 1);
    if (i != profileIndex_)
    {
        profileIndex_ = i;
        dirty_ = true;
        resetPending_ = true;
    }
}

void MicModel::setOutputGainDb (float db) noexcept
{
    outputGain_ = (float) std::pow (10.0, (double) db / 20.0);
}

void MicModel::setEnabled (bool on) noexcept
{
    if (on == enabled_)
        return;
    enabled_ = on;
    if (on)
        resetFilterState();
}

void MicModel::process (const float* front, const float* back, float* out, int n) noexcept
{
    processImpl (front, back, out, n);
}

void MicModel::process (float* x, int n) noexcept
{
    processImpl (x, nullptr, x, n);
}

void MicModel::updateIfNeeded() noexcept
{
    if (! dirty_)
        return;
    dirty_ = false;

    const auto& prof = profile (profileIndex_);
    neutral_ = prof.neutral;

    if (! neutral_ && prof.numAnchors > 0 && prof.anchors != nullptr)
    {
        const float p = std::clamp (pattern_, prof.patternMin, prof.patternMax);
        const capsule::PatternAnchor* a0 = &prof.anchors[0];
        const capsule::PatternAnchor* a1 = a0;
        float t = 0.0f;

        if (prof.numAnchors > 1)
        {
            if (p <= prof.anchors[0].pattern)
            {
                a1 = a0;
            }
            else if (p >= prof.anchors[prof.numAnchors - 1].pattern)
            {
                a0 = &prof.anchors[prof.numAnchors - 1];
                a1 = a0;
            }
            else
            {
                for (int i = 0; i + 1 < prof.numAnchors; ++i)
                {
                    if (p >= prof.anchors[i].pattern && p <= prof.anchors[i + 1].pattern)
                    {
                        a0 = &prof.anchors[i];
                        a1 = &prof.anchors[i + 1];
                        const float span = a1->pattern - a0->pattern;
                        t = span > 1.0e-9f ? (p - a0->pattern) / span : 0.0f;
                        break;
                    }
                }
            }
        }

        const float* v0 = a0->vTapsByRate[rateIndex_];
        const float* v1 = a1->vTapsByRate[rateIndex_];
        for (int i = 0; i < kFirTaps; ++i)
            vTaps_[i] = (1.0f - t) * v0[i] + t * v1[i];
        for (int i = 0; i < kFirTaps; ++i)
            vTapsRev_[i] = vTaps_[kFirTaps - 1 - i];
        for (int i = 0; i < kAParams; ++i)
            aParams_[i] = (1.0f - t) * a0->aParams[i] + t * a1->aParams[i];

        numASections_ = 0;
        int idx = 1; // aParams_[0] is the unused HPF frequency
        // The tables are designed at 48 kHz; at lower host rates a section
        // frequency can land above Nyquist and make the biquad unstable.
        const double maxF = std::max (1.0, sr_ * 0.49);
        const auto safeF = [maxF] (float log10f) -> float {
            return (float) std::min ((double) std::pow (10.0f, log10f), maxF);
        };
        const auto safeQ = [] (float log10q) -> float {
            return (float) std::clamp ((double) std::pow (10.0f, log10q), 0.05, 40.0);
        };

        // Read each value into a named local first: two idx++ in one call
        // leave the argument order unspecified.
        const float lowF = safeF (aParams_[idx++]);
        const float lowG = aParams_[idx++];
        aSections_[numASections_++].setShelfLow (lowF, 0.7071, lowG, 1.0);
        for (int i = 0; i < 6; ++i)
        {
            const float f = safeF (aParams_[idx++]);
            const float g = aParams_[idx++];
            const float q = safeQ (aParams_[idx++]);
            aSections_[numASections_++].setPeaking (f, q, g);
        }
        const float highF = safeF (aParams_[idx++]);
        const float highG = aParams_[idx++];
        aSections_[numASections_++].setShelfHigh (highF, 0.7071, highG, 1.0);

        updateProximity();
    }

    if (resetPending_)
    {
        resetFilterState();
        resetPending_ = false;
    }
}

void MicModel::updateProximity() noexcept
{
    const double r   = std::clamp ((double) distanceCm_, 1.0, 100.0) / 100.0;
    const double K   = kRefDistanceM / r;
    const double fz  = kSpeedOfSound / (2.0 * kPi * r);
    const double fp  = kSpeedOfSound / (2.0 * kPi * kRefDistanceM);
    const double gz  = 1.0 / std::tan (kPi * fz / sr_);
    const double gp  = 1.0 / std::tan (kPi * fp / sr_);
    const double den = 1.0 + gp;

    proxB0_ = (float) (K * (1.0 + gz) / den);
    proxB1_ = (float) (K * (1.0 - gz) / den);
    proxA1_ = (float) ((1.0 - gp) / den);
}

void MicModel::resetFilterState() noexcept
{
    for (auto& v : vHistory_)
        v = 0.0f;
    vPos_ = 0;
    proxX1_ = 0.0f;
    proxY1_ = 0.0f;
    for (auto& s : aSections_)
        s.reset();
}

float MicModel::processSample (float front, float rear) noexcept
{
    const float pressure = front + rear;
    if (neutral_)
        return pressure;

    const float gradient = front - rear;
    const float g = proxB0_ * gradient + proxB1_ * proxX1_ - proxA1_ * proxY1_;
    proxX1_ = gradient;
    proxY1_ = g;

    float diff = g - pressure;
    for (int i = 0; i < numASections_; ++i)
        diff = aSections_[i].processSample (diff);

    const float v = pressure + diff;

    vHistory_[vPos_] = v;
    vHistory_[vPos_ + kFirTaps] = v;
    const float* h = &vHistory_[vPos_ + 1];
    float acc0 = 0.0f, acc1 = 0.0f, acc2 = 0.0f, acc3 = 0.0f;
    for (int t = 0; t < kFirTaps; t += 4)
    {
        acc0 += vTapsRev_[t]     * h[t];
        acc1 += vTapsRev_[t + 1] * h[t + 1];
        acc2 += vTapsRev_[t + 2] * h[t + 2];
        acc3 += vTapsRev_[t + 3] * h[t + 3];
    }
    vPos_ = (vPos_ + 1) & (kFirTaps - 1);

    return acc0 + acc1 + acc2 + acc3;
}

void MicModel::processImpl (const float* front, const float* backOrNull, float* out, int n) noexcept
{
    updateIfNeeded();

    if (! enabled_)
    {
        if (backOrNull != nullptr)
            for (int i = 0; i < n; ++i)
                out[i] = front[i] + backOrNull[i];
        else
            for (int i = 0; i < n; ++i)
                out[i] = front[i];
        return;
    }

    if (backOrNull != nullptr)
        for (int i = 0; i < n; ++i)
            out[i] = processSample (front[i], backOrNull[i]) * outputGain_;
    else
        for (int i = 0; i < n; ++i)
            out[i] = processSample (front[i], 0.0f) * outputGain_;
}

} // namespace vocalprep
