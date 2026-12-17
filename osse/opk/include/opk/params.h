#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include <synth_foundation/ParamMeta.h>

#include "opk/spsc_queue.h"

namespace opk {

// Dense index used on the audio thread. Not persistent.
using ParamIndex = std::int32_t;
inline constexpr ParamIndex kInvalidParam = -1;
inline constexpr int kMaxParams = 512;

// A parameter change the plugin made itself on the audio thread (MIDI learn,
// internal macros). The adapter drains it after process() and reports it to the
// host through the output parameter queue, so host automation and the editor
// follow the change.
struct ParamChange {
    ParamIndex index = kInvalidParam;
    float normalised = 0.0f;
};
using ParamChangeQueue = SpscQueue<ParamChange, 64>;

// Stable 64-bit identity of a parameter's string ID (FNV-1a).
// A string ID is permanent: once shipped it is never renamed or reused.
constexpr std::uint64_t stableParamId(std::string_view id) noexcept {
    std::uint64_t h = 1469598103934665603ull;
    for (char c : id) {
        h ^= static_cast<std::uint64_t>(static_cast<unsigned char>(c));
        h *= 1099511628211ull;
    }
    return h;
}

// 32-bit wire identity shared by every format adapter (VST3 ParamID, CLAP
// clap_id): 31-bit FNV-1a with bit 31 clear and 0 reserved. Collisions are
// checked at registration and fail plugin initialization.
constexpr std::uint32_t paramWireId(std::string_view id) noexcept
{
    std::uint32_t hash = 2166136261u;
    for (char c : id) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 16777619u;
    }
    hash &= 0x7FFFFFFFu;
    return hash == 0 ? 1u : hash;
}

// Metadata for one parameter. The string_views must outlive the registry
// (use string literals or plugin-owned storage).
struct ParamInfo {
    std::string_view id;   // stable, never repurposed
    std::string_view name; // host display name
    std::string_view unit; // "dB", "Hz", "%", ""
    // Choice labels joined with '|' ("Sine|Square|Saw"), empty otherwise.
    // Only read for ParamKind::Choice; a literal from the generated header.
    std::string_view choices;

    synth_foundation::ParamKind kind = synth_foundation::ParamKind::Continuous;

    float min = 0.0f;
    float max = 1.0f;
    float defaultValue = 0.0f;
    float skew = 1.0f;      // UI curve, 1 = linear
    float smoothMs = 20.0f; // 0 = no smoothing

    bool automatable = true;
    bool modulatable = true;

    std::uint64_t stableId() const noexcept { return stableParamId(id); }

    // Human-readable value for hosts and UIs (no allocation): "On"/"Off",
    // the choice label, or the number with its unit. Returns the text length.
    std::size_t formatValue(float value, char* buffer, std::size_t capacity) const noexcept;

    // Inverse of formatValue: accepts a choice label (case-insensitive), a
    // bool word, or a number with an optional unit suffix. Clamps to the range.
    bool parseValue(std::string_view text, float& value) const noexcept;

    float clamp(float value) const noexcept {
        return value < min ? min : (value > max ? max : value);
    }

    float normalise(float value) const noexcept {
        const float range = max - min;
        return range <= 0.0f ? 0.0f : (clamp(value) - min) / range;
    }

    float denormalise(float normalised) const noexcept {
        const float n = normalised < 0.0f ? 0.0f : (normalised > 1.0f ? 1.0f : normalised);
        return min + n * (max - min);
    }
};

// Fixed-capacity registry. add() is a setup-time operation (constructor or
// prepare), never called from the audio thread.
class ParamRegistry {
  public:
    ParamIndex add(const ParamInfo& info) noexcept;
    void clear() noexcept;

    int size() const noexcept { return count_; }
    bool empty() const noexcept { return count_ == 0; }

    // Open-addressing index over ids_ (0 = empty, otherwise param index + 1).
    // 2x capacity keeps the load factor at or below 0.5. add() and clear() are
    // setup-time operations, so probing cost is irrelevant on the audio thread.
    static constexpr std::uint32_t kHashSlots = kMaxParams * 2;

    const ParamInfo& info(ParamIndex index) const noexcept;
    std::uint64_t stableId(ParamIndex index) const noexcept;

    ParamIndex find(std::string_view id) const noexcept;
    ParamIndex find(std::uint64_t stableId) const noexcept;

    float normalise(ParamIndex index, float plain) const noexcept;
    float denormalise(ParamIndex index, float normalised) const noexcept;

  private:
    ParamInfo infos_[kMaxParams]{};
    std::uint64_t ids_[kMaxParams]{};
    std::int32_t index_[kHashSlots]{};
    int count_ = 0;
};

} // namespace opk
