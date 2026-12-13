#include "selfsynth/music/arrangement.hpp"
#include "selfsynth/music/syncopation.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>

using namespace selfsynth::music;

TEST_CASE("Metric weights put the downbeat above the other beats", "[music][syncopation]") {
    REQUIRE(metric_weight(0) == 5);
    REQUIRE(metric_weight(4) == 3);
    REQUIRE(metric_weight(8) == 4);
    REQUIRE(metric_weight(12) == 3);
    REQUIRE(metric_weight(2) == 2);
    REQUIRE(metric_weight(1) == 1);
    REQUIRE(metric_weight(15) == 1);
    REQUIRE(metric_weight(-1) == 1);
    REQUIRE(metric_weight(16) == 5);
}

TEST_CASE("A straight quarter-note pulse has no metric tension", "[music][syncopation]") {
    const std::array<int, 4> onsets{0, 4, 8, 12};
    const auto score = syncopation_index(onsets);
    REQUIRE(score.onsets == 4);
    REQUIRE(score.offbeat_onsets == 0);
    REQUIRE(score.index == 0);
    REQUIRE(score.normalised == 0);
    REQUIRE(score.suspensions == 0);
    REQUIRE(score.anticipations == 0);
}

TEST_CASE("A weak onset without a following strong onset is syncopated", "[music][syncopation]") {
    const std::array<int, 1> late_sixteenth{3};
    const auto late = syncopation_index(late_sixteenth);
    REQUIRE(late.onsets == 1);
    REQUIRE(late.offbeat_onsets == 1);
    REQUIRE(late.index == 2);
    REQUIRE(late.normalised == 50);
    REQUIRE(late.suspensions == 1);

    const std::array<int, 1> offbeat_eighth{2};
    const auto eighth = syncopation_index(offbeat_eighth);
    REQUIRE(eighth.index == 1);
    REQUIRE(eighth.normalised == 25);

    const std::array<int, 1> last_step{15};
    const auto last = syncopation_index(last_step);
    REQUIRE(last.index == 4);
    REQUIRE(last.normalised == 100);
    REQUIRE(last.anticipations == 1);
    REQUIRE(last.suspensions == 1);
}

TEST_CASE("Duplicate onsets count once and empty rhythm is silent", "[music][syncopation]") {
    const std::array<int, 4> duplicated{3, 3, 4, 4};
    const auto score = syncopation_index(duplicated);
    REQUIRE(score.onsets == 2);
    REQUIRE(score.index == 0);

    const auto empty = syncopation_index(std::span<const int>{});
    REQUIRE(empty.onsets == 0);
    REQUIRE(empty.index == 0);
    REQUIRE(empty.normalised == 0);
}

TEST_CASE("A bar score combines note and drum onsets", "[music][syncopation]") {
    BarArrangement bar;
    bar.add_note(ArrangementPart::keys, 60, 0.5F, 2, 1);
    bar.add_drum(DrumVoice::snare, 0.5F, 3);

    const std::array<int, 2> onsets{2, 3};
    const auto expected = syncopation_index(onsets);
    const auto score = bar_syncopation(bar);
    REQUIRE(score.onsets == expected.onsets);
    REQUIRE(score.index == expected.index);
    REQUIRE(score.normalised == expected.normalised);
}
