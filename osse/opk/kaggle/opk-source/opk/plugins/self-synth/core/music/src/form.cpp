#include "selfsynth/music/form.hpp"

#include <stdexcept>
#include <utility>

namespace selfsynth::music {

auto section_kind_name(SectionKind kind) -> std::string_view {
    switch (kind) {
    case SectionKind::intro:
        return "Intro";
    case SectionKind::verse:
        return "Verse";
    case SectionKind::preChorus:
        return "Pre-chorus";
    case SectionKind::chorus:
        return "Chorus";
    case SectionKind::postChorus:
        return "Post-chorus";
    case SectionKind::bridge:
        return "Bridge";
    case SectionKind::breakdown:
        return "Breakdown";
    case SectionKind::build:
        return "Build";
    case SectionKind::drop:
        return "Drop";
    case SectionKind::solo:
        return "Solo";
    case SectionKind::head:
        return "Head";
    case SectionKind::aSection:
        return "A";
    case SectionKind::bSection:
        return "B";
    case SectionKind::cSection:
        return "C";
    case SectionKind::outro:
        return "Outro";
    }
    return "Section";
}

SongForm::SongForm(std::string name, std::vector<Section> sections)
    : name_(std::move(name)), sections_(std::move(sections)) {
    if (sections_.empty()) {
        throw std::invalid_argument{"song form must contain at least one section"};
    }
    for (const auto &section : sections_) {
        if (section.bars < 1) {
            throw std::invalid_argument{"section must span at least one bar"};
        }
        if (section.energy < 0 || section.energy > 100) {
            throw std::invalid_argument{"section energy must be in [0, 100]"};
        }
    }
}

auto SongForm::total_bars() const noexcept -> int {
    int total = 0;
    for (const auto &section : sections_) {
        total += section.bars;
    }
    return total;
}

auto SongForm::section_at_bar(int bar) const noexcept -> std::optional<std::size_t> {
    if (bar < 0) {
        return std::nullopt;
    }
    int start = 0;
    for (std::size_t index = 0; index < sections_.size(); ++index) {
        const auto end = start + sections_[index].bars;
        if (bar >= start && bar < end) {
            return index;
        }
        start = end;
    }
    return std::nullopt;
}

auto SongForm::energy_at_bar(int bar) const noexcept -> std::optional<int> {
    const auto index = section_at_bar(bar);
    if (!index.has_value()) {
        return std::nullopt;
    }
    return sections_[*index].energy;
}

auto SongForm::bar_of_section(std::size_t index) const noexcept -> std::optional<int> {
    if (index >= sections_.size()) {
        return std::nullopt;
    }
    int start = 0;
    for (std::size_t current = 0; current < index; ++current) {
        start += sections_[current].bars;
    }
    return start;
}

auto pop_form() -> SongForm {
    return SongForm{"Pop",
                    {
                        {SectionKind::intro, 4, 20},
                        {SectionKind::verse, 8, 45},
                        {SectionKind::preChorus, 4, 60},
                        {SectionKind::chorus, 8, 85},
                        {SectionKind::verse, 8, 50},
                        {SectionKind::preChorus, 4, 65},
                        {SectionKind::chorus, 8, 90},
                        {SectionKind::bridge, 8, 55},
                        {SectionKind::build, 4, 75},
                        {SectionKind::chorus, 8, 100},
                        {SectionKind::outro, 4, 30},
                    }};
}

auto aaba_form() -> SongForm {
    return SongForm{"AABA",
                    {
                        {SectionKind::aSection, 8, 60},
                        {SectionKind::aSection, 8, 65},
                        {SectionKind::bSection, 8, 55},
                        {SectionKind::aSection, 8, 75},
                    }};
}

auto twelve_bar_blues_form() -> SongForm {
    return SongForm{"Twelve-bar blues",
                    {
                        {SectionKind::head, 12, 70},
                        {SectionKind::solo, 24, 60},
                        {SectionKind::head, 12, 85},
                    }};
}

auto rhythm_changes_form() -> SongForm {
    return SongForm{"Rhythm changes",
                    {
                        {SectionKind::aSection, 8, 65},
                        {SectionKind::aSection, 8, 70},
                        {SectionKind::bSection, 8, 60},
                        {SectionKind::aSection, 8, 80},
                    }};
}

auto edm_form() -> SongForm {
    return SongForm{"EDM",
                    {
                        {SectionKind::intro, 8, 25},
                        {SectionKind::build, 8, 60},
                        {SectionKind::drop, 16, 100},
                        {SectionKind::breakdown, 8, 40},
                        {SectionKind::build, 8, 70},
                        {SectionKind::drop, 16, 100},
                        {SectionKind::outro, 8, 30},
                    }};
}

} // namespace selfsynth::music
