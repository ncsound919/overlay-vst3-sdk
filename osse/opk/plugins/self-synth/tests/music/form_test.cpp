#include "selfsynth/music/form.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <stdexcept>
#include <vector>

using namespace selfsynth::music;

TEST_CASE("Every section kind has a name", "[music][form]") {
    REQUIRE(section_kind_count == 15);
    std::array<std::string_view, section_kind_count> names{};
    for (std::uint8_t raw = 0; raw < section_kind_count; ++raw) {
        const auto kind = static_cast<SectionKind>(raw);
        const auto name = section_kind_name(kind);
        REQUIRE_FALSE(name.empty());
        names[raw] = name;
    }
    for (std::size_t left = 0; left < names.size(); ++left) {
        for (std::size_t right = left + 1; right < names.size(); ++right) {
            REQUIRE(names[left] != names[right]);
        }
    }
}

TEST_CASE("Song forms reject invalid sections", "[music][form]") {
    REQUIRE_THROWS_AS((SongForm{"empty", {}}), std::invalid_argument);
    REQUIRE_THROWS_AS((SongForm{"bars", {{SectionKind::verse, 0, 50}}}), std::invalid_argument);
    REQUIRE_THROWS_AS((SongForm{"low", {{SectionKind::verse, 4, -1}}}), std::invalid_argument);
    REQUIRE_THROWS_AS((SongForm{"high", {{SectionKind::verse, 4, 101}}}), std::invalid_argument);
}

TEST_CASE("A song form maps bars to sections and energy", "[music][form]") {
    const SongForm form{
        "Test",
        {{SectionKind::intro, 4, 20}, {SectionKind::verse, 8, 50}, {SectionKind::chorus, 8, 90}}};

    REQUIRE(form.total_bars() == 20);
    REQUIRE(form.sections().size() == 3);

    REQUIRE(form.section_at_bar(0) == 0U);
    REQUIRE(form.section_at_bar(3) == 0U);
    REQUIRE(form.section_at_bar(4) == 1U);
    REQUIRE(form.section_at_bar(11) == 1U);
    REQUIRE(form.section_at_bar(12) == 2U);
    REQUIRE(form.section_at_bar(19) == 2U);
    REQUIRE(form.section_at_bar(20) == std::nullopt);
    REQUIRE(form.section_at_bar(-1) == std::nullopt);

    REQUIRE(form.energy_at_bar(0) == 20);
    REQUIRE(form.energy_at_bar(5) == 50);
    REQUIRE(form.energy_at_bar(15) == 90);
    REQUIRE(form.energy_at_bar(99) == std::nullopt);

    REQUIRE(form.bar_of_section(0) == 0);
    REQUIRE(form.bar_of_section(1) == 4);
    REQUIRE(form.bar_of_section(2) == 12);
    REQUIRE(form.bar_of_section(3) == std::nullopt);
}

TEST_CASE("Modern pop and EDM forms carry their signature sections", "[music][form]") {
    const auto pop = pop_form();
    REQUIRE(pop.sections().front().kind == SectionKind::intro);
    REQUIRE(pop.sections().back().kind == SectionKind::outro);
    REQUIRE(pop.total_bars() == 68);

    std::size_t choruses = 0;
    for (const auto &section : pop.sections()) {
        if (section.kind == SectionKind::chorus) {
            ++choruses;
        }
    }
    REQUIRE(choruses == 3);

    const auto edm = edm_form();
    REQUIRE(edm.total_bars() == 72);
    std::size_t drops = 0;
    for (const auto &section : edm.sections()) {
        if (section.kind == SectionKind::drop) {
            ++drops;
            REQUIRE(section.energy == 100);
        }
    }
    REQUIRE(drops == 2);
}

TEST_CASE("Jazz forms use AABA and blues layouts", "[music][form]") {
    const auto aaba = aaba_form();
    REQUIRE(aaba.total_bars() == 32);
    REQUIRE(aaba.sections()[0].kind == SectionKind::aSection);
    REQUIRE(aaba.sections()[2].kind == SectionKind::bSection);

    const auto rhythm = rhythm_changes_form();
    REQUIRE(rhythm.total_bars() == 32);
    REQUIRE(rhythm.sections()[0].kind == SectionKind::aSection);
    REQUIRE(rhythm.sections()[2].kind == SectionKind::bSection);

    const auto blues = twelve_bar_blues_form();
    REQUIRE(blues.total_bars() == 48);
    REQUIRE(blues.sections()[0].kind == SectionKind::head);
    REQUIRE(blues.sections()[1].kind == SectionKind::solo);
    REQUIRE(blues.sections()[2].kind == SectionKind::head);
    REQUIRE(blues.bar_of_section(1) == 12);
    REQUIRE(blues.bar_of_section(2) == 36);
}
