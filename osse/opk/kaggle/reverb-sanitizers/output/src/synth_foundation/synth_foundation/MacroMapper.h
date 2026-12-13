#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <algorithm>

namespace synth_foundation {

struct MacroTarget {
    int16_t destination = -1; // param/destination index
    float minValue = 0.0f;    // output at macro=0
    float maxValue = 1.0f;    // output at macro=1
    float depth = 1.0f;       // scales macro influence
    bool enabled = true;
};

template <size_t MaxTargets = 16>
class MacroMapper {
public:
    std::array<MacroTarget, MaxTargets> targets {};

    void clear() noexcept { for (auto& t : targets) t = MacroTarget {}; }

    // Applies macroValue (expected 0..1) to destination buffer. It writes the
    // mapped absolute value into dest[di] when a target is active. Caller can
    // choose to treat this as override or add; this helper uses override for
    // determinism. Inactive targets do not touch dest.
    void apply(float macroValue, float* dest, size_t destCount) const noexcept {
        if (dest == nullptr) return;
        const float m = std::clamp(macroValue, 0.0f, 1.0f);
        for (const auto& t : targets) {
            if (!t.enabled || t.destination < 0 || t.depth == 0.0f) continue;
            const auto di = static_cast<size_t>(t.destination);
            if (di >= destCount) continue;
            const float mapped = t.minValue + (t.maxValue - t.minValue) * m;
            dest[di] = mapped * t.depth + dest[di] * (1.0f - std::abs(t.depth));
            // For depth==1 this becomes mapped; for other depths it blends with
            // existing value. Callers wanting pure contribution should prefill.
        }
    }
};

} // namespace synth_foundation
