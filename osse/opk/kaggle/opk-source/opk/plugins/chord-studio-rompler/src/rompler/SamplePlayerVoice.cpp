#include "SamplePlayerVoice.h"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace romp {
namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr float kHalfPi = 1.57079632679489661923f;

float clampf(float v, float lo, float hi) noexcept {
    return v < lo ? lo : (v > hi ? hi : v);
}
} // namespace

SamplePlayerVoice::SamplePlayerVoice() {
    resetEngineState();
    refreshTolerance();
}

void SamplePlayerVoice::setVoiceSeed(std::uint32_t seed) {
    voiceSeed = static_cast<int>(seed != 0 ? seed : 1);
    resetEngineState();
    toleranceValid = false;
    refreshTolerance();
}

void SamplePlayerVoice::resetEngineState() noexcept {
    random.seed(static_cast<std::uint32_t>(voiceSeed) * 2654435761u + 12345u);
    cloud.setSeed(static_cast<std::uint32_t>(voiceSeed) * 747796405u + 2891336453u);
    cycleIndex = 0;
}

void SamplePlayerVoice::prepare(double newSampleRate, int maxBlockSize, int numChannels) {
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
    maxBlock = std::max(1, maxBlockSize);
    configuredChannels = std::clamp(numChannels, 1, 2);

    cloud.prepare(sampleRate);
    stretch.prepare(sampleRate, maxBlock, configuredChannels);

    stretchIn.setSize(2, maxBlock);
    stretchOut.setSize(2, maxBlock);
    voiceScratch.setSize(std::max(2, configuredChannels), maxBlock);
    envScratch.assign(static_cast<std::size_t>(maxBlock), 0.0f);
    declickSamples = std::max(1, static_cast<int>(0.005 * std::max(1.0, sampleRate)));

    vcf.prepare(sampleRate);
    vcf.reset();

    adsr.setSampleRate(sampleRate);
    filterAdsr.setSampleRate(sampleRate);

    resetAnalogState();
}

void SamplePlayerVoice::refreshTolerance() {
    tolerance = analog::Tolerance::forVoice(static_cast<std::uint32_t>(voiceSeed), componentSpread);
    toleranceValid = true;
}

void SamplePlayerVoice::setComponentSpread(float spread) {
    const float s = std::clamp(spread, 0.0f, 1.0f);
    if (!toleranceValid || std::abs(s - componentSpread) > 1.0e-4f) {
        componentSpread = s;
        refreshTolerance();
    }
}

void SamplePlayerVoice::resetAnalogState() noexcept {
    for (int i = 0; i < 2; ++i) {
        vca[i].reset();
        recon[i].reset();
        servoX[i] = servoY[i] = 0.0f;
        slewZ[i] = 0.0f;
    }
}

// 1.6 Hz one-pole high-pass, the DC servo of the output buffer. A sample that
// carries a DC offset (or an asymmetric one-shot) would otherwise push the
// VCA's operating point around.
float SamplePlayerVoice::servo(float x, int channel) noexcept {
    const int c = std::clamp(channel, 0, 1);
    constexpr float r = 0.99976f; // ~1.6 Hz at 48 kHz
    const float y = x - servoX[c] + r * servoY[c];
    servoX[c] = x;
    servoY[c] = y;
    return y;
}

// Finite slew rate of the output stage. Full scale in one sample is the limit
// of a very fast op-amp; only extreme HF content is affected.
float SamplePlayerVoice::slewLimit(float x, int channel) noexcept {
    const int c = std::clamp(channel, 0, 1);
    constexpr float maxStep = 1.0f;
    const float d = clampf(x - slewZ[c], -maxStep, maxStep);
    slewZ[c] += d;
    return slewZ[c];
}

void SamplePlayerVoice::setLoopPoints(double startNormalised, double endNormalised) {
    loopStartNorm = std::clamp(startNormalised, 0.0, 1.0);
    loopEndNorm = std::clamp(endNormalised, 0.0, 1.0);
}

void SamplePlayerVoice::setCrossfade(double fractionOfLoop) {
    crossfadeNorm = std::clamp(fractionOfLoop, 0.0, 0.5);
}

void SamplePlayerVoice::setLfoSettings(int index, const LfoSettings& l) {
    if (index >= 0 && index < 2) lfo[index] = l;
}

bool SamplePlayerVoice::isUsingStretch() const noexcept {
    return sustainMode != SustainMode::granular && pitchMode == PitchMode::timePreserve &&
           stretch.isActive();
}

void SamplePlayerVoice::computeBaseReadRate() {
    if (source == nullptr) {
        baseReadRate = 1.0;
        pitchRatio = 1.0;
        readRate = 1.0;
        return;
    }

    pitchRatio = std::pow(2.0, (static_cast<double>(currentMidiNote) -
                               static_cast<double>(source->rootNote) + bendSemitones) /
                                  12.0);

    const double hostRate = std::max(1.0, sampleRate);
    const double srRatio = (source->sampleRate > 0.0 ? source->sampleRate : hostRate) / hostRate;

    baseReadRate = isUsingStretch() ? srRatio : pitchRatio * srRatio;
    readRate = baseReadRate;
}

void SamplePlayerVoice::resolveLoopForSource() {
    const int len = source->numSamples();

    loopStart = std::floor(std::clamp(loopStartNorm * static_cast<double>(len), 0.0,
                                      static_cast<double>(len)));

    double end = std::floor(std::clamp(loopEndNorm * static_cast<double>(len), 0.0,
                                       static_cast<double>(len)));
    if (end <= loopStart + 1.0) {
        loopStart = 0.0;
        end = static_cast<double>(len);
    }
    loopEnd = end;

    const double loopLen = loopEnd - loopStart;
    crossfadeLen =
        std::clamp(crossfadeNorm * loopLen, 0.0, std::min(loopLen * 0.5, loopStart));
}

SampleSourcePtr SamplePlayerVoice::pickSource(int note) {
    if (pendingPool == nullptr) return source;

    // Auto-mapped set: the note selects the sample whose key zone contains it
    // (or the nearest root at the edges).
    if (pendingPool->autoMapped && !pendingPool->zones.empty()) {
        const auto& zones = pendingPool->zones;

        for (const auto& z : zones) {
            if (note >= z.low && note <= z.high) return z.source;
        }

        const KeyZone* nearest = &zones.front();
        int best = std::abs(note - nearest->root);
        for (const auto& z : zones) {
            const int d = std::abs(note - z.root);
            if (d < best) {
                best = d;
                nearest = &z;
            }
        }
        return nearest->source;
    }

    if (pendingPool->sources.empty() || genMode == GenMode::off) return source;

    const int count = static_cast<int>(pendingPool->sources.size());
    if (genMode == GenMode::cycle) {
        auto picked = pendingPool->sources[static_cast<std::size_t>(cycleIndex % count)];
        cycleIndex = (cycleIndex + 1) % count;
        return picked;
    }

    if (random.nextFloat() < genProbability) {
        return pendingPool->sources[static_cast<std::size_t>(random.nextInt(count))];
    }
    return source;
}

void SamplePlayerVoice::startNote(int midiNoteNumber, float velocity, int pitchWheel) {
    source = pendingSource != nullptr ? pendingSource->shared_from_this() : nullptr;

    auto chosen = pickSource(midiNoteNumber);
    if (chosen == nullptr || chosen->numSamples() <= 0) {
        clearCurrentNote();
        return;
    }

    source = chosen;
    currentMidiNote = midiNoteNumber;
    currentNote = midiNoteNumber;
    active = true;

    velocityGain = std::clamp(velocity, 0.0f, 1.0f);
    velocityGain *= velocityGain; // SFZ amp_veltrack=100
    expressionGain = 1.0f;
    granularReleasing = false;
    stretchEndCounter = 0;
    envelopeLevel = 0.0f;

    bendSemitones =
        (static_cast<double>(pitchWheel) - 8192.0) / 8192.0 * static_cast<double>(bendRangeSemitones);

    computeBaseReadRate();
    resolveLoopForSource();
    position = 0.0;
    lfoPhase[0] = lfoPhase[1] = 0.0;

    vcf.reset();
    resetAnalogState();

    if (!toleranceValid) refreshTolerance();

    // Envelope-time spread: two units of the same board never charge their
    // timing capacitors at exactly the same rate.
    auto scaledTime = [this](float value, float lo, float hi) {
        const float t = clampf(tolerance.envPct, 0.85f, 1.15f);
        return clampf(value * t, lo, hi);
    };

    filterAdsr.setSampleRate(sampleRate);
    filterAdsr.setParameters(scaledTime(fenvAttack, 0.002f, 20.0f),
                             scaledTime(fenvDecay, 0.0f, 20.0f), fenvSustain,
                             scaledTime(fenvRelease, 0.004f, 20.0f));
    filterAdsr.reset();
    filterAdsr.noteOn();

    if (sustainMode == SustainMode::granular) {
        cloud.setParams(grainParams);
        cloud.start(source, pitchRatio, 0.0, loopStart, loopEnd,
                    loopEnabled && loopEnd > loopStart + 1.0,
                    pitchMode == PitchMode::timePreserve);
    } else if (isUsingStretch()) {
        stretch.setTransposeSemitones(static_cast<float>(
            static_cast<double>(midiNoteNumber - source->rootNote) + bendSemitones));
        stretch.reset();
    }

    adsr.setSampleRate(sampleRate);
    adsr.setParameters(scaledTime(adsrAttack, 0.002f, 20.0f), scaledTime(adsrDecay, 0.0f, 20.0f),
                       adsrSustain, scaledTime(adsrRelease, 0.004f, 20.0f));
    adsr.reset();
    adsr.noteOn();
}

void SamplePlayerVoice::stopNote(float /*velocity*/, bool allowTailOff) {
    filterAdsr.noteOff();

    if (sustainMode == SustainMode::granular) {
        cloud.release();
        granularReleasing = true;
        adsr.noteOff();
        return;
    }

    if (allowTailOff) {
        adsr.noteOff();
    } else {
        adsr.reset();
        clearCurrentNote();
    }
}

void SamplePlayerVoice::requestFastRelease() {
    if (sustainMode == SustainMode::granular) {
        cloud.release();
        granularReleasing = true;
        adsr.noteOff();
        return;
    }

    adsr.setRelease(0.005f);
    adsr.noteOff();
}

void SamplePlayerVoice::pitchWheelMoved(int newValue) {
    bendSemitones =
        (static_cast<double>(newValue) - 8192.0) / 8192.0 * static_cast<double>(bendRangeSemitones);
    computeBaseReadRate();

    if (active && isUsingStretch() && source != nullptr) {
        stretch.setTransposeSemitones(static_cast<float>(
            static_cast<double>(currentMidiNote - source->rootNote) + bendSemitones));
    }
}

void SamplePlayerVoice::controllerMoved(int controllerNumber, int newValue) {
    if (controllerNumber == 11) {
        expressionGain = std::clamp(static_cast<float>(newValue) / 127.0f, 0.0f, 1.0f);
    }
}

float SamplePlayerVoice::readLooped(int channel, double pos, double rate) const noexcept {
    if (source == nullptr || source->numSamples() <= 0) return 0.0f;

    const int srcCh = std::clamp(channel, 0, source->numChannels() - 1);
    float s = SampleReader::read(*source, srcCh, pos, rate);

    const bool crossfading = loopEnabled && sustainMode == SustainMode::crossfade &&
                             (loopEnd - loopStart) > 1.0 && crossfadeLen > 0.0;

    if (crossfading && pos >= loopEnd - crossfadeLen) {
        const double u =
            std::clamp((pos - (loopEnd - crossfadeLen)) / crossfadeLen, 0.0, 1.0);
        const double otherPos = pos - (loopEnd - loopStart);
        const float other = SampleReader::read(*source, srcCh, otherPos, rate);

        float gIn, gOut;
        if (crossfadeCurve == 1) {
            gIn = std::sin(static_cast<float>(u) * kHalfPi);
            gOut = std::cos(static_cast<float>(u) * kHalfPi);
        } else {
            gIn = 0.5f - 0.5f * static_cast<float>(std::cos(kPi * u));
            gOut = 1.0f - gIn;
        }
        s = s * gOut + other * gIn;
    }
    return s;
}

void SamplePlayerVoice::updateModulation(int chunkSamples) {
    float fenv = 0.0f;
    for (int i = 0; i < chunkSamples; ++i) fenv = filterAdsr.next();

    const double sr = std::max(1.0, sampleRate);

    for (int l = 0; l < 2; ++l) {
        lfoPhase[l] += lfo[l].rateHz * static_cast<double>(chunkSamples) / sr;
        lfoPhase[l] -= std::floor(lfoPhase[l]);
    }

    float src[kNumModSources] = {};
    src[static_cast<int>(ModSource::lfo1)] = lfoShapeValue(lfo[0].shape, lfoPhase[0]) * lfo[0].depth;
    src[static_cast<int>(ModSource::lfo2)] = lfoShapeValue(lfo[1].shape, lfoPhase[1]) * lfo[1].depth;
    src[static_cast<int>(ModSource::filterEnv)] = fenv;
    src[static_cast<int>(ModSource::ampEnv)] = envelopeLevel;
    src[static_cast<int>(ModSource::velocity)] = std::sqrt(std::max(0.0f, velocityGain));
    src[static_cast<int>(ModSource::modWheel)] = modWheel;
    src[static_cast<int>(ModSource::keyTrack)] =
        static_cast<float>((currentMidiNote - 60) / 60.0);

    modCutoffOct = 0.0;
    modResonance = 0.0;
    modPitchSemis = 0.0;
    modLevel = 1.0f;
    modGrainSize = 1.0;
    modGrainDensity = 1.0;

    for (const auto& slot : modMatrix) {
        if (slot.source == ModSource::none || slot.dest == ModDest::none) continue;

        const float v = src[static_cast<int>(slot.source)] * slot.amount;
        switch (slot.dest) {
            case ModDest::cutoff: modCutoffOct += v * 4.0; break; // up to +/- 4 octaves
            case ModDest::resonance: modResonance += v * 4.0; break;
            case ModDest::pitch: modPitchSemis += v * 12.0; break; // up to +/- 1 octave
            case ModDest::level: modLevel += v; break;
            case ModDest::grainSize: modGrainSize += v * 2.0; break;
            case ModDest::grainDensity: modGrainDensity += v * 2.0; break;
            default: break;
        }
    }

    const double cutoff = filterSettings.cutoffHz * (1.0 + static_cast<double>(tolerance.cutoffPct)) *
                          static_cast<double>(psuCutoffScale) *
                          std::pow(2.0, filterSettings.envAmountOct * static_cast<double>(fenv) +
                                           filterSettings.keyTrack *
                                               static_cast<double>(src[static_cast<int>(ModSource::keyTrack)]) +
                                           modCutoffOct);

    vcf.setType(static_cast<int>(filterSettings.type));
    vcf.setCutoff(static_cast<float>(std::clamp(cutoff, 20.0, std::min(20000.0, sr * 0.49))));
    vcf.setResonance(static_cast<float>(std::clamp(
        filterSettings.resonance * static_cast<double>(tolerance.resPct) + modResonance, 0.1, 10.0)));

    // Reconstruction stage: a 2-pole OTA low-pass after the sample reader.
    // Velocity opens it up, so a soft hit is darker than a hard one, and the
    // component trim makes no two voices equally bright.
    {
        const float velLinear = std::sqrt(std::clamp(velocityGain, 0.0f, 1.0f));
        const double nyquistLimit = sr * 0.45;
        const double baseCut = nyquistLimit * (0.25 + 0.75 * static_cast<double>(velLinear));
        const double reconCut = std::clamp(
            baseCut * (1.0 + 0.5 * static_cast<double>(tolerance.cutoffPct)), 2000.0, nyquistLimit);

        for (int ch = 0; ch < 2; ++ch) {
            recon[ch].set(static_cast<float>(reconCut), 0.05f, 0.10f, static_cast<float>(sr));
        }
    }

    // Static tuning trim + shared-rail sag, both in cents.
    const double pitchTrimSemis =
        (static_cast<double>(tolerance.pitchCents) + static_cast<double>(psuPitchCents)) / 100.0;

    if (isUsingStretch()) {
        readRate = baseReadRate;
        currentMipRatio = baseReadRate;
        stretch.setTransposeSemitones(static_cast<float>(
            static_cast<double>(currentMidiNote - source->rootNote) + bendSemitones +
            modPitchSemis + pitchTrimSemis));
    } else {
        readRate = baseReadRate * std::pow(2.0, (modPitchSemis + pitchTrimSemis) / 12.0);
        currentMipRatio = readRate;
    }

    GrainCloudParams g = grainParams;
    g.grainSizeMs = std::clamp(g.grainSizeMs * modGrainSize, 5.0, 500.0);
    g.density = std::clamp(g.density * modGrainDensity, 0.1, 400.0);
    cloud.setParams(g);
}

bool SamplePlayerVoice::generateChunk(AudioBuffer& scratch, int numSamples) {
    // Stale envelope values must never shape a partial block.
    std::fill_n(envScratch.begin(), numSamples, 0.0f);

    if (sustainMode == SustainMode::granular) {
        for (int i = 0; i < numSamples; ++i) {
            envScratch[static_cast<std::size_t>(i)] = adsr.isActive() ? adsr.next() : 0.0f;
        }
        if (numSamples > 0) envelopeLevel = envScratch[static_cast<std::size_t>(numSamples - 1)];

        // The analog VCA is applied in renderAdd, so the cloud adds its raw
        // grains here and the exponential VCA law shapes them.
        cloud.render(scratch, 0, numSamples, nullptr, 1.0f);

        if (granularReleasing && !cloud.hasActiveGrains()) return false;
        return true;
    }

    if (isUsingStretch()) {
        const int len = source->numSamples();
        const int srcChannels = source->numChannels();
        const bool looping =
            loopEnabled && (sustainMode == SustainMode::loop || sustainMode == SustainMode::crossfade);
        bool ended = false;

        for (int i = 0; i < numSamples; ++i) {
            if (ended) {
                stretchIn.setSample(0, i, 0.0f);
                stretchIn.setSample(1, i, 0.0f);
                continue;
            }

            stretchIn.setSample(0, i, readLooped(0, position, currentMipRatio));
            stretchIn.setSample(1, i, readLooped(srcChannels > 1 ? 1 : 0, position, currentMipRatio));

            position += readRate;

            if (looping) {
                const double loopLen = std::max(1.0, loopEnd - loopStart);
                if (position >= loopEnd) {
                    position = loopStart + std::fmod(position - loopStart, loopLen);
                }
            } else if (position >= static_cast<double>(len) - 1.0) {
                ended = true;
            }
        }

        stretch.processBlock(stretchIn, stretchOut, numSamples);

        for (int i = 0; i < numSamples; ++i) {
            const float env = adsr.isActive() ? adsr.next() : 0.0f;
            envelopeLevel = env;
            envScratch[static_cast<std::size_t>(i)] = env;
            scratch.addSample(0, i, stretchOut.getSample(0, i));
            scratch.addSample(std::min(1, scratch.getNumChannels() - 1), i, stretchOut.getSample(1, i));
        }

        if (ended && !looping) {
            stretchEndCounter += numSamples;
            if (stretchEndCounter > stretch.getLatencySamples() + declickSamples) return false;
            return true;
        }
        return adsr.isActive();
    }

    // Direct (loop / crossfade / one-shot)
    const bool looping =
        loopEnabled && (sustainMode == SustainMode::loop || sustainMode == SustainMode::crossfade);
    const int len = source->numSamples();
    const double endStart = static_cast<double>(len) - 1.0 - static_cast<double>(declickSamples);

    for (int i = 0; i < numSamples; ++i) {
        if (!adsr.isActive()) return false;

        const float env = adsr.next();
        envelopeLevel = env;
        envScratch[static_cast<std::size_t>(i)] = env;

        float declick = 1.0f;
        if (!looping && position >= endStart) {
            declick = std::clamp(
                static_cast<float>((static_cast<double>(len) - 1.0 - position) /
                                   static_cast<double>(declickSamples)),
                0.0f, 1.0f);
        }

        for (int ch = 0; ch < scratch.getNumChannels(); ++ch) {
            scratch.addSample(ch, i, readLooped(ch, position, currentMipRatio) * declick);
        }

        position += readRate;
        if (looping) {
            const double loopLen = std::max(1.0, loopEnd - loopStart);
            if (position >= loopEnd) {
                position = loopStart + std::fmod(position - loopStart, loopLen);
            }
        } else if (position >= static_cast<double>(len) - 1.0) {
            return false;
        }
    }
    return true;
}

void SamplePlayerVoice::renderAdd(const opk::AudioBlock& output, int startSample, int numSamples) {
    if (source == nullptr || source->numSamples() <= 0) {
        clearCurrentNote();
        return;
    }

    const bool granularDraining = (sustainMode == SustainMode::granular && granularReleasing);
    if (!adsr.isActive() && !granularDraining) {
        clearCurrentNote();
        return;
    }

    const int dstChannels = output.numChannels;
    const int scratchChannels = voiceScratch.getNumChannels();
    int done = 0;

    while (done < numSamples) {
        const int n = std::min(kControlBlock, numSamples - done);

        updateModulation(n);

        for (int ch = 0; ch < scratchChannels; ++ch) voiceScratch.clear(ch, 0, n);

        const bool alive = generateChunk(voiceScratch, n);

        const float driveGain = 1.0f + 4.0f * static_cast<float>(filterSettings.drive);
        const float outGain = voiceGain() * modLevel * psuGainScale * tolerance.levelPct;
        const float panL = std::clamp(1.0f - tolerance.panOffset, 0.5f, 1.5f);
        const float panR = std::clamp(1.0f + tolerance.panOffset, 0.5f, 1.5f);

        for (int k = 0; k < n; ++k) {
            const float cv = envScratch[static_cast<std::size_t>(k)];

            for (int ch = 0; ch < dstChannels; ++ch) {
                const int sc = std::min(ch, scratchChannels - 1);
                const int ac = std::min(ch, 1);
                float s = voiceScratch.getSample(sc, k);

                if (filterSettings.drive > 0.0) s = std::tanh(s * driveGain);

                s = vcf.processSample(sc, s);

                // Analog output path: finite slew -> DC servo ->
                // 2-pole reconstruction filter -> exponential VCA.
                s = slewLimit(s, ac);
                s = servo(s, ac);

                float bp = 0.0f, hp = 0.0f;
                s = recon[ac].process(s, bp, hp);

                s = vca[ac].apply(s, cv, -94.0f);

                s *= (ch == 0 ? panL : panR);
                if (output.channels != nullptr && output.channels[ch] != nullptr) {
                    output.channels[ch][startSample + done + k] += s * outGain;
                }
            }
        }

        done += n;
        if (!alive) {
            clearCurrentNote();
            return;
        }
    }

    if (!adsr.isActive() && !granularDraining) clearCurrentNote();
}

} // namespace romp
