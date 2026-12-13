#include "Core/DrumScheduler.h"

#include <algorithm>
#include <cmath>

namespace beathouse
{

namespace
{
    int64_t floorDiv (int64_t value, int64_t divisor) noexcept
    {
        const auto quotient = value / divisor;
        const bool negativeRemainder = (value % divisor) != 0 && ((value < 0) != (divisor < 0));
        return negativeRemainder ? quotient - 1 : quotient;
    }
}

void DrumScheduler::prepare (double newSampleRate) noexcept
{
    sampleRate.store (newSampleRate > 0.0 ? newSampleRate : 48000.0);
    numPendingReleases = 0;
    expectedNextSample = 0;
    hasPosition = false;
}

void DrumScheduler::setPattern (const StepSequencer& grid) noexcept
{
    numHits = 0;
    droppedHits = 0;

    auto append = [this] (const Hit& hit)
    {
        if (numHits >= maxHits || hit.padIndex < 0 || hit.step < 0)
        {
            ++droppedHits;
            return;
        }

        auto& entry = hits[numHits++];
        entry.padIndex = std::min (hit.padIndex, percussionPadCount - 1);
        entry.step = hit.step;
        entry.velocity = std::clamp (hit.velocity, 1, 127);
        entry.timeOffsetMs = hit.timeOffsetMs;
    };

    for (const auto& hit : grid.hits())
        append (hit);

    for (const auto& ghost : grid.ghostHits())
    {
        Hit hit;
        hit.padIndex = ghost.padIndex;
        hit.step = ghost.step;
        hit.velocity = ghost.velocity;
        append (hit);
    }

    numPendingReleases = 0;
    hasPosition = false;
}

void DrumScheduler::clear() noexcept
{
    numHits = 0;
    droppedHits = 0;
    numPendingReleases = 0;
    hasPosition = false;
}

void DrumScheduler::setBars (int newBars) noexcept
{
    bars.store (std::clamp (newBars, 1, 64));
}

void DrumScheduler::queueRelease (int64_t absoluteSample, int padIndex) noexcept
{
    if (numPendingReleases >= maxPendingReleases)
    {
        // Steal the earliest release rather than leaving a voice stuck.
        int oldest = 0;

        for (int index = 1; index < numPendingReleases; ++index)
            if (pendingReleases[index].sample < pendingReleases[(size_t) oldest].sample)
                oldest = index;

        pendingReleases[(size_t) oldest] = { absoluteSample, padIndex };
        return;
    }

    pendingReleases[(size_t) numPendingReleases++] = { absoluteSample, padIndex };
}

void DrumScheduler::flushPendingReleases (int64_t blockStartSample, int numSamples,
                                          Event* outEvents, int& count, int maxOutEvents) noexcept
{
    const auto blockEnd = blockStartSample + numSamples;
    int kept = 0;

    for (int index = 0; index < numPendingReleases; ++index)
    {
        const auto pending = pendingReleases[(size_t) index];

        if (pending.sample >= blockEnd)
        {
            pendingReleases[(size_t) kept++] = pending;
            continue;
        }

        // Due now, or overdue after a gap: release at the start of this block.
        if (count < maxOutEvents)
        {
            const auto offset = std::clamp<int64_t> (pending.sample - blockStartSample, 0, numSamples - 1);
            outEvents[count++] = { (int) offset, pending.padIndex, 0, true };
        }
        else
        {
            ++droppedEvents;
        }
    }

    numPendingReleases = kept;
}

int DrumScheduler::renderBlock (int64_t blockStartSample, double bpm, bool playing,
                                int numSamples, Event* outEvents, int maxOutEvents) noexcept
{
    if (outEvents == nullptr || maxOutEvents <= 0 || numSamples <= 0)
        return 0;

    int count = 0;
    const auto blockEnd = blockStartSample + numSamples;

    // RT-BEGIN
    const auto rate = sampleRate.load();

    // A jump in the transport position (seek/loop) invalidates queued releases.
    if (hasPosition && blockStartSample != expectedNextSample)
    {
        for (int index = 0; index < numPendingReleases; ++index)
        {
            if (count < maxOutEvents)
                outEvents[count++] = { 0, pendingReleases[(size_t) index].padIndex, 0, true };
            else
                ++droppedEvents;
        }

        numPendingReleases = 0;
    }

    flushPendingReleases (blockStartSample, numSamples, outEvents, count, maxOutEvents);

    expectedNextSample = blockEnd;
    hasPosition = true;

    if (! playing || ! enabled.load() || numHits == 0)
        return count;

    const auto tempo = bpm > 0.0 ? bpm : 120.0;
    const auto samplesPerStep = (60.0 / tempo / 4.0) * rate;
    const auto stepsInLoop = (int64_t) std::max (1, bars.load()) * StepSequencer::kStepsPerBar;
    const auto loopLength = std::max (int64_t { 1 }, (int64_t) std::llround ((double) stepsInLoop * samplesPerStep));
    const auto gateSamples = std::max (int64_t { 1 }, (int64_t) std::llround (samplesPerStep * 0.25));

    for (int index = 0; index < numHits; ++index)
    {
        const auto& hit = hits[(size_t) index];
        const auto hitOffset = (int64_t) std::llround ((double) hit.step * samplesPerStep
                                                       + hit.timeOffsetMs * 0.001 * rate);

        auto iteration = floorDiv (blockStartSample - hitOffset, loopLength);

        for (int candidate = 0; candidate < 2; ++candidate, ++iteration)
        {
            const auto absolute = iteration * loopLength + hitOffset;

            if (absolute < blockStartSample || absolute >= blockEnd)
                continue;

            if (count >= maxOutEvents)
            {
                ++droppedEvents;
                continue;
            }

            outEvents[count++] = { (int) (absolute - blockStartSample), hit.padIndex, hit.velocity, false };
            queueRelease (absolute + gateSamples, hit.padIndex);
            totalTriggers.fetch_add (1, std::memory_order_relaxed);
        }
    }
    // RT-END

    return count;
}

} // namespace beathouse
