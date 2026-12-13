#pragma once

// Minimal owning multichannel audio buffer for the Chord Studio Rompler port.
// Replaces the slice of juce::AudioBuffer the original engine used: sized
// storage, sample access, clear, add, copy and channel pointers.
//
// Allocation happens in setSize() only - constructors and prepare() on the
// message thread. The audio thread never resizes.

#include <algorithm>
#include <cstddef>
#include <vector>

namespace romp {

class AudioBuffer {
  public:
    AudioBuffer() = default;

    AudioBuffer(int numChannels, int numSamples) { setSize(numChannels, numSamples); }

    void setSize(int numChannels, int numSamples) {
        numChannels_ = std::max(0, numChannels);
        numSamples_ = std::max(0, numSamples);
        channels_.resize(static_cast<std::size_t>(numChannels_));
        for (auto& channel : channels_) {
            channel.assign(static_cast<std::size_t>(numSamples_), 0.0f);
        }
    }

    int getNumChannels() const noexcept { return numChannels_; }
    int getNumSamples() const noexcept { return numSamples_; }
    bool empty() const noexcept { return numChannels_ == 0 || numSamples_ == 0; }

    float getSample(int channel, int index) const noexcept {
        if (channel < 0 || channel >= numChannels_ || index < 0 || index >= numSamples_) {
            return 0.0f;
        }
        return channels_[static_cast<std::size_t>(channel)][static_cast<std::size_t>(index)];
    }

    void setSample(int channel, int index, float value) noexcept {
        if (channel < 0 || channel >= numChannels_ || index < 0 || index >= numSamples_) {
            return;
        }
        channels_[static_cast<std::size_t>(channel)][static_cast<std::size_t>(index)] = value;
    }

    void addSample(int channel, int index, float value) noexcept {
        if (channel < 0 || channel >= numChannels_ || index < 0 || index >= numSamples_) {
            return;
        }
        channels_[static_cast<std::size_t>(channel)][static_cast<std::size_t>(index)] += value;
    }

    float* getWritePointer(int channel) noexcept {
        if (channel < 0 || channel >= numChannels_) return nullptr;
        return channels_[static_cast<std::size_t>(channel)].data();
    }

    const float* getReadPointer(int channel) const noexcept {
        if (channel < 0 || channel >= numChannels_) return nullptr;
        return channels_[static_cast<std::size_t>(channel)].data();
    }

    void clear() noexcept {
        for (auto& channel : channels_) std::fill(channel.begin(), channel.end(), 0.0f);
    }

    void clear(int channel, int start, int count) noexcept {
        if (channel < 0 || channel >= numChannels_) return;
        auto& data = channels_[static_cast<std::size_t>(channel)];
        const int from = std::max(0, start);
        const int to = std::min(numSamples_, start + std::max(0, count));
        std::fill(data.begin() + from, data.begin() + to, 0.0f);
    }

    void copyFrom(int destChannel, int destStart, const AudioBuffer& source, int sourceChannel,
                  int sourceStart, int length) noexcept {
        if (destChannel < 0 || destChannel >= numChannels_ || sourceChannel < 0 ||
            sourceChannel >= source.numChannels_) {
            return;
        }
        const int count = std::max(0, std::min({length, numSamples_ - destStart,
                                               source.numSamples_ - sourceStart}));
        if (count == 0) return;
        const auto& from = source.channels_[static_cast<std::size_t>(sourceChannel)];
        auto& to = channels_[static_cast<std::size_t>(destChannel)];
        std::copy_n(from.begin() + sourceStart, count, to.begin() + destStart);
    }

    void applyGain(float gain) noexcept {
        for (auto& channel : channels_) {
            for (float& value : channel) value *= gain;
        }
    }

  private:
    std::vector<std::vector<float>> channels_;
    int numChannels_ = 0;
    int numSamples_ = 0;
};

} // namespace romp
