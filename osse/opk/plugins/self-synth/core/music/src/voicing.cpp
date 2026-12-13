#include "selfsynth/music/voicing.hpp"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <utility>

namespace selfsynth::music {

auto Voicing::from_notes(std::vector<Note> notes) -> std::optional<Voicing> {
    if (notes.empty()) {
        return std::nullopt;
    }
    for (std::size_t index = 1; index < notes.size(); ++index) {
        if (!(notes[index - 1] < notes[index])) {
            return std::nullopt;
        }
    }
    return Voicing{std::move(notes)};
}

auto Voicing::span() const noexcept -> int {
    if (notes_.empty()) {
        return 0;
    }
    return notes_.back().midi() - notes_.front().midi();
}

auto Voicing::transposed(Interval interval) const -> std::optional<Voicing> {
    std::vector<Note> result;
    result.reserve(notes_.size());
    for (const auto note : notes_) {
        const auto moved = transpose_note(note, interval);
        if (!moved.has_value()) {
            return std::nullopt;
        }
        result.push_back(*moved);
    }
    return Voicing::from_notes(std::move(result));
}

auto voicing_style_name(VoicingStyle style) noexcept -> std::string_view {
    switch (style) {
    case VoicingStyle::close:
        return "close";
    case VoicingStyle::open:
        return "open";
    case VoicingStyle::drop2:
        return "drop2";
    case VoicingStyle::drop3:
        return "drop3";
    case VoicingStyle::rootless:
        return "rootless";
    }
    return "close";
}

auto voice_leading_distance(const Voicing &from, const Voicing &to) noexcept -> int {
    if (from.empty() || to.empty()) {
        return 0;
    }

    int total = 0;
    for (const auto source : from.notes()) {
        int best = std::numeric_limits<int>::max();
        for (const auto target : to.notes()) {
            best = std::min(best, std::abs(source.midi() - target.midi()));
        }
        total += best;
    }
    return total;
}

} // namespace selfsynth::music
