#include "selfsynth/music/style.hpp"

namespace selfsynth::music {

auto play_style_name(PlayStyle style) noexcept -> std::string_view {
    switch (style) {
    case PlayStyle::straight:
        return "straight";
    case PlayStyle::swing:
        return "swing";
    case PlayStyle::shuffle:
        return "shuffle";
    case PlayStyle::laid_back:
        return "laid_back";
    case PlayStyle::pushed:
        return "pushed";
    case PlayStyle::dilla:
        return "dilla";
    case PlayStyle::trap:
        return "trap";
    case PlayStyle::half_time:
        return "half_time";
    }
    return "straight";
}

auto parse_play_style(std::string_view name) noexcept -> std::optional<PlayStyle> {
    for (std::uint8_t index = 0; index < play_style_count; ++index) {
        const auto style = static_cast<PlayStyle>(index);
        if (play_style_name(style) == name) {
            return style;
        }
    }
    return std::nullopt;
}

auto style_profile(PlayStyle style) noexcept -> StyleProfile {
    switch (style) {
    case PlayStyle::straight:
        return StyleProfile{style, 0, 0, 0, 25, 50, 20, 50, 50};
    case PlayStyle::swing:
        return StyleProfile{style, 1, 0, 0, 55, 55, 30, 55, 60};
    case PlayStyle::shuffle:
        return StyleProfile{style, 1, 0, 0, 50, 50, 25, 55, 65};
    case PlayStyle::laid_back:
        return StyleProfile{style, 0, 0, 1, 35, 45, 25, 45, 70};
    case PlayStyle::pushed:
        return StyleProfile{style, 0, 1, 0, 60, 55, 25, 60, 45};
    case PlayStyle::dilla:
        return StyleProfile{style, 1, 0, 1, 80, 45, 50, 40, 55};
    case PlayStyle::trap:
        return StyleProfile{style, 0, 1, 0, 70, 65, 55, 60, 35};
    case PlayStyle::half_time:
        return StyleProfile{style, 0, 0, 1, 40, 35, 20, 50, 60};
    }
    return StyleProfile{};
}

} // namespace selfsynth::music
