#include "LookaheadDelay.h"

#include "../core/DenormalGuard.h"

#include <cmath>

namespace supercomp::dsp {

void LookaheadDelay::prepare(double sampleRate, int maxBlockSize, int numChannels, float maxLookaheadMs) {
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 44100.0;
    maxBlockSize_ = std::max(1, maxBlockSize);
    channels_ = std::max(1, numChannels);
    maxLookaheadMs_ = std::max(0.0f, maxLookaheadMs);
    const int maxDelay = static_cast<int>(std::ceil((maxLookaheadMs_ / 1000.0f) * sampleRate_));
    capacity_ = std::max(1, maxDelay + maxBlockSize_ + 1);
    buffer_.assign(static_cast<size_t>(channels_) * static_cast<size_t>(capacity_), 0.0f);
    writePos_ = 0;
    setLookaheadMs(lookaheadMs_);
}

void LookaheadDelay::reset() noexcept {
    std::fill(buffer_.begin(), buffer_.end(), 0.0f);
    writePos_ = 0;
}

void LookaheadDelay::setLookaheadMs(float ms) noexcept {
    lookaheadMs_ = std::clamp(ms, 0.0f, maxLookaheadMs_);
    const int maxDelay = std::max(0, capacity_ - maxBlockSize_ - 1);
    delaySamples_ = std::clamp(static_cast<int>(std::lround((lookaheadMs_ / 1000.0f) * sampleRate_)), 0, maxDelay);
}

void LookaheadDelay::processBlock(float* const* channels, int numChannels, int numSamples) noexcept {
    if (channels == nullptr || numChannels <= 0 || numSamples <= 0) return;
    DenormalGuard guard;
    const int chCount = std::min(numChannels, channels_);
    if (delaySamples_ <= 0) return;

    for (int i = 0; i < numSamples; ++i) {
        int readPos = writePos_ - delaySamples_;
        if (readPos < 0) readPos += capacity_;
        for (int ch = 0; ch < chCount; ++ch) {
            const size_t wIdx = static_cast<size_t>(ch) * static_cast<size_t>(capacity_) + static_cast<size_t>(writePos_);
            const size_t rIdx = static_cast<size_t>(ch) * static_cast<size_t>(capacity_) + static_cast<size_t>(readPos);
            const float in = channels[ch][i];
            const float out = buffer_[rIdx];
            buffer_[wIdx] = in;
            channels[ch][i] = flushDenormal(out);
        }
        ++writePos_;
        if (writePos_ >= capacity_) writePos_ = 0;
    }
}

float LookaheadDelay::pushSample(int ch, float input) noexcept {
    if (ch < 0 || ch >= channels_ || buffer_.empty()) return input;
    if (delaySamples_ <= 0) return input;
    int readPos = writePos_ - delaySamples_;
    if (readPos < 0) readPos += capacity_;
    const size_t wIdx = static_cast<size_t>(ch) * static_cast<size_t>(capacity_) + static_cast<size_t>(writePos_);
    const size_t rIdx = static_cast<size_t>(ch) * static_cast<size_t>(capacity_) + static_cast<size_t>(readPos);
    const float out = buffer_[rIdx];
    buffer_[wIdx] = input;
    return flushDenormal(out);
}

void LookaheadDelay::advance() noexcept {
    if (delaySamples_ <= 0 || buffer_.empty()) return;
    ++writePos_;
    if (writePos_ >= capacity_) writePos_ = 0;
}

} // namespace supercomp::dsp