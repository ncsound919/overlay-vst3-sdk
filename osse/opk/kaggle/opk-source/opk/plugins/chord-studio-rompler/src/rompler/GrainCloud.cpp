#include "GrainCloud.h"

#include <algorithm>
#include <cmath>

namespace romp {
namespace {
constexpr double kPi = 3.14159265358979323846;
}

void GrainCloud::prepare(double hostSampleRate) {
    hostRate = hostSampleRate > 0.0 ? hostSampleRate : 44100.0;

    for (int i = 0; i < kWindowTableSize; ++i) {
        const double p = static_cast<double>(i) / static_cast<double>(kWindowTableSize - 1);
        hannTable[static_cast<std::size_t>(i)] =
            static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * p));

        const double alpha = 0.5;
        float t;
        if (p < alpha * 0.5) {
            t = static_cast<float>(0.5 * (1.0 + std::cos(kPi * (2.0 * p / alpha - 1.0))));
        } else if (p <= 1.0 - alpha * 0.5) {
            t = 1.0f;
        } else {
            t = static_cast<float>(0.5 * (1.0 + std::cos(kPi * (2.0 * (p - 1.0) / alpha + 1.0))));
        }
        tukeyTable[static_cast<std::size_t>(i)] = t;
    }
    prepared = true;
}

void GrainCloud::setParams(const GrainCloudParams& newParams) {
    params = newParams;
    params.grainSizeMs = std::clamp(params.grainSizeMs, 5.0, 500.0);
    params.density = std::clamp(params.density, 0.1, 400.0);
    params.spray = std::clamp(params.spray, 0.0, 1.0);
    params.spread = std::clamp(params.spread, 0.0, 1.0);
    params.drift = std::clamp(params.drift, 0.0, 1.0);
}

void GrainCloud::reset() {
    for (auto& g : grains) g.active = false;
}

void GrainCloud::start(const SampleSourcePtr& newSource, double newPitchRatio,
                       double basePosition, double newLoopStart, double newLoopEnd,
                       bool newLooping, bool timePreserve) {
    source = newSource;
    pitchRatio = newPitchRatio;
    loopStart = newLoopStart;
    loopEnd = newLoopEnd;
    looping = newLooping && (loopEnd - loopStart) > 1.0;

    srRatio = (source != nullptr && source->sampleRate > 0.0) ? source->sampleRate / hostRate : 1.0;

    headRate = (timePreserve ? 1.0 : pitchRatio) * srRatio;
    readHead = basePosition;
    samplesUntilNextGrain = 0.0;
    spawning = true;
    cloudGain = 1.0;

    reset();
}

bool GrainCloud::hasActiveGrains() const noexcept {
    for (const auto& g : grains) {
        if (g.active) return true;
    }
    return false;
}

float GrainCloud::windowAt(int age, int length) const noexcept {
    if (length <= 1) return 1.0f;
    const int idx = std::clamp(static_cast<int>(static_cast<std::int64_t>(age) * kWindowTableSize /
                                               length),
                               0, kWindowTableSize - 1);
    return params.window == 1 ? tukeyTable[static_cast<std::size_t>(idx)]
                             : hannTable[static_cast<std::size_t>(idx)];
}

void GrainCloud::spawnGrain() {
    if (source == nullptr || source->numSamples() <= 0) return;

    Grain* g = nullptr;
    for (auto& candidate : grains) {
        if (!candidate.active) {
            g = &candidate;
            break;
        }
    }
    if (g == nullptr) {
        int oldest = 0;
        for (int i = 1; i < kMaxGrains; ++i) {
            if (grains[i].age > grains[oldest].age) oldest = i;
        }
        g = &grains[oldest];
    }

    const int len = source->numSamples();

    g->active = true;
    g->age = 0;
    g->length = std::max(1, static_cast<int>(params.grainSizeMs * 0.001 * hostRate));

    const double driftSemis =
        params.drift > 0.0 ? params.drift * (random.nextDouble() * 2.0 - 1.0) : 0.0;
    g->pitchRatio = pitchRatio * std::pow(2.0, driftSemis / 12.0);
    g->readRate = g->pitchRatio * srRatio;

    const double span = (looping ? (loopEnd - loopStart) : static_cast<double>(len)) * params.spray * 0.5;
    const double jitter = (random.nextDouble() * 2.0 - 1.0) * span;

    double p = readHead + jitter;
    if (looping) {
        const double loopLen = loopEnd - loopStart;
        p = loopStart + std::fmod(p - loopStart, loopLen);
        if (p < loopStart) p += loopLen;
    }
    g->sourcePos = std::clamp(p, 0.0, static_cast<double>(std::max(0, len - 1)));

    const double pan = (random.nextDouble() * 2.0 - 1.0) * params.spread;
    const double angle = (pan * 0.5 + 0.5) * kPi * 0.5;
    g->panL = static_cast<float>(std::cos(angle));
    g->panR = static_cast<float>(std::sin(angle));

    const double overlap = std::max(1.0, params.grainSizeMs * 0.001 * params.density);
    g->gain = static_cast<float>(1.0 / std::sqrt(overlap));
}

void GrainCloud::render(AudioBuffer& dest, int startSample, int numSamples, const float* env,
                        float level) {
    if (!prepared || source == nullptr || source->numSamples() <= 0) return;

    const int destChannels = dest.getNumChannels();
    const int srcChannels = source->numChannels();
    const double interval = hostRate / std::max(0.1, params.density);
    const double loopLen = loopEnd - loopStart;

    // Overlap gain normalisation, smoothed so density/size changes don't
    // zipper. 1/sqrt(N) is correct for the normally-incoherent grain cloud.
    const double targetGain =
        1.0 / std::sqrt(std::max(1.0, params.grainSizeMs * 0.001 * params.density));
    const double gainCoeff = 1.0 - std::exp(-1.0 / (0.03 * hostRate));

    for (int i = 0; i < numSamples; ++i) {
        if (spawning) {
            samplesUntilNextGrain -= 1.0;
            if (samplesUntilNextGrain <= 0.0) {
                spawnGrain();
                samplesUntilNextGrain += interval;
            }
        }

        cloudGain += (targetGain - cloudGain) * gainCoeff;
        const float cg = static_cast<float>(cloudGain);
        const float e = env != nullptr ? env[i] : 1.0f;

        for (auto& g : grains) {
            if (!g.active) continue;

            const float w = windowAt(g.age, g.length);
            for (int ch = 0; ch < destChannels; ++ch) {
                const int srcCh = std::min(ch, srcChannels - 1);
                const float s = SampleReader::read(*source, srcCh, g.sourcePos, g.readRate);
                const float pan = (ch == 0) ? g.panL : g.panR;
                dest.addSample(ch, startSample + i, s * w * cg * pan * e * level);
            }

            g.sourcePos += g.readRate;
            ++g.age;
            if (g.age >= g.length) g.active = false;
        }

        readHead += headRate;
        if (looping) {
            if (readHead >= loopEnd) {
                readHead = loopStart + std::fmod(readHead - loopStart, std::max(1.0, loopLen));
            }
        } else if (readHead >= static_cast<double>(source->numSamples()) - 1.0) {
            readHead = static_cast<double>(source->numSamples()) - 1.0;
            spawning = false; // one-shot cloud: stop at the end, then drain
        }
    }
}

} // namespace romp
