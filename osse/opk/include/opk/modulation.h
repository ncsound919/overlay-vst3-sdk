#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include <synth_foundation/Lfo.h>

#include "opk/params.h"

namespace opk {

// Where a modulation source gets its value.
enum class ModSourceKind : std::uint8_t {
    Lfo = 0,    // advanced by ModMatrix::tick() from the plugin clock
    Macro,      // set by the UI or the host (0..1)
    Sidechain,  // published by the plugin once per block
    Expression, // mod wheel, aftertouch, velocity, ...
};

struct ModSourceInfo {
    std::string_view id;
    std::string_view name;
    ModSourceKind kind = ModSourceKind::Expression;
    // Bipolar sources run -1..1 (LFOs); unipolar ones run 0..1 (macros).
    bool bipolar = false;
};

// One route from a source to a parameter. Modulation is summed in normalised
// parameter space, so a route means the same thing for every parameter.
struct ModRoute {
    int source = -1;
    ParamIndex target = kInvalidParam;
    float depth = 0.0f;
    bool enabled = true;
};

// Fixed-capacity, real-time-safe modulation matrix.
//
// Threading: addSource/addRoute/clearRoutes are setup-time. tick() and
// process() are audio-thread safe (no allocation, no locks). The adapter ticks
// once per block and folds the offsets into normalised parameter events.
class ModMatrix {
  public:
    static constexpr int kMaxSources = 16;
    static constexpr int kMaxRoutes = 64;

    // Setup (message thread). Returns the new index, or -1 when full.
    int addSource(const ModSourceInfo& info) noexcept;
    int addRoute(const ModRoute& route) noexcept;
    void clearRoutes() noexcept;

    int sourceCount() const noexcept { return sourceCount_; }
    const ModSourceInfo& sourceInfo(int index) const noexcept;

    // Value of a source, already shaped to its own range.
    void setSourceValue(int index, float value) noexcept;
    float sourceValue(int index) const noexcept;

    // The LFO behind an Lfo source, or nullptr for other kinds.
    synth_foundation::Lfo* lfo(int index) noexcept;

    // Advance LFO sources by `frames` samples and refresh their values.
    // Audio thread, once per block, before process().
    void tick(int frames, double sampleRate) noexcept;

    // Sum the enabled routes into offsets[0..paramCount) (already cleared).
    // Audio thread. Offsets are in normalised parameter units.
    void process(float* offsets, int paramCount) const noexcept;

  private:
    std::array<ModSourceInfo, kMaxSources> sources_{};
    std::array<synth_foundation::Lfo, kMaxSources> lfos_{};
    std::array<float, kMaxSources> values_{};
    std::array<ModRoute, kMaxRoutes> routes_{};
    int sourceCount_ = 0;
    int routeCount_ = 0;
};

} // namespace opk
