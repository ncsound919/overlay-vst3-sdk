#include "selfsynth/taste/feedback.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>

using namespace selfsynth::taste;

TEST_CASE("Every feedback button round-trips through its name", "[taste][feedback]") {
    constexpr std::array<Button, 6> all{Button::mix, Button::vibe, Button::chords,
                                        Button::bop, Button::feel, Button::keep};
    static_assert(all.size() == static_cast<std::size_t>(button_count));

    for (const auto button : all) {
        const auto name = button_name(button);
        REQUIRE_FALSE(name.empty());
        const auto parsed = parse_button(name);
        REQUIRE(parsed.has_value());
        REQUIRE(*parsed == button);
    }

    // Names double as the wire/log format, so they must stay distinct.
    for (std::size_t left = 0; left < all.size(); ++left) {
        for (std::size_t right = left + 1; right < all.size(); ++right) {
            REQUIRE(button_name(all[left]) != button_name(all[right]));
        }
    }
}

TEST_CASE("parse_button rejects anything but the exact names", "[taste][feedback]") {
    REQUIRE_FALSE(parse_button("").has_value());
    REQUIRE_FALSE(parse_button("unknown").has_value());
    REQUIRE_FALSE(parse_button("Mix").has_value());
    REQUIRE_FALSE(parse_button("MIX").has_value());
    REQUIRE_FALSE(parse_button(" mix").has_value());
    REQUIRE_FALSE(parse_button("mix ").has_value());
    REQUIRE_FALSE(parse_button("keep!").has_value());
    REQUIRE_FALSE(parse_button("mix\n").has_value());
}

TEST_CASE("FeedbackEvent has a null default and value equality", "[taste][feedback]") {
    constexpr FeedbackEvent fresh;
    static_assert(fresh.bar == 0);
    static_assert(fresh.button == Button::mix);
    REQUIRE(fresh == FeedbackEvent{0, Button::mix});
    REQUIRE(fresh != FeedbackEvent{4, Button::mix});
    REQUIRE(fresh != FeedbackEvent{0, Button::keep});
    REQUIRE(FeedbackEvent{4, Button::chords} == FeedbackEvent{4, Button::chords});
}
