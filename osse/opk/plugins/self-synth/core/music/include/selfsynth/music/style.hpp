#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace selfsynth::music {

/// Performance feel, independent of genre. The arranger turns a style into
/// concrete grid positions, velocities and density; it is not a preset by
/// itself.
enum class PlayStyle : std::uint8_t {
    straight = 0,
    swing,
    shuffle,
    laid_back,
    pushed,
    dilla,
    trap,
    half_time,
};

inline constexpr std::uint8_t play_style_count = 8;

/// Coarse, inspectable style parameters. All values are 0-100 except the
/// three 0/1 feel flags, so a caller can compare and interpolate profiles
/// without knowing the arranger's internals.
struct StyleProfile {
    PlayStyle style{PlayStyle::straight};
    int swing{0};
    int push{0};
    int laid_back{0};
    int syncopation{0};
    int density{50};
    int ghost{0};
    int accent{50};
    int legato{50};
};

[[nodiscard]] auto play_style_name(PlayStyle style) noexcept -> std::string_view;
[[nodiscard]] auto parse_play_style(std::string_view name) noexcept -> std::optional<PlayStyle>;
[[nodiscard]] auto style_profile(PlayStyle style) noexcept -> StyleProfile;

} // namespace selfsynth::music
