#pragma once

// Breakbeat generator: fills the 16-step pattern from a style, an intensity
// and a seed. The templates follow published transcriptions of classic breaks
// (Amen Brothers - bar 1, Funky Drummer, Impeach the President, When the Levee
// Breaks) plus two drum-machine styles (boom bap, jungle); the seed randomises
// ghost notes, hat sparks and the fill - the same seed always produces the
// same break.
//
// Breakbeat logic:
// - anchors: kick on the 1, snare on 2 and 4, always present;
// - the template's syncopated kicks/snares are placed from the transcription;
// - ghost notes are a separate, quiet layer (velocity 2..6, well below the
//   backbeat) that never sits on an anchor or right next to one;
// - hats stay continuous, with quieter 16th sparks between the main hits;
// - a phrase fill closes the bar as intensity rises;
// - kicks are removed from the backbeat unless the style is jungle.
//
// Pad indices follow the default kit layout (kick 0, snare 1, rim 2, clap 3,
// closed hat 4, open hat 5, toms 6-8, conga 9, cowbell 10, tamb 11, shaker 12,
// crash 13, ride 14, side stick 15).

#include <algorithm>
#include <cstdint>

#include "Pattern.h"

namespace drumo {

inline constexpr int kNumBreakStyles = 6;
inline constexpr int kBreakAmen = 0;
inline constexpr int kBreakFunkyDrummer = 1;
inline constexpr int kBreakImpeach = 2;
inline constexpr int kBreakLevee = 3;
inline constexpr int kBreakBoomBap = 4;
inline constexpr int kBreakJungle = 5;

struct BreakParams {
    int style = 0;
    float intensity = 0.6f;  // 0 = skeleton, 1 = busy
    std::uint32_t seed = 1;  // same seed = same break
};

namespace break_detail {

struct Rng {
    std::uint32_t state;
    std::uint32_t next() noexcept {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    float chance() noexcept { return static_cast<float>(next() >> 8) * (1.0f / 16777216.0f); }
    bool roll(float probability) noexcept { return chance() < probability; }
    int range(int lo, int hi) noexcept {
        return lo + static_cast<int>(next() % static_cast<std::uint32_t>(hi - lo + 1));
    }
};

inline std::uint16_t stepBits(std::initializer_list<int> steps) noexcept {
    std::uint16_t mask = 0;
    for (const int step : steps) mask |= static_cast<std::uint16_t>(1u << step);
    return mask;
}

struct BreakTemplate {
    std::uint16_t kick;
    std::uint16_t snare;    // audible off-beat snares (medium velocity)
    std::uint16_t ghost;    // quiet snares from the transcription
    std::uint16_t openHat;
    std::uint16_t closedHat;
};

inline BreakTemplate breakTemplate(int style) noexcept {
    switch (style) {
        case kBreakAmen:
            // Bar 1: kick 1, 1&, 3&, 3a; snare 2, 2a, 3e, 4, 4a; ride eighths.
            return {stepBits({0, 2, 10, 11}), stepBits({7, 9}), stepBits({15}), stepBits({8}),
                    stepBits({0, 2, 4, 6, 8, 10, 12, 14})};
        case kBreakFunkyDrummer:
            // Kick 1, 3, 7, 11, 14; snare 5, 8, 10, 12, 13, 16; open hat 8, 14.
            return {stepBits({0, 2, 6, 10, 13}), stepBits({7, 9, 11, 15}), stepBits({}),
                    stepBits({7, 13}), stepBits({0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 14, 15})};
        case kBreakImpeach:
            // Kick 1, 8, 9, 15; snare 5, 13; closed hat 1, 3, 5, 7, 8, 9, 13, 15; open hat 11.
            return {stepBits({0, 7, 8, 14}), stepBits({}), stepBits({6, 10}),
                    stepBits({10}), stepBits({0, 2, 4, 6, 7, 8, 12, 14})};
        case kBreakLevee:
            // Kick 1, 2, 8, 11, 12; snare 5, 13; hat eighths.
            return {stepBits({0, 1, 7, 10, 11}), stepBits({}), stepBits({6, 14}),
                    stepBits({}), stepBits({0, 2, 4, 6, 8, 10, 12, 14})};
        case kBreakBoomBap:
            // Laid-back hip-hop: sparse kick, loose ghosts, 8th hats.
            return {stepBits({0, 7, 10}), stepBits({}), stepBits({6, 14}), stepBits({}),
                    stepBits({0, 2, 4, 6, 8, 10, 12, 14})};
        default:
            // Jungle: chopped, dense - double kicks and 16th hats.
            return {stepBits({0, 3, 10}), stepBits({7, 15}), stepBits({6, 9, 14}),
                    stepBits({11}), stepBits({0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15})};
    }
}

}  // namespace break_detail

// Writes a break into `pattern` (clears it first). Deterministic per seed.
inline void generateBreak(PatternStore& pattern, const BreakParams& params) noexcept {
    using namespace break_detail;
    Rng rng{params.seed != 0 ? params.seed : 0x9E3779B9u};
    const float amount = std::clamp(params.intensity, 0.0f, 1.0f);
    const int style = std::clamp(params.style, 0, kNumBreakStyles - 1);
    const BreakTemplate tmpl = breakTemplate(style);

    pattern.clear();

    const auto hit = [&pattern](int pad, int step, int velocity) {
        if (step < 0 || step >= kNumSteps || velocity <= 0) return;
        pattern.setVelocity(pad, step, std::min(velocity, kMaxVelocity));
    };

    // --- anchors -----------------------------------------------------------
    hit(0, 0, 13);
    hit(1, 4, 13);
    hit(1, 12, 13);

    // --- template layer ----------------------------------------------------
    for (int step = 0; step < kNumSteps; ++step) {
        const auto bit = static_cast<std::uint16_t>(1u << step);
        if ((tmpl.kick & bit) != 0) {
            hit(0, step, step % 4 == 0 ? 12 : 9 + rng.range(0, 2));
        }
        if ((tmpl.snare & bit) != 0) hit(1, step, 7 + rng.range(0, 2));
        if ((tmpl.ghost & bit) != 0) hit(1, step, 3 + rng.range(0, 2));
        if ((tmpl.openHat & bit) != 0) hit(5, step, 6 + rng.range(0, 2));
        if ((tmpl.closedHat & bit) != 0) {
            hit(4, step, step % 4 == 0 ? 8 : step % 2 == 0 ? 7 : 5);
        }
    }

    // The shipped jungle template deliberately keeps 16th hats; the others get
    // 8th continuity even when the transcription leaves a hole.
    if (style != kBreakJungle) {
        for (int step = 0; step < kNumSteps; step += 2) {
            if (pattern.velocity(4, step) == 0) hit(4, step, step % 4 == 0 ? 8 : 6);
        }
    }

    // --- ghost notes: quiet layer, never on or beside an anchor ------------
    for (int step = 0; step < kNumSteps; ++step) {
        if (pattern.velocity(1, step) != 0) continue;
        const bool nearAnchor = std::abs(step - 4) <= 1 || std::abs(step - 12) <= 1;
        if (nearAnchor) continue;
        if (rng.roll(0.1f + 0.45f * amount)) hit(1, step, 2 + rng.range(0, 2));
    }
    // A two-hit ghost roll (the "tumble" in the classic breaks).
    if (rng.roll(0.15f + 0.4f * amount)) {
        const int start = rng.range(0, 3) * 4 + 2;  // e.g. steps 3-4, 7-8 ...
        for (int i = 0; i < 2; ++i) {
            const int step = (start + i) % kNumSteps;
            if (pattern.velocity(1, step) == 0 && step != 4 && step != 12) {
                hit(1, step, 2 + rng.range(0, 2));
            }
        }
    }

    // --- hat sparks between the main hits ----------------------------------
    for (int step = 1; step < kNumSteps; step += 2) {
        if (pattern.velocity(4, step) == 0 && rng.roll(0.1f + 0.3f * amount)) {
            hit(4, step, 4);
        }
    }

    // --- logic: kicks never sit on the backbeat (jungle chops do) ----------
    if (style != kBreakJungle) {
        pattern.setVelocity(0, 4, 0);
        pattern.setVelocity(0, 12, 0);
    }

    // --- fill: the last two steps get busier as intensity rises -----------
    if (rng.roll(0.25f + 0.5f * amount)) {
        hit(style == kBreakBoomBap ? 1 : 6, 14, 8);
        if (rng.roll(0.5f)) hit(style == kBreakBoomBap ? 1 : 7, 15, 7);
    }

    // --- crash on the 1 sometimes ----------------------------------------
    if (rng.roll(0.2f + 0.3f * amount)) hit(13, 0, 7);

    // Downbeat accents give the pattern its phrase.
    pattern.setAccents(0x1111u);
}

}  // namespace drumo
