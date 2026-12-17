#include "GranularLayerProcessor.h"

#include <algorithm>
#include <cmath>

namespace overlay80::granular {

namespace {

float to01 (float v) noexcept { return juce::jlimit (0.0f, 1.0f, v / 100.0f); }
float square (float x) noexcept { return x * x; }

float midiToHz (float note) noexcept
{
    return 440.0f * std::exp2 ((note - 69.0f) / 12.0f);
}

float polyBlep (float t, float dt) noexcept
{
    if (dt <= 0.0f)
        return 0.0f;

    if (t < dt)
    {
        t /= dt;
        return t + t - t * t - 1.0f;
    }

    if (t > 1.0f - dt)
    {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }

    return 0.0f;
}

float sawWave (float t, float dt) noexcept
{
    return 2.0f * t - 1.0f - polyBlep (t, dt);
}

float pulseWave (float t, float dt, float pulseWidth) noexcept
{
    float value = t < pulseWidth ? 1.0f : -1.0f;
    value += polyBlep (t, dt);

    auto t2 = t - pulseWidth;
    if (t2 < 0.0f)
        t2 += 1.0f;

    value -= polyBlep (t2, dt);
    return value;
}

// log(cosh(x)), the antiderivative of tanh, written to stay finite for large x.
float logCosh (float x) noexcept
{
    const float a = std::abs (x);
    return a - 0.69314718056f + std::log1p (std::exp (-2.0f * a));
}

// First-order antiderivative anti-aliasing: the average of tanh over the step
// from the last input to this one. It removes the drive harmonics that fold
// above Nyquist without oversampling or extra buffers.
float adaaTanh (float x, float& previous) noexcept
{
    const float f = logCosh (x);
    const float fPrev = logCosh (previous);
    const float dx = x - previous;

    const float y = std::abs (dx) > 1.0e-5f
                        ? (f - fPrev) / dx
                        : std::tanh (0.5f * (x + previous));

    previous = x;
    return y;
}

} // namespace

void GranularLayerProcessor::TptFilter::set (float cutoffHz, float resonance01) noexcept
{
    const auto cutoff = juce::jlimit (10.0f, sr * 0.45f, cutoffHz);
    const auto res = juce::jlimit (0.0f, 0.95f, resonance01);

    const auto g = std::tan (juce::MathConstants<float>::pi * cutoff / sr);
    k = 2.0f - 2.0f * res;

    a1 = 1.0f / (1.0f + g * (g + k));
    a2 = g * a1;
    a3 = g * a2;
}

void GranularLayerProcessor::TptFilter::process (float v0, float& low, float& band, float& high) noexcept
{
    const auto v3 = v0 - ic2;
    const auto v1 = a1 * ic1 + a2 * v3;
    const auto v2 = ic2 + a2 * ic1 + a3 * v3;

    ic1 = 2.0f * v1 - ic1;
    ic2 = 2.0f * v2 - ic2;

    low = v2;
    band = v1;
    high = v0 - k * v1 - v2;
}

float GranularLayerProcessor::windowAt (int type, float phase01) noexcept
{
    const float x = juce::jlimit (0.0f, 1.0f, phase01);

    switch (type)
    {
        case 1: // Tukey (alpha 0.5): flat top with cosine shoulders.
        {
            constexpr float alpha = 0.5f;
            if (x < alpha * 0.5f)
                return 0.5f * (1.0f + std::cos (juce::MathConstants<float>::pi
                                               * (2.0f * x / alpha - 1.0f)));
            if (x > 1.0f - alpha * 0.5f)
                return 0.5f * (1.0f + std::cos (juce::MathConstants<float>::pi
                                               * (2.0f * x / alpha - 2.0f / alpha + 1.0f)));
            return 1.0f;
        }

        case 2: // Triangle
            return 1.0f - std::abs (2.0f * x - 1.0f);

        case 3: // Expo: fast rise then exponential decay (plucked character).
        {
            if (x < 0.08f)
                return x / 0.08f;
            return std::exp (-3.2f * (x - 0.08f) / 0.92f);
        }

        case 4: // Rectangular (transient-retaining; deliberately clicky).
            return 1.0f;

        case 0:
        default: // Hann
            return 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * x);
    }
}

void GranularLayerProcessor::prepare (double newSampleRate, int maximumBlock)
{
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
    maximumBlockSize = juce::jmax (1, maximumBlock);

    maxSourceLength = (int) std::ceil (sampleRate) + 8;
    source.assign ((size_t) maxSourceLength, 0.0f);

    for (int type = 0; type < numWindowTypes; ++type)
    {
        auto& table = windows[(size_t) type];
        table.resize ((size_t) windowSize);

        for (int i = 0; i < windowSize; ++i)
            table[(size_t) i] = windowAt (type, (float) i / (float) (windowSize - 1));
    }

    filterL[0].setSampleRate (sampleRate);
    filterL[1].setSampleRate (sampleRate);
    filterR[0].setSampleRate (sampleRate);
    filterR[1].setSampleRate (sampleRate);

    reset();
}

void GranularLayerProcessor::reset() noexcept
{
    for (auto& grain : grains)
    {
        grain.active = false;
        grain.age = 0;
    }

    sourceLength = 0;
    sourceFrequency = 0.0f;
    sourceWaveform = -1;
    needsSourceRebuild = true;

    spawnAccumulator = 0.0f;
    grainLengthSamples = 0;
    scanPosition = 0.0f;
    rngState = 0x1234567u;

    midiNote = -1;
    velocity = 0.85f;
    currentFrequency = 440.0f;
    targetFrequency = 440.0f;
    glideCoefficient = 1.0f;

    envStage = EnvStage::idle;
    envValue = 0.0f;

    cutoffSmoother = {};
    driveSmoother = {};
    smoothersInitialised = false;
    lastDriveL = 0.0f;
    lastDriveR = 0.0f;

    for (auto& f : filterL)
        f.reset();
    for (auto& f : filterR)
        f.reset();

    active = false;
}

void GranularLayerProcessor::noteOn (int note, float velocity01) noexcept
{
    const bool wasSounding = active && envStage != EnvStage::idle;

    midiNote = note;
    velocity = juce::jlimit (0.0f, 1.0f, velocity01);

    if (! wasSounding)
        currentFrequency = midiToHz ((float) note);

    targetFrequency = midiToHz ((float) note);

    for (auto& grain : grains)
    {
        grain.active = false;
        grain.age = 0;
    }

    spawnAccumulator = 0.0f;
    scanPosition = 0.0f;
    envStage = EnvStage::attack;
    envValue = 0.0f;
    needsSourceRebuild = true;

    rngState = 0x9E3779B9u ^ ((juce::uint32) (note + 1) * 2654435761u);
    lastDriveL = 0.0f;
    lastDriveR = 0.0f;

    for (auto& f : filterL)
        f.reset();
    for (auto& f : filterR)
        f.reset();

    active = true;
}

void GranularLayerProcessor::noteOff() noexcept
{
    if (envStage != EnvStage::idle)
        envStage = EnvStage::release;
}

void GranularLayerProcessor::updateEnvelopeParams (const GranularLayerParams& params) noexcept
{
    const auto coefficientFor = [this] (float seconds)
    {
        return 1.0f - std::exp (-1.0f / (juce::jmax (0.001f, seconds) * (float) sampleRate));
    };

    const float a = to01 (params.attack);
    const float d = to01 (params.decay);
    const float r = to01 (params.release);

    attackCoefficient = coefficientFor (0.002f + square (a) * 3.0f);
    decayCoefficient = coefficientFor (0.02f + square (d) * 4.0f);
    releaseCoefficient = coefficientFor (0.01f + square (r) * 6.0f);
    envSustain = 0.02f + 0.98f * to01 (params.sustain);
}

float GranularLayerProcessor::nextEnvelope() noexcept
{
    switch (envStage)
    {
        case EnvStage::attack:
            envValue += (1.25f - envValue) * attackCoefficient;
            if (envValue >= 1.0f)
            {
                envValue = 1.0f;
                envStage = EnvStage::decay;
            }
            break;

        case EnvStage::decay:
            envValue += (envSustain - envValue) * decayCoefficient;
            if (std::abs (envValue - envSustain) < 0.0005f)
            {
                envValue = envSustain;
                envStage = EnvStage::sustain;
            }
            break;

        case EnvStage::sustain:
            envValue = envSustain;
            break;

        case EnvStage::release:
            envValue += (0.0f - envValue) * releaseCoefficient;
            if (envValue < 0.0005f)
            {
                envValue = 0.0f;
                envStage = EnvStage::idle;
            }
            break;

        case EnvStage::idle:
        default:
            envValue = 0.0f;
            break;
    }

    return envValue;
}

void GranularLayerProcessor::rebuildSource (int waveformIndex, float frequency,
                                            float maxPlaybackRate) noexcept
{
    if (source.empty())
        return;

    const float freq = juce::jlimit (1.0f, (float) sampleRate * 0.45f, frequency);
    const int maxLen = juce::jmax (64, maxSourceLength - 4);

    int cycles = juce::jmax (4, (int) std::lround ((double) freq * 0.35));
    int length = (int) std::lround ((double) cycles * sampleRate / (double) freq);

    if (length > maxLen)
    {
        length = maxLen;
        cycles = juce::jmax (1, (int) std::floor ((double) length * (double) freq / sampleRate));
    }

    cycles = juce::jmax (1, cycles);
    length = juce::jmax (16, juce::jmin (length, maxLen));

    // Force an exact integer number of cycles over the loop: the tiny tuning
    // offset is folded into sourceFrequency so grain playback stays in tune.
    const double increment = (double) cycles / (double) length;
    sourceFrequency = (float) ((double) sampleRate * increment);

    double phase = 0.0;

    for (int i = 0; i < length; ++i)
    {
        const float t = (float) phase;
        const float dt = (float) increment;
        float value = 0.0f;

        switch (waveformIndex)
        {
            case 1: // Pulse
                value = pulseWave (t, dt, 0.35f);
                break;

            case 2: // Triangle
                value = 1.0f - 4.0f * std::abs (t - 0.5f);
                break;

            case 3: // Sine ("AIR")
                value = std::sin (juce::MathConstants<float>::twoPi * t);
                break;

            case 4: // Wavetable character: a few weighted harmonics.
                for (int h = 1; h <= 8; ++h)
                    value += std::sin (juce::MathConstants<float>::twoPi * (float) h * t)
                             / (float) h * (h % 2 == 0 ? 0.5f : 0.8f);
                value *= 0.5f;
                break;

            case 5: // String character: mellow triangle plus a little saw.
                value = 0.6f * (1.0f - 4.0f * std::abs (t - 0.5f)) + 0.25f * sawWave (t, dt);
                break;

            case 6: // Grain character: bright saw with odd-harmonic sparkle.
                value = 0.6f * (sawWave (t, dt)
                                + 0.3f * std::sin (juce::MathConstants<float>::twoPi * 5.0f * t)
                                + 0.15f * std::sin (juce::MathConstants<float>::twoPi * 11.0f * t));
                break;

            case 0: // Saw ("PAD")
            default:
                value = sawWave (t, dt);
                break;
        }

        source[(size_t) i] = value;

        phase += increment;
        if (phase >= 1.0)
            phase -= 1.0;
    }

    // Anti-alias the loop for the highest grain playback rate: shimmer and
    // pitch jitter can read the source several times faster than real time.
    // Two cascaded 2-pole low-passes give 24 dB/oct; a second pass lets the
    // loop-boundary filter state settle.
    const float nyquistGuard = (float) sampleRate * 0.45f;
    const float antiAliasCutoff = juce::jlimit (400.0f, nyquistGuard,
                                                nyquistGuard / juce::jmax (1.0f, maxPlaybackRate));

    if (antiAliasCutoff < nyquistGuard * 0.98f)
    {
        TptFilter stage1, stage2;
        stage1.setSampleRate (sampleRate);
        stage2.setSampleRate (sampleRate);
        stage1.set (antiAliasCutoff, 0.0f);
        stage2.set (antiAliasCutoff, 0.0f);

        for (int pass = 0; pass < 2; ++pass)
        {
            for (int i = 0; i < length; ++i)
            {
                float low, band, high;
                stage1.process (source[(size_t) i], low, band, high);
                stage2.process (low, low, band, high);

                if (pass == 1)
                    source[(size_t) i] = low;
            }
        }
    }

    sourceLength = length;
    sourceWaveform = waveformIndex;
    needsSourceRebuild = false;
}

float GranularLayerProcessor::readSource (double position) const noexcept
{
    if (sourceLength <= 1)
        return 0.0f;

    double wrapped = position;
    if (wrapped < 0.0 || wrapped >= (double) sourceLength)
    {
        wrapped = std::fmod (wrapped, (double) sourceLength);
        if (wrapped < 0.0)
            wrapped += (double) sourceLength;
    }

    const int i0 = (int) wrapped;
    const int i1 = (i0 + 1) % sourceLength;
    const float frac = (float) (wrapped - (double) i0);

    const float s0 = source[(size_t) i0];
    const float s1 = source[(size_t) i1];
    return s0 + (s1 - s0) * frac;
}

float GranularLayerProcessor::nextRandom() noexcept
{
    rngState = rngState * 1664525u + 1013904223u;
    return (float) (rngState >> 8) / (float) (1u << 24);
}

void GranularLayerProcessor::spawnGrain (const GranularLayerParams& params) noexcept
{
    Grain* grain = nullptr;

    for (auto& g : grains)
    {
        if (! g.active)
        {
            grain = &g;
            break;
        }
    }

    if (grain == nullptr)
    {
        // Steal the grain that has lived longest (closest to finishing).
        grain = &grains[0];
        for (auto& g : grains)
            if (g.age > grain->age)
                grain = &g;
    }

    const float shimmer01 = to01 (params.shimmer);
    const float drift01 = to01 (params.drift);
    const float jitter01 = to01 (params.pitchJitter);

    const float shimmerSemitones = shimmer01 * 12.0f;
    const float jitterSemitones = (nextRandom() * 2.0f - 1.0f) * jitter01 * 12.0f;
    const float driftCents = (nextRandom() * 2.0f - 1.0f) * drift01 * 35.0f;

    const float baseRate = sourceFrequency > 1.0f ? currentFrequency / sourceFrequency : 1.0f;
    const float rate = juce::jlimit (0.05f, 8.0f,
                                    baseRate * std::exp2 ((shimmerSemitones
                                                          + jitterSemitones
                                                          + driftCents / 100.0f) / 12.0f));

    const bool reversed = nextRandom() < to01 (params.reverse);
    grain->reverse = reversed;
    grain->rate = reversed ? -rate : rate;

    // Position: scan point plus spray scatter. Freeze pins the read head.
    const float spray01 = to01 (params.spray);
    const float offset = params.freeze ? 0.0f
                                      : (nextRandom() * 2.0f - 1.0f) * spray01 * 0.5f;
    float position01 = scanPosition + offset;
    position01 -= std::floor (position01);

    grain->position = (double) position01 * (double) juce::jmax (1, sourceLength - 1);

    // Slight per-grain length variation keeps dense clouds from phase-locking.
    // Clamped to the overlap-capped base length so the grain pool never chokes.
    const float lengthJitter = 1.0f + (nextRandom() * 2.0f - 1.0f) * 0.25f * spray01;
    grain->length = juce::jlimit (16,
                                 juce::jmax (16, grainLengthSamples),
                                 (int) std::lround ((float) grainLengthSamples * lengthJitter));

    grain->age = 0;
    grain->windowPos = 0.0f;
    grain->windowInc = (float) (windowSize - 1) / (float) juce::jmax (1, grain->length);
    grain->windowType = juce::jlimit (0, numWindowTypes - 1, params.windowShape);

    const float width01 = to01 (params.width);
    const float panPosition = juce::jlimit (0.0f, 1.0f,
                                           0.5f + (nextRandom() * 2.0f - 1.0f) * 0.5f * width01);
    grain->gainL = std::sqrt (1.0f - panPosition);
    grain->gainR = std::sqrt (panPosition);

    grain->active = true;
}

void GranularLayerProcessor::render (juce::AudioBuffer<float>& buffer,
                                     int startSample,
                                     int numSamples,
                                     const GranularLayerParams& params) noexcept
{
    if (! active || numSamples <= 0 || buffer.getNumChannels() < 1)
        return;

    jassert (maximumBlockSize <= 0 || numSamples <= maximumBlockSize);

    juce::ScopedNoDenormals noDenormals;

    updateEnvelopeParams (params);

    targetFrequency = midiToHz ((float) midiNote
                                + std::round (params.octave) * 12.0f
                                + params.transposeSemitones
                                + params.pitchBendSemitones);

    const float glide01 = to01 (params.glide);
    glideCoefficient = glide01 > 0.001f
        ? 1.0f - std::exp (-1.0f / (square (glide01) * 2.0f * (float) sampleRate + 0.00001f))
        : 1.0f;

    if (needsSourceRebuild || sourceWaveform != params.waveformIndex)
    {
        const float shimmerSemitones = to01 (params.shimmer) * 12.0f;
        const float jitterSemitones = to01 (params.pitchJitter) * 12.0f;
        const float maxRate = std::exp2 ((shimmerSemitones + jitterSemitones) / 12.0f)
                              * (1.0f + to01 (params.drift) * 0.05f);
        rebuildSource (params.waveformIndex, currentFrequency, maxRate);
    }

    // ---- grain scheduling -------------------------------------------------
    const float density01 = to01 (params.density);
    const float densityHz = 1.5f * std::pow (120.0f / 1.5f, density01);

    const float sizeScale = 1.0f - density01 * 0.5f;
    const float size01 = to01 (params.grainSize);
    float sizeSeconds = 0.02f + 0.06f * sizeScale;

    switch (params.sourceMode)
    {
        case SourceMode::Grain: sizeSeconds = 0.02f + 0.06f * sizeScale; break;
        case SourceMode::Pad:   sizeSeconds = 0.09f + 0.24f * sizeScale; break;
        case SourceMode::Air:   sizeSeconds = 0.18f + 0.40f * sizeScale; break;
    }

    sizeSeconds *= 0.25f + 1.75f * size01;

    // Keep the grain pool from choking: at most ~80% of the pool overlaps.
    sizeSeconds = juce::jmin (sizeSeconds,
                             (float) (maxGrains - 4) / juce::jmax (1.0f, densityHz));

    grainLengthSamples = juce::jlimit (16,
                                       juce::jmax (16, (int) (0.5 * sampleRate)),
                                       (int) std::lround (sizeSeconds * sampleRate));

    const float overlap = densityHz * sizeSeconds;
    const float normalization = 1.0f / std::sqrt (juce::jmax (1.0f, overlap));

    const float scanHz = 0.01f * std::pow (200.0f, to01 (params.scan));
    const float scanIncrement = scanHz / (float) sampleRate;

    // ---- post chain -------------------------------------------------------
    const float cutoffHz = 45.0f * std::pow (18000.0f / 45.0f, std::pow (to01 (params.cutoff), 0.6f));
    const float envAmount = (params.envAmount - 50.0f) / 50.0f;
    const float resonance01 = to01 (params.resonance) * 0.95f;

    const float smoothingCoefficient = 1.0f - std::exp (-1.0f / (0.02f * (float) sampleRate));
    cutoffSmoother.coefficient = smoothingCoefficient;
    driveSmoother.coefficient = smoothingCoefficient;
    cutoffSmoother.setTarget (cutoffHz);
    driveSmoother.setTarget (params.drive);

    if (! smoothersInitialised)
    {
        cutoffSmoother.current = cutoffHz;
        driveSmoother.current = params.drive;
        smoothersInitialised = true;
    }

    const float panPosition = to01 (params.pan);
    const float panL = std::sqrt (1.0f - panPosition);
    const float panR = std::sqrt (panPosition);
    const float level = to01 (params.level) * 0.45f * velocity;
    const float probability = juce::jlimit (0.0f, 100.0f, params.probability);

    auto runFilter = [&params] (TptFilter* stages, float x)
    {
        float low, band, high;
        stages[0].process (x, low, band, high);

        switch (params.filterMode)
        {
            case FilterMode::LowPass24:
            {
                float low2, band2, high2;
                stages[1].process (low, low2, band2, high2);
                return low2;
            }

            case FilterMode::LowPass12: return low;
            case FilterMode::BandPass12: return band;
            case FilterMode::HighPass12: return high;
        }

        return low;
    };

    auto* left = buffer.getWritePointer (0, startSample);
    auto* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1, startSample) : nullptr;

    for (int i = 0; i < numSamples; ++i)
    {
        currentFrequency += (targetFrequency - currentFrequency) * glideCoefficient;

        if (! params.freeze)
        {
            scanPosition += scanIncrement;
            if (scanPosition >= 1.0f)
                scanPosition -= 1.0f;
        }

        spawnAccumulator += densityHz / (float) sampleRate;
        int guard = 0;
        const bool gateOpen = envStage != EnvStage::idle && envStage != EnvStage::release;
        while (gateOpen && spawnAccumulator >= 1.0f && guard++ < 16)
        {
            spawnAccumulator -= 1.0f;
            if (nextRandom() * 100.0f < probability)
                spawnGrain (params);
        }

        float l = 0.0f;
        float r = 0.0f;

        for (auto& grain : grains)
        {
            if (! grain.active)
                continue;

            const auto& table = windows[(size_t) grain.windowType];
            const int wi = (int) grain.windowPos;
            const float wf = grain.windowPos - (float) wi;
            const int wi1 = juce::jmin (wi + 1, windowSize - 1);
            const float w = table[(size_t) wi]
                            + (table[(size_t) wi1] - table[(size_t) wi]) * wf;

            const float s = readSource (grain.position);
            l += s * w * grain.gainL;
            r += s * w * grain.gainR;

            grain.position += (double) grain.rate;
            if (sourceLength > 0)
            {
                while (grain.position >= (double) sourceLength)
                    grain.position -= (double) sourceLength;
                while (grain.position < 0.0)
                    grain.position += (double) sourceLength;
            }

            grain.windowPos += grain.windowInc;
            if (++grain.age >= grain.length)
                grain.active = false;
        }

        l *= normalization;
        r *= normalization;

        const float env = nextEnvelope();

        const float drive01 = to01 (driveSmoother.next());
        const float driveGain = 1.0f + drive01 * 7.0f;
        const float driveComp = 1.0f / (1.0f + drive01 * 2.0f);

        l = adaaTanh (l * driveGain, lastDriveL) * driveComp;
        r = adaaTanh (r * driveGain, lastDriveR) * driveComp;

        if ((i & 31) == 0)
        {
            const float cut = cutoffSmoother.next();
            const float modulatedCutoff = juce::jlimit (20.0f, 18000.0f,
                                                       cut * std::exp2 (envAmount * 4.0f * envValue));
            for (auto& f : filterL)
                f.set (modulatedCutoff, resonance01);
            for (auto& f : filterR)
                f.set (modulatedCutoff, resonance01);
        }

        l = runFilter (filterL, l);
        r = runFilter (filterR, r);

        const float outGain = env * level;

        if (right != nullptr)
        {
            left[i] += l * outGain * panL;
            right[i] += r * outGain * panR;
        }
        else
        {
            left[i] += 0.5f * (l * panL + r * panR) * outGain;
        }
    }

    if (envStage == EnvStage::idle && getActiveGrainCount() == 0)
    {
        active = false;
        midiNote = -1;
    }
}

int GranularLayerProcessor::getActiveGrainCount() const noexcept
{
    int count = 0;
    for (const auto& grain : grains)
        if (grain.active)
            ++count;
    return count;
}

} // namespace overlay80::granular
