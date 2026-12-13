#include "StretchStage.h"

#include <algorithm>

namespace romp {

void StretchStage::prepare(double sampleRate, int maxBlockSize, int numChannels) {
    sr = sampleRate > 0.0 ? sampleRate : 44100.0;
    channels = std::clamp(numChannels, 1, 2);

    // ~80 ms analysis block / ~20 ms interval => ~40 ms in + ~40 ms out.
    const int block = std::max(256, static_cast<int>(sr * 0.08));
    const int interval = std::max(64, static_cast<int>(sr * 0.02));

    stretch.configure(channels, block, interval, false);
    stretch.reset();

    latencySamples = stretch.inputLatency() + stretch.outputLatency();
    active = true;

    // Pre-warm the stretcher's internal buffers at the worst-case block size
    // so process() never resizes (allocates) on the audio thread.
    const int warmN = std::max(maxBlockSize, interval);

    warmIn.setSize(channels, warmN);
    warmOut.setSize(channels, warmN);
    warmIn.clear();
    warmOut.clear();

    const float* inPtrs[2] = {warmIn.getReadPointer(0),
                              warmIn.getReadPointer(channels > 1 ? 1 : 0)};
    float* outPtrs[2] = {warmOut.getWritePointer(0), warmOut.getWritePointer(channels > 1 ? 1 : 0)};
    stretch.process(inPtrs, warmN, outPtrs, warmN);

    stretch.reset();
}

void StretchStage::reset() {
    if (active) stretch.reset();
}

void StretchStage::setTransposeSemitones(float semitones) noexcept {
    transposeSemitones = semitones;
    if (active) stretch.setTransposeSemitones(semitones);
}

void StretchStage::processBlock(const AudioBuffer& input, AudioBuffer& output, int numSamples) {
    if (!active || numSamples <= 0) return;

    const float* inPtrs[2] = {input.getReadPointer(0),
                              input.getReadPointer(channels > 1 ? 1 : 0)};
    float* outPtrs[2] = {output.getWritePointer(0), output.getWritePointer(channels > 1 ? 1 : 0)};
    stretch.process(inPtrs, numSamples, outPtrs, numSamples);
}

} // namespace romp
