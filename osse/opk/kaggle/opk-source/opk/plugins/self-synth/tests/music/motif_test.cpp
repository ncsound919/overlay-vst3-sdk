#include "selfsynth/music/motif.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <span>

using namespace selfsynth::music;

namespace {

auto make_motif() -> Motif {
    const std::array<MotifEvent, 3> events{{
        MotifEvent{0, 0, 1, 0.60F},
        MotifEvent{4, 1, 2, 0.50F},
        MotifEvent{8, 2, 1, 0.40F},
    }};
    const auto motif = Motif::from_events(events);
    REQUIRE(motif.has_value());
    return *motif;
}

auto degrees(const Motif &motif) -> std::array<int, 3> {
    const auto events = motif.events();
    return {events[0].degree, events[1].degree, events[2].degree};
}

} // namespace

TEST_CASE("Motif construction is fixed-capacity and validated", "[music][motif]") {
    const auto motif = make_motif();
    REQUIRE(motif.size() == 3);
    REQUIRE_FALSE(motif.empty());

    REQUIRE(Motif::from_events(std::span<const MotifEvent>{}) == std::nullopt);

    const std::array<MotifEvent, 9> too_many{};
    REQUIRE(Motif::from_events(too_many) == std::nullopt);

    const std::array<MotifEvent, 1> bad_step{{MotifEvent{16, 0, 1, 0.5F}}};
    REQUIRE(Motif::from_events(bad_step) == std::nullopt);

    const std::array<MotifEvent, 1> bad_velocity{{MotifEvent{0, 0, 1, 0.0F}}};
    REQUIRE(Motif::from_events(bad_velocity) == std::nullopt);
}

TEST_CASE("Motif identity and transpose preserve rhythm", "[music][motif]") {
    const auto motif = make_motif();
    const auto same = transform_motif(motif, MotifTransform::identity);
    REQUIRE(same.size() == motif.size());
    REQUIRE(same.events()[0] == motif.events()[0]);
    REQUIRE(same.events()[2] == motif.events()[2]);

    const auto moved = transform_motif(motif, MotifTransform::transpose, 2);
    REQUIRE(degrees(moved) == std::array<int, 3>{2, 3, 4});
    REQUIRE(moved.events()[1].step == 4);
}

TEST_CASE("Motif inversion reflects around an axis", "[music][motif]") {
    const auto motif = make_motif();
    const auto inverted = transform_motif(motif, MotifTransform::invert, 1);
    REQUIRE(degrees(inverted) == std::array<int, 3>{2, 1, 0});
}

TEST_CASE("Motif retrograde reverses events and reflects the grid", "[music][motif]") {
    const auto motif = make_motif();
    const auto reversed = transform_motif(motif, MotifTransform::retrograde);
    const auto events = reversed.events();
    REQUIRE(events.size() == 3);
    REQUIRE(events[0].step == 7);
    REQUIRE(events[0].degree == 2);
    REQUIRE(events[1].step == 11);
    REQUIRE(events[2].step == 15);
    REQUIRE(events[2].degree == 0);
}

TEST_CASE("Motif augmentation and diminution are bounded", "[music][motif]") {
    const auto motif = make_motif();

    const auto augmented = transform_motif(motif, MotifTransform::augment);
    REQUIRE(augmented.events()[0].step == 0);
    REQUIRE(augmented.events()[1].step == 8);
    REQUIRE(augmented.events()[2].step == 15);
    REQUIRE(augmented.events()[1].length == 4);

    const auto diminished = transform_motif(motif, MotifTransform::diminish);
    REQUIRE(diminished.events()[0].step == 0);
    REQUIRE(diminished.events()[1].step == 2);
    REQUIRE(diminished.events()[2].step == 4);
    REQUIRE(diminished.events()[0].length == 1);
}

TEST_CASE("Motif shift clamps to the visible bar", "[music][motif]") {
    const auto motif = make_motif();

    const auto later = transform_motif(motif, MotifTransform::shift, 10);
    REQUIRE(later.events()[0].step == 10);
    REQUIRE(later.events()[1].step == 14);
    REQUIRE(later.events()[2].step == 15);

    const auto earlier = transform_motif(motif, MotifTransform::shift, -5);
    REQUIRE(earlier.events()[0].step == 0);
    REQUIRE(earlier.events()[1].step == 0);
    REQUIRE(earlier.events()[2].step == 3);
}
