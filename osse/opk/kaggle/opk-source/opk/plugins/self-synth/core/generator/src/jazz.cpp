#include "selfsynth/generator/jazz.hpp"

#include "selfsynth/music/jazz.hpp"
#include "selfsynth/music/theory.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace selfsynth::generator {
namespace {

using music::Chord;
using music::ChordEvent;
using music::ChordQuality;
using music::Key;
using music::Mode;
using music::PitchClass;

[[nodiscard]] auto is_minor(const Key &key) noexcept -> bool {
    return key.mode() != Mode::major && key.mode() != Mode::mixolydian;
}

[[nodiscard]] auto scale_root(const Key &key, int degree) noexcept -> PitchClass {
    const auto scale = music::scale_intervals(key.mode());
    if (scale.empty()) {
        return key.tonic();
    }
    const auto index = static_cast<std::size_t>(((degree - 1) % 7 + 7) % 7);
    return music::transpose_pitch_class(key.tonic(), scale[index % scale.size()]);
}

[[nodiscard]] auto event(Chord chord, int bars) -> ChordEvent {
    return ChordEvent{chord, std::max(1, bars), std::nullopt};
}

[[nodiscard]] auto copy_events(const music::Progression &progression) -> std::vector<ChordEvent> {
    return std::vector<ChordEvent>(progression.events().begin(), progression.events().end());
}

[[nodiscard]] auto tonic_quality(const Key &key) noexcept -> ChordQuality {
    return is_minor(key) ? ChordQuality::minorMajor7 : ChordQuality::major7;
}

[[nodiscard]] auto build_cell(const Key &key, std::size_t index) -> std::vector<ChordEvent> {
    const auto minor = is_minor(key);
    switch (index % 8U) {
    case 0: {
        music::jazz::TwoFiveOneOptions options;
        options.minor = minor;
        options.i_bars = 2;
        return copy_events(music::jazz::two_five_one(key, options));
    }
    case 1: {
        music::jazz::TwoFiveOneOptions options;
        options.minor = minor;
        options.i_bars = 2;
        auto cell = copy_events(music::jazz::two_five_one(key, options));
        if (cell.size() >= 2) {
            const auto substitute = music::jazz::tritone_substitute(cell[1].chord);
            if (substitute.has_value()) {
                cell[1].chord = *substitute;
            }
        }
        return cell;
    }
    case 2:
        return copy_events(music::jazz::backdoor_two_five(key));
    case 3:
        return copy_events(music::jazz::twelve_bar_blues(key));
    case 4:
        return copy_events(music::jazz::rhythm_changes_a(key));
    case 5:
        return copy_events(music::jazz::rhythm_changes(key));
    case 6: {
        std::vector<ChordEvent> cell;
        cell.push_back(event(Chord{key.tonic(), tonic_quality(key)}, 1));
        cell.push_back(event(Chord{scale_root(key, 6), ChordQuality::dominant7}, 1));
        cell.push_back(event(
            Chord{scale_root(key, 2), minor ? ChordQuality::halfDiminished7 : ChordQuality::minor7},
            1));
        const auto v7 = Chord{scale_root(key, 5), ChordQuality::dominant7};
        const auto substitute = music::jazz::tritone_substitute(v7);
        cell.push_back(event(substitute.has_value() ? *substitute : v7, 1));
        return cell;
    }
    default: {
        std::vector<ChordEvent> cell;
        cell.push_back(event(Chord{key.tonic(), tonic_quality(key)}, 1));
        cell.push_back(event(Chord{scale_root(key, 4), ChordQuality::minor7}, 1));
        cell.push_back(event(
            Chord{music::transpose_pitch_class(key.tonic(), 10), ChordQuality::dominant7}, 1));
        cell.push_back(event(Chord{key.tonic(), tonic_quality(key)}, 1));
        return cell;
    }
    }
}

[[nodiscard]] auto colourise(ChordQuality quality, std::uint64_t seed,
                             std::size_t index) noexcept -> ChordQuality {
    const auto pick = (seed >> ((index % 8U) * 3U)) & 0x7U;
    switch (quality) {
    case ChordQuality::major7:
        if (pick == 0) {
            return ChordQuality::major9;
        }
        if (pick == 1) {
            return ChordQuality::major7sharp11;
        }
        return quality;
    case ChordQuality::minor7:
        return pick == 0 ? ChordQuality::minor9 : quality;
    case ChordQuality::minorMajor7:
        return pick == 0 ? ChordQuality::minorMajor9 : quality;
    case ChordQuality::dominant7:
        if (pick == 0) {
            return ChordQuality::dominant9;
        }
        if (pick == 1) {
            return ChordQuality::dominant13;
        }
        if (pick == 2) {
            return ChordQuality::dominant7b9;
        }
        if (pick == 3) {
            return ChordQuality::dominant7sharp11;
        }
        return quality;
    case ChordQuality::major:
        return pick == 0 ? ChordQuality::add9 : quality;
    default:
        return quality;
    }
}

[[nodiscard]] auto with_quality(const Chord &chord, ChordQuality quality) -> Chord {
    if (chord.has_slash_bass()) {
        return Chord{chord.root(), quality, *chord.slash_bass()};
    }
    return Chord{chord.root(), quality};
}

void add_chromatic_root(std::vector<PitchClass> &roots, const Key &key, PitchClass pitch) {
    if (key.contains(pitch)) {
        return;
    }
    if (std::find(roots.begin(), roots.end(), pitch) == roots.end()) {
        roots.push_back(pitch);
    }
}

/// Dynamic-programming voicing pass. Minimising squared movement favours an
/// even register instead of one chord leaping while its neighbours sit still.
void assign_voicings(std::vector<ChordEvent> &events) {
    if (events.empty()) {
        return;
    }

    std::vector<std::vector<music::Voicing>> options;
    options.reserve(events.size());
    for (const auto &step : events) {
        auto list = music::voicing_candidates(step.chord, 48, 84, 24);
        if (list.empty()) {
            // Fall back to the shared close-position helper for exotic shapes.
            const auto fallback = music::chord_to_notes(step.chord, 48);
            if (fallback.has_value()) {
                list.push_back(*fallback);
            }
        }
        if (list.empty()) {
            return;
        }
        options.push_back(std::move(list));
    }

    constexpr auto unreachable = std::numeric_limits<long long>::max();
    const auto count = events.size();
    std::vector<std::vector<long long>> cost(count);
    std::vector<std::vector<std::size_t>> back(count);

    cost[0].assign(options[0].size(), 0);
    back[0].assign(options[0].size(), 0);

    for (std::size_t index = 1; index < count; ++index) {
        cost[index].assign(options[index].size(), unreachable);
        back[index].assign(options[index].size(), 0);

        for (std::size_t current = 0; current < options[index].size(); ++current) {
            for (std::size_t previous = 0; previous < options[index - 1].size(); ++previous) {
                if (cost[index - 1][previous] == unreachable) {
                    continue;
                }
                const auto distance = music::voice_leading_distance(options[index - 1][previous],
                                                                    options[index][current]);
                const auto candidate =
                    cost[index - 1][previous] + static_cast<long long>(distance) * distance;
                if (candidate < cost[index][current]) {
                    cost[index][current] = candidate;
                    back[index][current] = previous;
                }
            }
        }
    }

    std::size_t best = 0;
    for (std::size_t candidate = 1; candidate < options[count - 1].size(); ++candidate) {
        if (cost[count - 1][candidate] < cost[count - 1][best]) {
            best = candidate;
        }
    }
    if (cost[count - 1][best] == unreachable) {
        return;
    }

    std::vector<std::size_t> choice(count, 0);
    choice[count - 1] = best;
    for (std::size_t index = count - 1; index > 0; --index) {
        choice[index - 1] = back[index][choice[index]];
    }
    for (std::size_t index = 0; index < count; ++index) {
        events[index].voicing = options[index][choice[index]];
    }
}

} // namespace

auto compose_jazz(const GenerateRequest &request, int bars) -> JazzArrangement {
    const auto total_bars = std::max(1, bars);
    const auto cell = build_cell(request.key, static_cast<std::size_t>(request.seed % 8U));

    std::vector<ChordEvent> events;
    int assigned = 0;
    while (assigned < total_bars && !cell.empty()) {
        for (const auto &step : cell) {
            if (assigned >= total_bars) {
                break;
            }
            const auto bars_used = std::min(step.bars, total_bars - assigned);
            events.push_back(ChordEvent{step.chord, bars_used, std::nullopt});
            assigned += bars_used;
        }
    }

    if (events.empty()) {
        events.push_back(event(Chord{request.key.tonic(), tonic_quality(request.key)}, total_bars));
    }

    std::vector<PitchClass> chromatic_roots;
    for (std::size_t index = 0; index < events.size(); ++index) {
        const auto quality = colourise(events[index].chord.quality(), request.seed, index);
        events[index].chord = with_quality(events[index].chord, quality);

        add_chromatic_root(chromatic_roots, request.key, events[index].chord.root());
        if (events[index].chord.has_slash_bass()) {
            add_chromatic_root(chromatic_roots, request.key, *events[index].chord.slash_bass());
        }
    }

    assign_voicings(events);

    // The authored harmony is legal once its chromatic roots are whitelisted,
    // but jazz colour tones can still produce wide voice leading. Let the
    // deterministic harness re-voice anything above the universal limit; this
    // is the same safety net the Generator runs after sampling.
    auto progression = music::Progression{request.key, std::move(events)};
    harness::Context context;
    context.max_bars = total_bars;
    context.allowed_chromatic_roots = std::span<const music::PitchClass>{chromatic_roots};
    auto repaired = harness::Harness::universal(context).repair(progression);
    if (repaired.has_value()) {
        progression = std::move(*repaired);
    }

    return JazzArrangement{std::move(progression), std::move(chromatic_roots)};
}

} // namespace selfsynth::generator
