#include "selfsynth/music/style.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

using namespace selfsynth::music;

TEST_CASE("Every play style has a stable name and parses back", "[music][style]") {
    REQUIRE(play_style_count == 8);
    for (std::uint8_t index = 0; index < play_style_count; ++index) {
        const auto style = static_cast<PlayStyle>(index);
        const auto name = play_style_name(style);
        REQUIRE_FALSE(name.empty());
        REQUIRE(parse_play_style(name) == style);
    }
    REQUIRE(parse_play_style("straight") == PlayStyle::straight);
    REQUIRE(parse_play_style("half_time") == PlayStyle::half_time);
    REQUIRE(parse_play_style("Straight") == std::nullopt);
    REQUIRE(parse_play_style("") == std::nullopt);
}

TEST_CASE("Style profiles are bounded and internally consistent", "[music][style]") {
    for (std::uint8_t index = 0; index < play_style_count; ++index) {
        const auto style = static_cast<PlayStyle>(index);
        const auto profile = style_profile(style);
        REQUIRE(profile.style == style);
        REQUIRE(profile.syncopation >= 0);
        REQUIRE(profile.syncopation <= 100);
        REQUIRE(profile.density >= 0);
        REQUIRE(profile.density <= 100);
        REQUIRE(profile.ghost >= 0);
        REQUIRE(profile.ghost <= 100);
        REQUIRE(profile.accent >= 0);
        REQUIRE(profile.accent <= 100);
        REQUIRE(profile.legato >= 0);
        REQUIRE(profile.legato <= 100);
        REQUIRE((profile.swing == 0 || profile.swing == 1));
        REQUIRE((profile.push == 0 || profile.push == 1));
        REQUIRE((profile.laid_back == 0 || profile.laid_back == 1));
    }

    REQUIRE(style_profile(PlayStyle::straight).swing == 0);
    REQUIRE(style_profile(PlayStyle::swing).swing == 1);
    REQUIRE(style_profile(PlayStyle::laid_back).laid_back == 1);
    REQUIRE(style_profile(PlayStyle::pushed).push == 1);
    REQUIRE(style_profile(PlayStyle::dilla).syncopation >
            style_profile(PlayStyle::straight).syncopation);
    REQUIRE(style_profile(PlayStyle::trap).density > style_profile(PlayStyle::half_time).density);
}
