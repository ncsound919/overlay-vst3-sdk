#pragma once

#include <cstdint>
#include <span>
#include <string_view>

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

enum class BusDirection : std::uint8_t { Input = 0, Output };

// Main is the normal audio path. Sidechain is an auxiliary input a plugin reads
// as a detector (e.g. a compressor key). Aux is any other extra bus.
enum class BusKind : std::uint8_t { Main = 0, Sidechain, Aux };

// One host-visible audio bus. Plugins describe their buses through
// Plugin::numBuses()/busInfo(); each becomes a port in the format adapter.
struct BusInfo {
    std::string_view id;   // stable, e.g. "main", "sidechain"
    std::string_view name; // host display name
    BusDirection direction = BusDirection::Input;
    BusKind kind = BusKind::Main;
    int minChannels = 1;
    int maxChannels = 2;
    // Optional buses start inactive in the host; the plugin must handle an
    // inactive bus (an AudioBlock that is not valid()).
    bool optional = false;
};

// Audio for one process() call: one AudioBlock per active bus, in declaration
// order. The adapter guarantees outputs[0] already holds inputs[0] when a main
// input exists (the in-place contract). A span may be shorter than the declared
// bus list when the host deactivates optional buses.
struct AudioBuses {
    std::span<const AudioBlock> inputs;
    std::span<const AudioBlock> outputs;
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
