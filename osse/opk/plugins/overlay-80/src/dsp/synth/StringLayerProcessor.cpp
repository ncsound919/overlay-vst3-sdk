#include "StringLayerProcessor.h"

#include <cmath>

namespace overlay80::stringmodel {

namespace {
float to01 (float v) noexcept { return juce::jlimit (0.0f, 1.0f, v / 100.0f); }

float onePoleCoeff (float seconds, double sampleRate) noexcept
{
    return std::exp (-1.0f / (juce::jmax (0.0001f, seconds) * (float) sampleRate));
}
} // namespace

void StringLayerProcessor::prepare (double sampleRate, int maximumBlockSize, int oversamplingLog2)
{
    baseSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    osLog2 = juce::jlimit (0, 3, oversamplingLog2);

    oversampling = std::make_unique<juce::dsp::Oversampling<float>> (
        1,
        (size_t) osLog2,
        juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR,
        true,
        false);

    oversampling->initProcessing ((size_t) juce::jmax (1, maximumBlockSize));
    oversampling->reset();

    const double oversampledRate = baseSampleRate * (double) (1 << osLog2);
    stringModel.prepare (oversampledRate);
    chorus.prepare (baseSampleRate);

    // Upper registers of the Solina: Viola 8', Violin 4', Trumpet 8',
    // Horn 8', plus the Humana voice (an Arturia/Polymoog addition kept by
    // request). Trumpet and Horn share a switch in hardware, and Horn wins
    // when both are on, so Horn is voiced louder here.
    const auto makeRegister = [oversampledRate] (int semitones, float gain,
                                                 float tilt, float formantHz,
                                                 float formantQ, float formantDb)
    {
        Register r;
        r.semitones = semitones;
        r.gain = gain;
        r.tiltCoeff = tilt;
        r.formant.setPeak (formantHz, formantQ, formantDb, oversampledRate);
        return r;
    };

    registers[0] = makeRegister (0,  0.34f, 0.34f, 440.0f,  1.1f, 3.0f); // Viola
    registers[1] = makeRegister (12, 0.22f, 0.18f, 900.0f,  1.3f, 4.0f); // Violin (4')
    registers[2] = makeRegister (0,  0.10f, 0.12f, 1400.0f, 1.2f, 4.0f); // Trumpet
    registers[3] = makeRegister (0,  0.24f, 0.42f, 500.0f,  1.0f, 3.0f); // Horn
    registers[4] = makeRegister (0,  0.16f, 0.26f, 800.0f,  2.2f, 6.0f); // Humana

    // Monophonic bass section: Contrabass 16' plus Cello 8'.
    bassRegisters[0] = makeRegister (-12, 0.45f, 0.55f, 180.0f, 0.9f, 3.0f);
    bassRegisters[1] = makeRegister (0,   0.22f, 0.62f, 260.0f, 0.9f, 2.0f);

    for (auto& r : registers)
        r.osc.prepare (oversampledRate);
    for (auto& r : bassRegisters)
        r.osc.prepare (oversampledRate);

    // Shared formant circuit of the upper section. The RC corners read from
    // the service manual put a high-pass near 100-160 Hz with emphasis around
    // 900 Hz and 2.8 kHz (see SOLINA_SERVICE_NOTES.md).
    formantHp.setHighPass (120.0f, 0.707f, oversampledRate);
    formantMid.setPeak (900.0f, 1.2f, 4.0f, oversampledRate);
    formantHigh.setPeak (2800.0f, 0.9f, 3.0f, oversampledRate);

    gateAttackCoeff = onePoleCoeff (0.002f, baseSampleRate);
    gateReleaseCoeff = onePoleCoeff (0.03f, baseSampleRate);
    pluckReleaseCoeff = onePoleCoeff (0.25f, baseSampleRate);
    activeReleaseCoeff = gateReleaseCoeff;

    reset();
}

void StringLayerProcessor::reset() noexcept
{
    if (oversampling != nullptr)
        oversampling->reset();

    stringModel.reset();
    chorus.reset();

    for (auto& r : registers)
        r.reset();
    for (auto& r : bassRegisters)
        r.reset();

    formantHp.reset();
    formantMid.reset();
    formantHigh.reset();

    gateValue = 0.0f;
    gateTarget = 0.0f;
    activeReleaseCoeff = gateReleaseCoeff;
    ensembleLp = 0.0f;
}

void StringLayerProcessor::setParams (const StringLayerParams& p) noexcept
{
    const bool wasBowed = mode == StringMode::Bowed;
    mode = p.mode;
    if (wasBowed && mode != StringMode::Bowed)
        stringModel.setBowing (false);

    stringModel.setDamping (to01 (p.damping));
    stringModel.setBrightness (to01 (p.brightness));
    stringModel.setBody (to01 (p.body));
    stringModel.setDecay (to01 (p.decay));
    stringModel.setExcite (to01 (p.excite));
    stringModel.setGlide (to01 (p.tension));
    stringModel.setBreath (to01 (p.breath));
    stringModel.setExpression (to01 (p.expression));
    stringModel.setDetune (p.detuneCents);

    const float harmonics = to01 (p.harmonics);
    stringModel.setPickPosition (0.05f + 0.45f * harmonics);
    stringModel.setBowPressure (0.2f + 0.8f * harmonics);

    // The divider source is a square; the register gates shape it toward the
    // original's pointy sawtooth. harmonics morphs square (0) -> saw (1).
    registerSaw = harmonics;
    for (auto& r : registers)
        r.osc.setPulseWidth (0.5f);
    for (auto& r : bassRegisters)
        r.osc.setPulseWidth (0.5f);

    chorus.setDepth (to01 (p.chorus));
    chorus.setMix (mode == StringMode::Ensemble ? 1.0f : 0.35f);

    exciteAmount = to01 (p.excite);
    brightnessCoeff = 0.15f + 0.75f * to01 (p.brightness);
    level = to01 (p.level);
}

void StringLayerProcessor::setFrequency (float hz) noexcept
{
    for (auto& r : registers)
        r.osc.setFrequency (hz * std::exp2 ((float) r.semitones / 12.0f));
    for (auto& r : bassRegisters)
        r.osc.setFrequency (hz * std::exp2 ((float) r.semitones / 12.0f));

    // Keyboard split: the bass section is monophonic and only sounds below
    // the split, crossfading into the upper registers over a quarter octave.
    const float range = bassSplitHz * 0.25f;
    bassBlend = juce::jlimit (0.0f, 1.0f, (bassSplitHz + range - hz) / (2.0f * range));

    stringModel.setFrequency (hz);
}

void StringLayerProcessor::noteOn (float velocity) noexcept
{
    gateTarget = 1.0f;

    if (mode == StringMode::Pluck)
        stringModel.pluck (velocity);
    else if (mode == StringMode::Bowed)
        stringModel.setBowing (true);

    // Ensemble: the divide-down oscillators free-run in hardware, so the
    // ensemble phase is deliberately not reset on note-on.
}

void StringLayerProcessor::noteOff() noexcept
{
    gateTarget = 0.0f;
    activeReleaseCoeff = mode == StringMode::Pluck ? pluckReleaseCoeff : gateReleaseCoeff;
    stringModel.setBowing (false);
}

void StringLayerProcessor::process (juce::AudioBuffer<float>& buffer) noexcept
{
    if (oversampling == nullptr || buffer.getNumChannels() < 1 || buffer.getNumSamples() <= 0)
        return;

    jassert (buffer.getNumChannels() == 1 || buffer.getNumChannels() == 2);

    juce::ScopedNoDenormals noDenormals;

    juce::dsp::AudioBlock<float> block (buffer.getArrayOfWritePointers(),
                                       1,
                                       0,
                                       (size_t) buffer.getNumSamples());

    auto upBlock = oversampling->processSamplesUp (block);
    float* data = upBlock.getChannelPointer (0);
    const int n = (int) upBlock.getNumSamples();

    if (mode == StringMode::Ensemble)
        renderEnsemble (data, n);
    else
        stringModel.render (data, n);

    if (exciteAmount > 0.0f)
    {
        const float gain = 1.0f + 5.0f * exciteAmount;
        for (int i = 0; i < n; ++i)
        {
            const float x = data[i];
            const float sat = std::tanh (x * gain);
            data[i] = x + exciteAmount * (sat - x);
        }
    }

    oversampling->processSamplesDown (block);

    float* out = buffer.getWritePointer (0);
    const int numSamples = buffer.getNumSamples();

    // Click-preventing gate (the musical ADSR lives in the voice).
    for (int i = 0; i < numSamples; ++i)
    {
        const float coeff = gateTarget > gateValue ? gateAttackCoeff : activeReleaseCoeff;
        gateValue = gateTarget + (gateValue - gateTarget) * coeff;
        out[i] *= gateValue;
    }

    // Solina tone shaping before the BBD ensemble.
    if (mode == StringMode::Ensemble)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            ensembleLp += (1.0f - brightnessCoeff) * (out[i] - ensembleLp);
            out[i] = ensembleLp;
        }
    }

    if (buffer.getNumChannels() >= 2)
        chorus.process (out, buffer.getWritePointer (1), numSamples);
    else
        chorus.process (out, numSamples);

    const int numChannels = juce::jmin (2, buffer.getNumChannels());
    for (int ch = 0; ch < numChannels; ++ch)
    {
        float* d = buffer.getWritePointer (ch);
        for (int i = 0; i < numSamples; ++i)
            d[i] *= level;
    }
}

void StringLayerProcessor::renderEnsemble (float* out, int numSamples) noexcept
{
    // Divide-down register stack: the four upper registers through the shared
    // formant circuit, crossfaded against the separate bass section (16' + 8')
    // below the split point.
    const float upperGain = 1.0f - bassBlend;

    for (int i = 0; i < numSamples; ++i)
    {
        float upper = 0.0f;
        for (auto& r : registers)
            upper += r.process (r.osc.getNextSample (registerSaw)) * r.gain;

        // Shared formant circuit colours the upper section only; the bass
        // circuit has its own low-pass character.
        upper = formantHp.process (upper);
        upper = formantMid.process (upper);
        upper = formantHigh.process (upper);

        float bass = 0.0f;
        for (auto& r : bassRegisters)
            bass += r.process (r.osc.getNextSample (registerSaw)) * r.gain;

        out[i] = (upper * upperGain + bass * bassBlend) * 0.6f;
    }
}

int StringLayerProcessor::getLatencySamples() const noexcept
{
    return oversampling != nullptr ? juce::roundToInt (oversampling->getLatencyInSamples()) : 0;
}

double StringLayerProcessor::getOversampledRate() const noexcept
{
    return baseSampleRate * (double) (1 << osLog2);
}

} // namespace overlay80::stringmodel
