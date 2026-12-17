#include "EnsembleChorus.h"

#include <cmath>

namespace overlay80::stringmodel {

void EnsembleChorus::prepare (double newSampleRate)
{
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;

    chorusGen.prepare (sampleRate);
    vibratoGen.prepare (sampleRate);
    chorusGen.setRate (chorusRate);
    vibratoGen.setRate (vibratoRate);

    updateInputFilter();
    reset();
}

void EnsembleChorus::reset() noexcept
{
    for (auto& line : lines)
        line.fill (0.0f);

    for (auto& b : bbd)
        b = {};

    chorusGen.reset();
    vibratoGen.reset();

    writePos = 0;
    ifZ1 = ifZ2 = 0.0f;
}

void EnsembleChorus::updateInputFilter() noexcept
{
    // 12 kHz 2nd-order Butterworth (bilinear transform, prewarped).
    const float fc = juce::jmin (12000.0f, (float) sampleRate * 0.45f);
    const float w = juce::MathConstants<float>::twoPi * fc / (float) sampleRate;
    const float k = std::tan (w * 0.5f);
    const float root2 = juce::MathConstants<float>::sqrt2;
    const float norm = 1.0f / (1.0f + root2 * k + k * k);

    ifB0 = k * k * norm;
    ifB1 = 2.0f * ifB0;
    ifB2 = ifB0;
    ifA1 = 2.0f * (k * k - 1.0f) * norm;
    ifA2 = (1.0f - root2 * k + k * k) * norm;
}

float EnsembleChorus::processInputFilter (float x) noexcept
{
    const float y = ifB0 * x + ifZ1;
    ifZ1 = ifB1 * x - ifA1 * y + ifZ2;
    ifZ2 = ifB2 * x - ifA2 * y;
    return y;
}

float EnsembleChorus::readLine (int line, float delaySamples) const noexcept
{
    const float d = juce::jlimit (1.0f, (float) (kBufferSize - 2), delaySamples);

    float readPos = (float) writePos - d;
    if (readPos < 0.0f)
        readPos += (float) kBufferSize;

    const int i0 = (int) readPos;
    const float frac = readPos - (float) i0;
    const int i1 = (i0 + 1) % kBufferSize;

    const auto& buf = lines[(size_t) line];
    return buf[(size_t) i0] + frac * (buf[(size_t) i1] - buf[(size_t) i0]);
}

void EnsembleChorus::process (float* data, int numSamples) noexcept
{
    processImpl (data, nullptr, numSamples);
}

void EnsembleChorus::process (float* left, float* right, int numSamples) noexcept
{
    processImpl (left, right, numSamples);
}

void EnsembleChorus::processImpl (float* left, float* right, int numSamples) noexcept
{
    if (left == nullptr || numSamples <= 0)
        return;

    const float sr = (float) sampleRate;

    // Fade the wet path in with depth so 0 means exactly "no chorus".
    const float wetGain = mix * juce::jlimit (0.0f, 1.0f, depth);
    const float dryGain = 1.0f - wetGain;
    const float w = juce::jlimit (0.0f, 1.0f, width);
    const float bendNorm = 1.0f / std::tanh (1.3f);

    for (int i = 0; i < numSamples; ++i)
    {
        const float in = left[i];
        const float filtered = processInputFilter (in);

        // Charge-transfer characteristic of the bucket brigade: the input
        // saturates softly instead of clipping hard.
        const float bucketIn = std::tanh (filtered);

        for (auto& line : lines)
            line[(size_t) writePos] = bucketIn;

        chorusGen.advance();
        vibratoGen.advance();

        const float c[3] = { chorusGen.getPhase0(), chorusGen.getPhase120(), chorusGen.getPhase240() };
        const float v[3] = { vibratoGen.getPhase0(), vibratoGen.getPhase120(), vibratoGen.getPhase240() };

        float taps[3] = { 0.0f, 0.0f, 0.0f };

        for (int k = 0; k < 3; ++k)
        {
            // Same phase from both generators is summed on each BBD clock CV,
            // then bent by the diode in the clock VCO path.
            float u = (c[k] * 1.5f + v[k] * 0.15f) / 1.65f;
            u = std::tanh (u * 1.3f) * bendNorm;

            const float modMs = u * 1.65f * depth;
            const float delaySamples = juce::jmax (2.0f, (centreDelayMs + modMs) * 0.001f * sr);

            auto& b = bbd[(size_t) k];

            // Bucket brigade: the clock is stages / (2 * delay). Latch on
            // clock edges, hold in between, add clock noise.
            b.clockPhase += (float) bbdStages / (2.0f * delaySamples);
            b.clockBleed *= 0.7f; // clock edge couples in and decays

            if (b.clockPhase >= 1.0f)
            {
                b.clockPhase -= std::floor (b.clockPhase);
                b.hold = readLine (k, delaySamples);
                b.noise = (rng.nextFloat() - 0.5f) * 2.4e-4f;
                b.clockBleed = (rng.nextFloat() - 0.5f) * 1.6e-5f;
            }

            taps[k] = b.hold + b.noise + b.clockBleed;
        }

        const float monoWet = (taps[0] + taps[1] + taps[2]) / 3.0f;

        left[i] = in * dryGain + (monoWet + w * (0.5f * (taps[0] + taps[1]) - monoWet)) * wetGain;

        if (right != nullptr)
            right[i] = in * dryGain + (monoWet + w * (0.5f * (taps[1] + taps[2]) - monoWet)) * wetGain;

        if (++writePos >= kBufferSize)
            writePos = 0;
    }
}

} // namespace overlay80::stringmodel
