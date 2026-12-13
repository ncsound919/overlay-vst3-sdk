#pragma once

#include <array>
#include <cstdint>
#include <cmath>

namespace synth_foundation {

enum class ModCurve : uint8_t {
    Linear = 0,
    PositiveExp,
    NegativeExp,
    BipolarExp,
};

struct ModSlot {
    int16_t source = -1;      // index into source values, -1 = disabled
    int16_t destination = -1; // index into destination contributions, -1 = disabled
    float depth = 0.0f;       // -1..1 recommended; caller may clamp
    bool enabled = true;
    bool bipolar = false;     // if false, source is treated as 0..1
    ModCurve curve = ModCurve::Linear;
};

inline float shapeMod(float value01, ModCurve curve, bool bipolar) noexcept {
    float x = value01;
    if (!bipolar) {
        if (x < 0.0f) x = 0.0f;
        if (x > 1.0f) x = 1.0f;
    } else {
        if (x < -1.0f) x = -1.0f;
        if (x > 1.0f) x = 1.0f;
    }

    switch (curve) {
        case ModCurve::PositiveExp:
            return bipolar ? std::copysign(x * x, x) : x * x;
        case ModCurve::NegativeExp: {
            if (bipolar) {
                const float ax = std::abs(x);
                return std::copysign(1.0f - (1.0f - ax) * (1.0f - ax), x);
            }
            return 1.0f - (1.0f - x) * (1.0f - x);
        }
        case ModCurve::BipolarExp:
            return std::copysign(std::abs(x) * std::abs(x), x);
        case ModCurve::Linear:
        default:
            return x;
    }
}

// Fixed-capacity, RT-safe mod matrix. Caller provides source and destination
// buffers. Destinations are overwritten with summed modulation contributions.
template <size_t MaxSlots = 16>
class ModMatrix {
public:
    static constexpr size_t maxSlots = MaxSlots;

    std::array<ModSlot, MaxSlots> slots {};

    void clear() noexcept {
        for (auto& s : slots) s = ModSlot {};
    }

    // Sums modulation into dest[destCount]. dest is cleared first.
    void process(const float* sources, size_t sourceCount,
                 float* dest, size_t destCount) const noexcept {
        if (dest == nullptr) return;
        for (size_t i = 0; i < destCount; ++i) dest[i] = 0.0f;
        if (sources == nullptr) return;

        for (const auto& s : slots) {
            if (!s.enabled || s.depth == 0.0f) continue;
            if (s.source < 0 || s.destination < 0) continue;
            const auto si = static_cast<size_t>(s.source);
            const auto di = static_cast<size_t>(s.destination);
            if (si >= sourceCount || di >= destCount) continue;
            const float shaped = shapeMod(sources[si], s.curve, s.bipolar);
            dest[di] += shaped * s.depth;
        }
    }
};

} // namespace synth_foundation
