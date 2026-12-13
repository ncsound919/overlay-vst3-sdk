#pragma once

#include <cstdint>

#include "opk/defaults.h"

namespace opk {

// Non-owning view of the host's audio buffers. Channel pointers are valid for
// the duration of process() only.
struct AudioBlock {
    float* const* channels = nullptr;
    int numChannels = 0;
    int numFrames = 0;

    bool valid() const noexcept { return channels != nullptr && numChannels > 0 && numFrames >= 0; }
};

struct Transport {
    bool playing = false;
    double bpm = 120.0;
    double ppqPosition = 0.0;
    int timeSigNumerator = 4;
    int timeSigDenominator = 4;
};

// Realtime is the default contract. Offline render may relax timing, never
// correctness: the same input must produce the same output in both modes.
enum class ProcessMode : std::uint8_t {
    Realtime = 0,
    Offline,
};

// Valid for the whole process() call.
struct ProcessContext {
    double sampleRate = kDefaultSampleRate;
    int maxBlockSize = kDefaultBlockSize;
    std::int64_t samplePosition = 0;
    ProcessMode processMode = ProcessMode::Realtime;
    Transport transport;
};

// Passed once before audio starts, and again whenever the host changes the
// sample rate or block size.
struct PrepareContext {
    double sampleRate = kDefaultSampleRate;
    int maxBlockSize = kDefaultBlockSize;
};

} // namespace opk
