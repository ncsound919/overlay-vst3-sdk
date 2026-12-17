#include "StringModel.h"

#include <algorithm>
#include <cmath>

namespace overlay80::stringmodel {

namespace {
constexpr float kTwoPi = juce::MathConstants<float>::twoPi;
}

void StringModel::prepare (double newSampleRate)
{
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;

    // Longest string: 20 Hz, plus a little guard for the loop filter.
    const int needed = (int) std::ceil (sampleRate / 20.0) + 16;
    maxDelaySamples = juce::nextPowerOfTwo (needed);
    delayBuffer.assign ((size_t) maxDelaySamples, 0.0f);
    delayBufferB.assign ((size_t) maxDelaySamples, 0.0f);
    burstScratch.assign ((size_t) maxDelaySamples, 0.0f);

    reset();
    body.prepare (sampleRate);
    setBody (body01); // recompute resonators at the real sample rate
    updateLoopFilter();
    updateTuning();
}

void StringModel::reset() noexcept
{
    std::fill (delayBuffer.begin(), delayBuffer.end(), 0.0f);
    std::fill (delayBufferB.begin(), delayBufferB.end(), 0.0f);
    writePos = 0;
    apPrevIn = apPrevOut = 0.0f;
    apPrevInB = apPrevOutB = 0.0f;
    lpState = lpStateB = 0.0f;
    breathLp = 0.0f;
    prevBow = 0.0f;
    body.reset();
}

void StringModel::setFrequency (float hz) noexcept
{
    targetFrequency = juce::jlimit (20.0f, (float) (sampleRate * 0.45), hz);
}

void StringModel::setGlide (float glide01) noexcept
{
    glideTimeSec = juce::jlimit (0.0f, 1.0f, glide01) * 0.4f;
}

void StringModel::setDamping (float newDamping) noexcept
{
    damping01 = juce::jlimit (0.0f, 1.0f, newDamping);
    updateLoopFilter();
}

void StringModel::setBrightness (float newBrightness) noexcept
{
    brightness01 = juce::jlimit (0.0f, 1.0f, newBrightness);
    updateLoopFilter();
}

void StringModel::setBody (float newBody) noexcept
{
    body01 = juce::jlimit (0.0f, 1.0f, newBody);

    // Reference-inspired 3-band layout (see Resonator): low/mid/high ranges
    // with the BODY knob driving resonance and band gain.
    const float gain = -24.0f + 30.0f * body01;
    const float q = 1.0f + 6.0f * body01;

    body.setMode (ResonatorMode::Band);
    body.setBand (0, 134.0f, q, gain);
    body.setBand (1, 670.0f, q, gain - 3.0f);
    body.setBand (2, 3350.0f, q, gain - 6.0f);
}

void StringModel::setExcite (float newExcite) noexcept
{
    excite01 = juce::jlimit (0.0f, 1.0f, newExcite);
}

void StringModel::setDecay (float newDecay) noexcept
{
    decay01 = juce::jlimit (0.0f, 1.0f, newDecay);
    // Per-loop gain: 0.98 (short) .. 0.999 (very long). Always < 1.
    loopGain = juce::jlimit (0.9f, 0.9995f, 0.98f + 0.019f * decay01);
}

void StringModel::setPickPosition (float pos01) noexcept
{
    pickPosition = juce::jlimit (0.02f, 0.5f, pos01);
}

void StringModel::setBowPressure (float newPressure) noexcept
{
    bowPressure = juce::jlimit (0.0f, 1.0f, newPressure);
}

void StringModel::setBreath (float newBreath) noexcept
{
    breath01 = juce::jlimit (0.0f, 1.0f, newBreath);
}

void StringModel::setExpression (float newExpression) noexcept
{
    expression01 = juce::jlimit (0.0f, 1.0f, newExpression);
}

void StringModel::setDetune (float cents) noexcept
{
    detuneCents = juce::jlimit (0.0f, 50.0f, cents);
    updateTuning();
}

void StringModel::updateLoopFilter() noexcept
{
    // Heavier damping and darker brightness both lower the loop filter cutoff.
    dampingCoeff = juce::jlimit (0.1f, 0.95f,
                                0.9f - 0.7f * brightness01 + 0.1f * damping01);
    updateTuning();
}

void StringModel::updateTuning() noexcept
{
    computeLoopTuning ((double) currentFrequency, delaySamplesInt, allpassCoeff);

    const double detuned = (double) currentFrequency
                           * std::pow (2.0, (double) detuneCents / 1200.0);
    computeLoopTuning (detuned, delaySamplesIntB, allpassCoeffB);
}

void StringModel::computeLoopTuning (double hz, int& delayOut, float& coeffOut) const noexcept
{
    const double f = juce::jlimit (20.0, sampleRate * 0.45, hz);
    const double period = sampleRate / f;

    // Phase delay of the one-pole damping filter at f, in samples.
    const double w = juce::MathConstants<double>::twoPi * f / sampleRate;
    const double lpPhase = std::atan2 (-(double) dampingCoeff * std::sin (w),
                                       1.0 - (double) dampingCoeff * std::cos (w));
    const double lpDelay = lpPhase < 0.0 ? -lpPhase / w : 0.0;

    const double remaining = period - lpDelay;
    int n = (int) std::floor (remaining - 1.0);
    n = juce::jlimit (1, juce::jmax (1, maxDelaySamples - 4), n);

    const double frac = juce::jlimit (0.5, 1.999, remaining - (double) n);

    delayOut = n;
    coeffOut = (float) ((1.0 - frac) / (1.0 + frac));
}

void StringModel::pluck (float velocity) noexcept
{
    if (glideTimeSec <= 0.0001f)
        currentFrequency = targetFrequency;

    updateTuning();

    std::fill (delayBuffer.begin(), delayBuffer.end(), 0.0f);
    std::fill (delayBufferB.begin(), delayBufferB.end(), 0.0f);
    writePos = 0;
    lpState = lpStateB = 0.0f;
    apPrevIn = apPrevOut = apPrevInB = apPrevOutB = 0.0f;
    breathLp = 0.0f;
    prevBow = 0.0f;
    body.reset();

    const float vel = juce::jlimit (0.0f, 1.0f, velocity) * (0.3f + 0.7f * excite01) * 0.6f;

    // Both strings are struck by the same key, so they share one excitation
    // burst; only their loop lengths differ.
    const int lengthA = juce::jmax (4, delaySamplesInt);
    const int lengthB = juce::jmax (4, delaySamplesIntB);

    buildBurst (juce::jmax (lengthA, lengthB));
    writeBurst (delayBuffer, lengthA, juce::jmax (1, (int) ((float) lengthA * pickPosition)), vel);
    writeBurst (delayBufferB, lengthB, juce::jmax (1, (int) ((float) lengthB * pickPosition)), vel);
}

void StringModel::buildBurst (int length) noexcept
{
    // Filtered noise burst (classic KS excitation), kept in a preallocated
    // scratch so note-on stays allocation-free.
    const float lpCoeff = 0.25f + 0.6f * brightness01;
    float lp = 0.0f;

    for (int i = 0; i < length; ++i)
    {
        const float noise = rng.nextFloat() * 2.0f - 1.0f;
        lp += (1.0f - lpCoeff) * (noise - lp);
        burstScratch[(size_t) i] = lp;
    }
}

void StringModel::writeBurst (std::vector<float>& buffer, int length, int pickDelay,
                              float vel) const noexcept
{
    const int start = maxDelaySamples - length;

    for (int i = 0; i < length; ++i)
    {
        const int prev = (i - pickDelay + length) % length;
        buffer[(size_t) (start + i)] = (burstScratch[(size_t) i]
                                       - burstScratch[(size_t) prev]) * vel;
    }
}

void StringModel::setBowing (bool shouldBow) noexcept
{
    if (shouldBow && ! bowing)
        prevBow = 0.0f;
    bowing = shouldBow;
}

float StringModel::bowTable (float v) noexcept
{
    // Friction curve: strongest at zero relative velocity, falling with speed.
    const float mu = 0.6f / (1.0f + 40.0f * std::abs (v));
    return v >= 0.0f ? mu : -mu;
}

float StringModel::readDelayed (int samples) const noexcept
{
    int idx = writePos - samples;
    if (idx < 0)
        idx += maxDelaySamples;
    return delayBuffer[(size_t) idx];
}

float StringModel::readDelayedB (int samples) const noexcept
{
    int idx = writePos - samples;
    if (idx < 0)
        idx += maxDelaySamples;
    return delayBufferB[(size_t) idx];
}

float StringModel::processOne() noexcept
{
    const float delayedA = readDelayed (delaySamplesInt);
    const float delayedB = readDelayedB (delaySamplesIntB);

    // One-pole damping inside each loop.
    lpState += (1.0f - dampingCoeff) * (delayedA - lpState);
    lpStateB += (1.0f - dampingCoeff) * (delayedB - lpStateB);

    // Fractional delay (first-order allpass) for exact tuning.
    const float apInA = lpState;
    const float apOutA = allpassCoeff * (apInA - apPrevOut) + apPrevIn;
    apPrevIn = apInA;
    apPrevOut = apOutA;

    const float apInB = lpStateB;
    const float apOutB = allpassCoeffB * (apInB - apPrevOutB) + apPrevInB;
    apPrevInB = apInB;
    apPrevOutB = apOutB;

    float excitation = 0.0f;

    if (bowing)
    {
        const float atBowA = readDelayed (juce::jmax (1, delaySamplesInt / 7));
        const float atBowB = readDelayedB (juce::jmax (1, delaySamplesIntB / 7));
        const float atBow = 0.5f * (atBowA + atBowB);
        const float stringVel = (atBow - prevBow) * 12.0f;
        prevBow = atBow;

        // Breath pressure raises the bow speed and the friction drive.
        const float vRel = (0.18f + 0.04f * breath01) - stringVel;
        const float friction = bowTable (vRel);

        // Bow force plus breath/rosin noise so the stick-slip starts.
        excitation = friction * (0.15f + 0.85f * bowPressure)
                     * (0.4f + 0.6f * excite01) * 0.5f
                     * (1.0f + 0.8f * breath01)
                     * (0.6f + 0.4f * expression01);

        const float noise = rng.nextFloat() - 0.5f;
        breathLp += 0.12f * (noise - breathLp);
        excitation += noise * 0.0006f                    // rosin noise (neutral)
                     + breathLp * 0.004f * breath01;      // breathy component
    }

    const float writeA = juce::jlimit (-4.0f, 4.0f, excitation + apOutA * loopGain);
    const float writeB = juce::jlimit (-4.0f, 4.0f, excitation + apOutB * loopGain);

    delayBuffer[(size_t) writePos] = writeA;
    delayBufferB[(size_t) writePos] = writeB;
    if (++writePos >= maxDelaySamples)
        writePos = 0;

    // Twin strings are radiated together; the body colours the sum.
    const float radiated = 0.5f * (delayedA + delayedB);
    return body.process (radiated) * (0.35f + 0.65f * expression01);
}

void StringModel::render (float* out, int numSamples) noexcept
{
    if (out == nullptr || numSamples <= 0 || delayBuffer.empty())
        return;

    if (glideTimeSec > 0.0001f)
    {
        const float coeff = 1.0f - std::exp (-(float) numSamples
                                            / ((float) sampleRate * glideTimeSec));
        currentFrequency += (targetFrequency - currentFrequency) * coeff;
    }
    else
    {
        currentFrequency = targetFrequency;
    }

    updateTuning();

    for (int i = 0; i < numSamples; ++i)
        out[i] = processOne();
}

} // namespace overlay80::stringmodel
