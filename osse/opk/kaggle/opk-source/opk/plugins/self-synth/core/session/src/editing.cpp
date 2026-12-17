#include "selfsynth/session/editing.hpp"

#include "selfsynth/generator/vocabulary.hpp"
#include "selfsynth/music/theory.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace selfsynth::session {
namespace {

[[nodiscard]] auto history_before(const music::Progression &progression,
                                  std::size_t limit) -> std::vector<generator::TokenId> {
    std::vector<generator::TokenId> history;
    const auto events = progression.events();
    for (std::size_t index = 0; index < limit && index < events.size(); ++index) {
        const auto token = generator::chord_token_id(events[index].chord);
        if (token.has_value()) {
            history.push_back(*token);
        }
    }
    return history;
}

} // namespace

auto set_chord(const music::Progression &progression, std::size_t event_index,
               const music::Chord &chord,
               const harness::Harness &harness) -> std::optional<music::Progression> {
    if (event_index >= progression.events().size()) {
        return std::nullopt;
    }

    std::vector<music::ChordEvent> events{progression.events().begin(), progression.events().end()};
    events[event_index].chord = chord;
    events[event_index].voicing = music::chord_to_notes(chord, harness.context().lowest_midi);

    return harness.repair(music::Progression{progression.key(), std::move(events)});
}

auto regenerate_bar(const music::Progression &progression, std::size_t event_index,
                    const generator::Generator &generator, const harness::Harness &harness,
                    const RegenerateOptions &options,
                    std::span<const std::size_t> pinned) -> std::optional<music::Progression> {
    const auto events = progression.events();
    if (event_index >= events.size()) {
        return std::nullopt;
    }
    if (std::find(pinned.begin(), pinned.end(), event_index) != pinned.end()) {
        return std::nullopt;
    }

    generator::GenerateRequest request;
    request.seed = options.seed;
    request.key = progression.key();
    request.taste = options.taste;
    request.history = history_before(progression, event_index);
    request.bars = events[event_index].bars;

    const auto generated = generator.generate(request);
    if (!generated.stats.harness_validated || generated.progression.events().empty()) {
        return std::nullopt;
    }

    std::vector<music::ChordEvent> edited{events.begin(), events.end()};
    edited[event_index].chord = generated.progression.events().front().chord;
    edited[event_index].voicing = generated.progression.events().front().voicing;

    return harness.repair(music::Progression{progression.key(), std::move(edited)});
}

auto more_like_this(const music::Progression &progression, const generator::Generator &generator,
                    std::uint64_t seed,
                    const taste::TasteBias &taste) -> generator::GenerationResult {
    generator::GenerateRequest request;
    request.seed = seed;
    request.key = progression.key();
    request.taste = taste;
    request.history = history_before(progression, progression.events().size());
    request.bars = progression.bars();

    return generator.generate(request);
}

} // namespace selfsynth::session
