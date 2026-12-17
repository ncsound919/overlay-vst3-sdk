#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace selfsynth::taste {

/// The five feedback buttons plus Keep (PLATFORM.md §5). Feedback adjusts
/// sampling bias only; it never becomes model weights.
enum class Button : std::uint8_t {
    mix = 0,
    vibe,
    chords,
    bop,
    feel,
    keep,
};

inline constexpr std::uint8_t button_count = 6;

[[nodiscard]] inline auto button_name(Button button) noexcept -> std::string_view {
    switch (button) {
    case Button::mix:
        return "mix";
    case Button::vibe:
        return "vibe";
    case Button::chords:
        return "chords";
    case Button::bop:
        return "bop";
    case Button::feel:
        return "feel";
    case Button::keep:
        return "keep";
    }
    return "mix";
}

[[nodiscard]] inline auto parse_button(std::string_view text) noexcept -> std::optional<Button> {
    if (text == button_name(Button::mix)) {
        return Button::mix;
    }
    if (text == button_name(Button::vibe)) {
        return Button::vibe;
    }
    if (text == button_name(Button::chords)) {
        return Button::chords;
    }
    if (text == button_name(Button::bop)) {
        return Button::bop;
    }
    if (text == button_name(Button::feel)) {
        return Button::feel;
    }
    if (text == button_name(Button::keep)) {
        return Button::keep;
    }
    return std::nullopt;
}

/// One recorded button press. `bar` is the absolute session bar it targeted, so
/// a log can be replayed or audited later.
struct FeedbackEvent {
    int bar{0};
    Button button{Button::mix};

    friend auto operator==(const FeedbackEvent &, const FeedbackEvent &) noexcept -> bool = default;
};

} // namespace selfsynth::taste
