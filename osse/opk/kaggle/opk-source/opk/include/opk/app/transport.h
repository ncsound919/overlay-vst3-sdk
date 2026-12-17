#pragma once

#include <cstdint>

namespace opk::app {

// Transport snapshot published by an app DAW and read when building each
// ProcessContext for the plugin graph.
struct HostTransport {
    bool playing = false;
    bool recording = false;
    double bpm = 120.0;
    double ppqPosition = 0.0;
    int timeSigNumerator = 4;
    int timeSigDenominator = 4;
    std::int64_t samplePosition = 0;
};

} // namespace opk::app
