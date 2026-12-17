#include "smokin/music/motif.hpp"

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <span>

namespace smokin::music {

auto Motif::from_events(std::span<const MotifEvent> events) -> std::optional<Motif> {
    if (events.empty() || events.size() > static_cast<std::size_t>(max_events)) {
        return std::nullopt;
    }

    Motif result;
    for (const auto &event : events) {
        if (event.step < 0 || event.step > 15 || event.length < 1 || event.length > 16 ||
            event.velocity < 0.05F || event.velocity > 1.0F) {
            return std::nullopt;
        }
        result.events_[static_cast<std::size_t>(result.count_)] = event;
        result.count_ += 1;
    }
    return result;
}

auto transform_motif(const Motif &motif, MotifTransform transform,
                     int parameter) noexcept -> Motif {
    const auto source = motif.events();
    std::array<MotifEvent, Motif::max_events> transformed{};
    const auto count = source.size();

    for (std::size_t index = 0; index < count; ++index) {
        const auto source_index =
            transform == MotifTransform::retrograde ? count - 1 - index : index;
        auto event = source[source_index];

        switch (transform) {
        case MotifTransform::identity:
            break;
        case MotifTransform::transpose:
            event.degree += parameter;
            break;
        case MotifTransform::invert:
            event.degree = 2 * parameter - event.degree;
            break;
        case MotifTransform::retrograde:
            event.step = 15 - event.step;
            break;
        case MotifTransform::augment:
            event.step = std::min(15, event.step * 2);
            event.length = std::min(16, event.length * 2);
            break;
        case MotifTransform::diminish:
            event.step /= 2;
            event.length = std::max(1, event.length / 2);
            break;
        case MotifTransform::shift: {
            const auto moved = static_cast<long long>(event.step) + parameter;
            event.step = static_cast<int>(std::clamp(moved, 0LL, 15LL));
            break;
        }
        }

        transformed[index] = event;
    }

    const auto result = Motif::from_events(std::span<const MotifEvent>{transformed.data(), count});
    return result.value_or(motif);
}

namespace {

/// Built once: Motif::from_events validates each cell, so the table is real
/// data, not a compile-time guess.
const std::array<LibraryMotif, motifLibraryCount> &motifLibrary() {
    static const auto table = [] {
        const auto build = [](std::string_view id, std::string_view name,
                              std::initializer_list<MotifEvent> events) -> LibraryMotif {
            const auto motif =
                Motif::from_events(std::span<const MotifEvent>{events.begin(), events.size()});
            return LibraryMotif{id, name, motif.value_or(Motif{})};
        };
        return std::array<LibraryMotif, motifLibraryCount>{{
            build("hook-up", "Hook Up",
                  {{0, 2, 2, 0.60F}, {3, 1, 2, 0.55F}, {6, 3, 2, 0.52F}, {10, 2, 2, 0.50F},
                   {14, 1, 2, 0.48F}}),
            build("hook-down", "Hook Down",
                  {{2, 3, 2, 0.58F}, {5, 2, 2, 0.53F}, {8, 3, 2, 0.52F}, {12, 1, 2, 0.50F},
                   {14, 2, 2, 0.48F}}),
            build("answer-call", "Answer Call",
                  {{0, 1, 2, 0.60F}, {2, 2, 2, 0.54F}, {7, 0, 2, 0.52F}, {11, 3, 2, 0.50F},
                   {14, 2, 2, 0.48F}}),
            build("short-stab", "Short Stab",
                  {{0, 2, 1, 0.60F}, {4, 3, 1, 0.54F}, {7, 1, 1, 0.52F}, {10, 2, 1, 0.50F},
                   {13, 0, 1, 0.48F}}),
            build("gospel-run", "Gospel Run",
                  {{0, 0, 1, 0.58F}, {1, 1, 1, 0.56F}, {2, 2, 1, 0.55F}, {3, 3, 1, 0.54F},
                   {6, 2, 2, 0.52F}, {10, 1, 2, 0.50F}, {14, 0, 2, 0.48F}}),
            build("triplet-lilt", "Triplet Lilt",
                  {{0, 0, 2, 0.58F}, {2, 1, 2, 0.54F}, {4, 2, 2, 0.52F}, {6, 1, 2, 0.50F},
                   {8, 0, 2, 0.50F}, {10, 2, 2, 0.48F}, {12, 1, 2, 0.46F}}),
            build("syncopated", "Syncopated",
                  {{0, 2, 2, 0.60F}, {3, 3, 1, 0.56F}, {6, 1, 2, 0.54F}, {9, 2, 1, 0.52F},
                   {11, 0, 2, 0.50F}, {14, 3, 2, 0.48F}}),
            build("descending", "Descending",
                  {{0, 3, 2, 0.58F}, {2, 2, 2, 0.55F}, {4, 1, 2, 0.53F}, {6, 0, 2, 0.52F},
                   {10, 2, 2, 0.50F}, {14, 1, 2, 0.48F}}),
            build("pedal-tone", "Pedal Tone",
                  {{0, 0, 2, 0.56F}, {2, 0, 2, 0.54F}, {4, 0, 2, 0.52F}, {7, 2, 2, 0.52F},
                   {10, 0, 2, 0.50F}, {14, 1, 2, 0.48F}}),
            build("pickup", "Pickup",
                  {{6, 2, 2, 0.56F}, {7, 1, 1, 0.54F}, {10, 3, 2, 0.54F}, {12, 2, 2, 0.52F},
                   {15, 0, 1, 0.50F}}),
            build("wide-leap", "Wide Leap",
                  {{0, 0, 2, 0.58F}, {3, 3, 2, 0.54F}, {8, 1, 2, 0.54F}, {12, 3, 2, 0.52F},
                   {15, 2, 1, 0.50F}}),
            build("ballad", "Ballad",
                  {{0, 1, 4, 0.50F}, {6, 2, 4, 0.48F}, {10, 1, 4, 0.46F}, {14, 0, 2, 0.44F}}),
        }};
    }();
    return table;
}

} // namespace

auto libraryMotif(int index) noexcept -> const LibraryMotif & {
    const auto wrapped = ((index % motifLibraryCount) + motifLibraryCount) % motifLibraryCount;
    return motifLibrary()[static_cast<std::size_t>(wrapped)];
}

auto findLibraryMotif(std::string_view id) noexcept -> std::optional<int> {
    for (int index = 0; index < motifLibraryCount; ++index) {
        if (libraryMotif(index).id == id) {
            return index;
        }
    }
    return std::nullopt;
}

} // namespace smokin::music
