#pragma once

// Read-only view over the embedded DrumO sample bank. The bank is decoded once
// when the plugin is constructed (message thread); the audio thread only reads
// the immutable PCM afterwards.

#include <cstdint>
#include <span>

#include "DrumoSampleBank.generated.h"

namespace drumo {

struct SampleView {
    const std::int16_t* data = nullptr;
    std::uint32_t frames = 0;
    float sampleRate = 44100.0f;
    // Estimated fundamental (0 = no clear pitch, e.g. hats and snares).
    float detectedHz = 0.0f;

    bool valid() const noexcept { return data != nullptr && frames > 0; }
};

class SampleBank {
  public:
    SampleBank() : data_(bank::sampleData()) {}

    int numKits() const noexcept { return bank::kNumKits; }

    int clampKit(int index) const noexcept {
        if (index < 0) return 0;
        if (index >= bank::kNumKits) return bank::kNumKits - 1;
        return index;
    }

    const bank::KitInfo& kit(int index) const noexcept { return bank::kKits[clampKit(index)]; }

    SampleView sample(int index) const noexcept {
        if (index < 0 || index >= bank::kNumSamples) return {};
        const bank::SampleInfo& info = bank::kSamples[index];
        return {data_.data() + info.offset, info.frames, info.sampleRate, info.detectedHz};
    }

  private:
    std::span<const std::int16_t> data_;
};

} // namespace drumo
