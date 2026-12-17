// Ported from Mixology `Source/Dsp/OnsetDetector.cpp`. Framework glue only:
// `juce::ScopedNoDenormals` replaced by `opk::rt::ScopedNoDenormals`; the
// detection and tempo algorithms are unchanged.

#include "OnsetDetector.h"

#include <algorithm>
#include <cmath>

#include <opk/rt/ScopedNoDenormals.h>

namespace mixology
{
    namespace
    {
        constexpr double kSecondsPerMinute = 60.0;
    }

    std::vector<double> detectOnsetsSeconds (const float* samples, int numSamples,
                                             double sampleRate, double thresholdLinear)
    {
        std::vector<double> onsets;
        const int hop = static_cast<int> (std::lround (sampleRate * 0.002));
        const int win = hop * 2;
        if (hop <= 0 || win <= 0)
            return onsets;

        double prevEnergy = 0.0;
        int cooldown = 0;
        const int minInterOnset = static_cast<int> (std::lround (sampleRate * 0.08));

        for (int i = 0; i + win <= numSamples; i += hop)
        {
            if (cooldown > 0)
                cooldown -= hop;

            double sumSq = 0.0;
            for (int j = 0; j < win; ++j)
            {
                const double v = static_cast<double> (samples[i + j]);
                sumSq += v * v;
            }
            const double rms = std::sqrt (std::max (0.0, sumSq / win));
            const double flux = rms - prevEnergy;
            prevEnergy = rms;

            if (flux > thresholdLinear && cooldown <= 0)
            {
                onsets.push_back (i / sampleRate);
                cooldown = minInterOnset;
            }
        }
        return onsets;
    }

    TempoResult detectTempoAndBeatGrid (const float* samples, int numSamples, double sampleRate)
    {
        TempoResult result;
        const auto onsets = detectOnsetsSeconds (samples, numSamples, sampleRate, 0.05);
        if (onsets.size() < 2)
        {
            result.bpm = 120.0;
            result.beatGridSeconds = onsets;
            return result;
        }

        std::vector<double> validIntervals;
        for (size_t i = 1; i < onsets.size(); ++i)
        {
            double dt = onsets[i] - onsets[i - 1];
            while (dt < 0.3 && dt > 0.05) dt *= 2.0;
            while (dt > 1.0) dt *= 0.5;
            if (dt >= 0.3 && dt <= 1.0)
                validIntervals.push_back (dt);
        }

        if (validIntervals.empty())
        {
            result.bpm = 120.0;
            result.beatGridSeconds = onsets;
            return result;
        }

        std::sort (validIntervals.begin(), validIntervals.end());
        const double medianInterval = validIntervals[validIntervals.size() / 2];

        double clusterSum = 0.0;
        int clusterCount = 0;
        for (double dt : validIntervals)
            if (std::abs (dt - medianInterval) / medianInterval < 0.04)
            {
                clusterSum += dt;
                ++clusterCount;
            }
        const double refinedInterval = clusterCount > 0 ? clusterSum / clusterCount : medianInterval;

        result.bpm = kSecondsPerMinute / refinedInterval;
        const double firstBeat = onsets.front();
        const double durationSec = numSamples / sampleRate;
        for (double t = firstBeat; t <= durationSec; t += refinedInterval)
            result.beatGridSeconds.push_back (t);

        return result;
    }

    //==============================================================================
    void OnsetDetector::prepare (double sampleRate)
    {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : kFallbackSampleRate;
        hop_ = std::max (1, static_cast<int> (std::lround (sampleRate_ * 0.002)));
        win_ = hop_ * 2;
        ring_.assign (static_cast<size_t> (win_), 0.0f);
        onsetHistory_.assign (64, 0.0);
        intervalScratch_.assign (64, 0.0);
        reset();
    }

    void OnsetDetector::reset() noexcept
    {
        std::fill (ring_.begin(), ring_.end(), 0.0f);
        std::fill (onsetHistory_.begin(), onsetHistory_.end(), 0.0);
        ringPos_ = 0;
        sumSq_ = 0.0;
        sinceLastHop_ = 0;
        prevEnergy_ = 0.0;
        cooldown_ = 0;
        sampleCounter_ = 0;
        onsetHistoryCount_ = 0;
        onsetWrite_ = 0;
        lastOnsetSeconds_ = -1.0;
        bpm_ = 0.0;
    }

    void OnsetDetector::processBlock (const float* mono, int numSamples) noexcept
    {
        const opk::rt::ScopedNoDenormals noDenormals;
        if (numSamples <= 0 || mono == nullptr || ring_.empty() || win_ <= 0)
            return;

        const double hopSeconds = hop_ / sampleRate_;

        for (int i = 0; i < numSamples; ++i)
        {
            const float newValue = mono[i];
            const int oldestIdx = ringPos_;
            const double oldValue = static_cast<double> (ring_[static_cast<size_t> (oldestIdx)]);
            sumSq_ += static_cast<double> (newValue) * newValue - oldValue * oldValue;
            if (sumSq_ < 0.0)
                sumSq_ = 0.0;
            ring_[static_cast<size_t> (ringPos_)] = newValue;
            ringPos_ = (ringPos_ + 1) % win_;

            ++sampleCounter_;
            ++sinceLastHop_;

            if (sinceLastHop_ >= hop_)
            {
                sinceLastHop_ = 0;
                if (cooldown_ > 0)
                    cooldown_ -= hop_;

                const double rms = std::sqrt (std::max (0.0, sumSq_ / win_));
                const double flux = rms - prevEnergy_;
                prevEnergy_ = rms;

                if (flux > 0.08 && cooldown_ <= 0)
                {
                    const double seconds = static_cast<double> (sampleCounter_) / sampleRate_;
                    lastOnsetSeconds_ = seconds;
                    onsetHistory_[static_cast<size_t> (onsetWrite_)] = seconds;
                    onsetWrite_ = (onsetWrite_ + 1) % static_cast<int> (onsetHistory_.size());
                    if (onsetHistoryCount_ < static_cast<int> (onsetHistory_.size()))
                        ++onsetHistoryCount_;
                    cooldown_ = static_cast<int> (std::lround (sampleRate_ * 0.08));
                    (void) hopSeconds;
                    recomputeTempo();
                }
            }
        }
    }

    void OnsetDetector::recomputeTempo() noexcept
    {
        if (onsetHistoryCount_ < 2)
            return;

        const int cap = static_cast<int> (onsetHistory_.size());
        if (intervalScratch_.empty())
            return;
        int intervalCount = 0;
        const int maxIntervals = static_cast<int> (intervalScratch_.size());

        // Walk the ring oldest -> newest.
        const int count = onsetHistoryCount_;
        const int first = count < cap ? 0 : onsetWrite_;
        double prev = onsetHistory_[static_cast<size_t> (first)];
        for (int k = 1; k < count; ++k)
        {
            const int idx = (first + k) % cap;
            const double cur = onsetHistory_[static_cast<size_t> (idx)];
            double dt = cur - prev;
            prev = cur;
            while (dt < 0.3 && dt > 0.05) dt *= 2.0;
            while (dt > 1.0) dt *= 0.5;
            if (dt >= 0.3 && dt <= 1.0 && intervalCount < maxIntervals)
                intervalScratch_[static_cast<size_t> (intervalCount++)] = dt;
        }

        if (intervalCount == 0)
            return;

        std::sort (intervalScratch_.begin(), intervalScratch_.begin() + intervalCount);
        const double median = intervalScratch_[static_cast<size_t> (intervalCount / 2)];
        if (median > 0.0)
            bpm_ = kSecondsPerMinute / median;
    }
}
