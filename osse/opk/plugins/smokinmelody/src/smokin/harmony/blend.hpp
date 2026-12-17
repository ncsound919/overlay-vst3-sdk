#pragma once

#include "smokin/harmony/strain.hpp"

#include <array>
#include <string>

namespace smokin::harmony {

/// Raw (unnormalised) weight per strain. All blending flows through here.
struct Blend {
    std::array<double, strainCount> weights{};

    [[nodiscard]] auto empty() const noexcept -> bool;
    [[nodiscard]] auto normalized() const noexcept -> std::array<double, strainCount>;
    [[nodiscard]] auto dominant() const noexcept -> Strain;
    /// Human label such as "Trap" or "Trap x Neo Soul".
    [[nodiscard]] auto label() const -> std::string;
};

[[nodiscard]] auto single(Strain strain) noexcept -> Blend;
/// weightA is the share of `a` (0..1); the rest goes to `b`.
[[nodiscard]] auto mix(Strain a, Strain b, double weightA) noexcept -> Blend;

/// A continuous harmonic personality interpolated from a Blend.
struct BlendedProfile {
    std::array<std::array<double, 7>, 7> transitions{};
    std::array<double, 7> opening{};
    std::array<double, 7> cadence{};
    double extension = 0.5;
    double upperStack = 0.3;
    double borrowed = 0.1;
    double sus = 0.12;
    double altered = 0.12;
    Groove groove{};
    BassStyle bass = BassStyle::eight08;
    AccentStyle accent = AccentStyle::stabs;
    HarmonyTricks tricks{};
    music::VoicingStyle voicing = music::VoicingStyle::close;
    Strain dominant = Strain::trap;
};

[[nodiscard]] auto blendProfiles(const Blend &blend) noexcept -> BlendedProfile;

} // namespace smokin::harmony
