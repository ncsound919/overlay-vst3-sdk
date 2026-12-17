#include "selfsynth/harness/harness.hpp"

#include "selfsynth/music/theory.hpp"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <utility>

namespace selfsynth::harness {
namespace {

constexpr int semitones_per_octave = 12;
constexpr int max_octave_shift = 4;

[[nodiscard]] auto materialise(const music::ChordEvent &event,
                               const Context &context) -> std::optional<music::Voicing> {
    if (event.voicing.has_value()) {
        return event.voicing;
    }
    return music::chord_to_notes(event.chord, context.lowest_midi);
}

[[nodiscard]] auto fits_register(const music::Voicing &voicing,
                                 const Context &context) noexcept -> bool {
    return voicing.lowest().midi() >= context.lowest_midi &&
           voicing.highest().midi() <= context.highest_midi;
}

[[nodiscard]] auto nearest_in_key(const music::Key &key, music::PitchClass pitch_class)
    -> std::optional<music::PitchClass> {
    if (key.contains(pitch_class)) {
        return pitch_class;
    }
    for (int distance = 1; distance <= 6; ++distance) {
        const auto down = music::transpose_pitch_class(pitch_class, -distance);
        if (key.contains(down)) {
            return down;
        }
        const auto up = music::transpose_pitch_class(pitch_class, distance);
        if (key.contains(up)) {
            return up;
        }
    }
    return std::nullopt;
}

[[nodiscard]] auto root_allowed(const music::Key &key, const Context &context,
                                music::PitchClass pitch_class) noexcept -> bool {
    if (key.contains(pitch_class)) {
        return true;
    }
    return std::find(context.allowed_chromatic_roots.begin(), context.allowed_chromatic_roots.end(),
                     pitch_class) != context.allowed_chromatic_roots.end();
}

[[nodiscard]] auto total_bars(const std::vector<music::ChordEvent> &events) noexcept -> int {
    int total = 0;
    for (const auto &event : events) {
        total += event.bars;
    }
    return total;
}

class KeyRule final : public IRule {
  public:
    [[nodiscard]] auto id() const noexcept -> std::string_view override { return "key"; }

    void validate(const music::Progression &progression, const Context &context,
                  std::vector<Violation> &violations) const override {
        for (std::size_t index = 0; index < progression.events().size(); ++index) {
            const auto &event = progression.events()[index];
            if (!root_allowed(progression.key(), context, event.chord.root())) {
                violations.push_back(
                    Violation{ViolationCode::key_membership, index, "chord root outside key"});
            }
            if (event.chord.has_slash_bass() &&
                !root_allowed(progression.key(), context, *event.chord.slash_bass())) {
                violations.push_back(
                    Violation{ViolationCode::key_membership, index, "slash bass outside key"});
            }
        }
    }

    auto repair(music::Key &key, std::vector<music::ChordEvent> &events,
                const Context &context) const -> bool override {
        bool changed = false;
        for (auto &event : events) {
            auto root = event.chord.root();
            auto bass = event.chord.slash_bass();
            bool event_changed = false;

            if (!root_allowed(key, context, root)) {
                const auto repaired_root = nearest_in_key(key, root);
                if (!repaired_root.has_value()) {
                    return changed;
                }
                if (*repaired_root != root) {
                    root = *repaired_root;
                    event_changed = true;
                }
            }

            if (bass.has_value() && !root_allowed(key, context, *bass)) {
                const auto repaired_bass = nearest_in_key(key, *bass);
                if (!repaired_bass.has_value()) {
                    return changed;
                }
                if (*repaired_bass != *bass) {
                    bass = *repaired_bass;
                    event_changed = true;
                }
            }

            if (event_changed) {
                event.chord = bass.has_value() ? music::Chord{root, event.chord.quality(), *bass}
                                               : music::Chord{root, event.chord.quality()};
                event.voicing.reset();
                changed = true;
            }
        }
        return changed;
    }
};

class QualityRule final : public IRule {
  public:
    [[nodiscard]] auto id() const noexcept -> std::string_view override { return "quality"; }

    void validate(const music::Progression &progression, const Context &context,
                  std::vector<Violation> &violations) const override {
        if (context.allowed_qualities.empty()) {
            return;
        }
        for (std::size_t index = 0; index < progression.events().size(); ++index) {
            const auto quality = progression.events()[index].chord.quality();
            const auto allowed =
                std::find(context.allowed_qualities.begin(), context.allowed_qualities.end(),
                          quality) != context.allowed_qualities.end();
            if (!allowed) {
                violations.push_back(
                    Violation{ViolationCode::chord_quality, index, "chord quality not allowed"});
            }
        }
    }

    auto repair(music::Key & /*key*/, std::vector<music::ChordEvent> &events,
                const Context &context) const -> bool override {
        if (context.allowed_qualities.empty()) {
            return false;
        }
        bool changed = false;
        for (auto &event : events) {
            const auto current = event.chord.quality();
            const auto allowed = std::find(context.allowed_qualities.begin(),
                                           context.allowed_qualities.end(), current);
            if (allowed != context.allowed_qualities.end()) {
                continue;
            }

            auto best = context.allowed_qualities.front();
            auto best_distance = std::numeric_limits<int>::max();
            for (const auto candidate : context.allowed_qualities) {
                const auto distance =
                    std::abs(static_cast<int>(candidate) - static_cast<int>(current));
                if (distance < best_distance) {
                    best_distance = distance;
                    best = candidate;
                }
            }

            event.chord = event.chord.has_slash_bass()
                              ? music::Chord{event.chord.root(), best, *event.chord.slash_bass()}
                              : music::Chord{event.chord.root(), best};
            event.voicing.reset();
            changed = true;
        }
        return changed;
    }
};

class RegisterRule final : public IRule {
  public:
    [[nodiscard]] auto id() const noexcept -> std::string_view override { return "register"; }

    void validate(const music::Progression &progression, const Context &context,
                  std::vector<Violation> &violations) const override {
        for (std::size_t index = 0; index < progression.events().size(); ++index) {
            const auto voicing = materialise(progression.events()[index], context);
            if (!voicing.has_value()) {
                violations.push_back(
                    Violation{ViolationCode::register_range, index, "chord does not fit MIDI"});
                continue;
            }
            if (!fits_register(*voicing, context)) {
                violations.push_back(
                    Violation{ViolationCode::register_range, index, "voicing outside register"});
            }
            if (voicing->span() > context.highest_midi - context.lowest_midi) {
                violations.push_back(
                    Violation{ViolationCode::register_span, index, "voicing span too wide"});
            }
        }
    }

    auto repair(music::Key & /*key*/, std::vector<music::ChordEvent> &events,
                const Context &context) const -> bool override {
        bool changed = false;
        for (auto &event : events) {
            const auto current = materialise(event, context);
            if (!current.has_value()) {
                continue;
            }
            if (fits_register(*current, context)) {
                if (!event.voicing.has_value()) {
                    event.voicing = current;
                    changed = true;
                }
                continue;
            }

            std::optional<music::Voicing> best;
            for (int shift = 0; shift <= max_octave_shift; ++shift) {
                for (const auto direction : {-1, 1}) {
                    const auto octaves = shift * direction;
                    const auto candidate =
                        current->transposed(music::Interval{semitones_per_octave * octaves});
                    if (candidate.has_value() && fits_register(*candidate, context)) {
                        best = candidate;
                        break;
                    }
                }
                if (best.has_value()) {
                    break;
                }
            }
            if (!best.has_value()) {
                continue;
            }
            if (!event.voicing.has_value() || *event.voicing != *best) {
                event.voicing = best;
                changed = true;
            }
        }
        return changed;
    }
};

class VoiceLeadingRule final : public IRule {
  public:
    [[nodiscard]] auto id() const noexcept -> std::string_view override { return "voice-leading"; }

    void validate(const music::Progression &progression, const Context &context,
                  std::vector<Violation> &violations) const override {
        for (std::size_t index = 1; index < progression.events().size(); ++index) {
            const auto previous = materialise(progression.events()[index - 1], context);
            const auto current = materialise(progression.events()[index], context);
            if (!previous.has_value() || !current.has_value()) {
                continue;
            }
            const auto distance = music::voice_leading_distance(*previous, *current);
            if (distance > context.max_voice_leading_distance) {
                violations.push_back(
                    Violation{ViolationCode::voice_leading, index,
                              "voice-leading distance " + std::to_string(distance)});
            }
        }
    }

    auto repair(music::Key & /*key*/, std::vector<music::ChordEvent> &events,
                const Context &context) const -> bool override {
        bool changed = false;
        for (std::size_t index = 1; index < events.size(); ++index) {
            const auto previous = materialise(events[index - 1], context);
            const auto current = materialise(events[index], context);
            if (!previous.has_value() || !current.has_value()) {
                continue;
            }

            const auto distance = music::voice_leading_distance(*previous, *current);
            if (distance <= context.max_voice_leading_distance) {
                continue;
            }

            // Prefer an inversion that moves each voice the shortest distance.
            // Octave transposition alone preserves the chord shape and often
            // cannot repair an inner-bar regeneration; inversions can.
            auto best = current;
            auto best_distance = distance;
            const auto inverted = music::voice_chord(
                events[index].chord, context.lowest_midi, context.highest_midi, &*previous,
                std::max(1, context.highest_midi - context.lowest_midi));
            if (inverted.has_value()) {
                const auto inverted_distance = music::voice_leading_distance(*previous, *inverted);
                if (inverted_distance < best_distance) {
                    best = inverted;
                    best_distance = inverted_distance;
                }
            }

            for (int octaves = -max_octave_shift; octaves <= max_octave_shift; ++octaves) {
                const auto candidate =
                    current->transposed(music::Interval{semitones_per_octave * octaves});
                if (!candidate.has_value() || !fits_register(*candidate, context)) {
                    continue;
                }
                const auto candidate_distance =
                    music::voice_leading_distance(*previous, *candidate);
                if (candidate_distance < best_distance) {
                    best_distance = candidate_distance;
                    best = candidate;
                }
            }

            if (best_distance < distance) {
                events[index].voicing = best;
                changed = true;
            }
        }
        return changed;
    }
};

class LengthRule final : public IRule {
  public:
    [[nodiscard]] auto id() const noexcept -> std::string_view override { return "length"; }

    void validate(const music::Progression &progression, const Context &context,
                  std::vector<Violation> &violations) const override {
        if (progression.bars() > context.max_bars) {
            violations.push_back(
                Violation{ViolationCode::length, 0, "progression longer than max"});
        }
    }

    auto repair(music::Key & /*key*/, std::vector<music::ChordEvent> &events,
                const Context &context) const -> bool override {
        const auto maximum = std::max(1, context.max_bars);
        if (total_bars(events) <= maximum) {
            return false;
        }

        std::vector<music::ChordEvent> kept;
        int used = 0;
        for (auto event : events) {
            if (used >= maximum) {
                break;
            }
            const auto remaining = maximum - used;
            if (event.bars > remaining) {
                event.bars = remaining;
            }
            kept.push_back(std::move(event));
            used += event.bars;
        }

        if (kept.empty()) {
            return false;
        }
        events = std::move(kept);
        return true;
    }
};

} // namespace

Harness::Harness(Context context, std::vector<std::unique_ptr<IRule>> rules)
    : context_(context), rules_(std::move(rules)) {}

auto Harness::universal(Context context) -> Harness {
    std::vector<std::unique_ptr<IRule>> rules;
    rules.push_back(std::make_unique<KeyRule>());
    rules.push_back(std::make_unique<QualityRule>());
    rules.push_back(std::make_unique<RegisterRule>());
    rules.push_back(std::make_unique<VoiceLeadingRule>());
    rules.push_back(std::make_unique<LengthRule>());
    return Harness{context, std::move(rules)};
}

auto Harness::validate(const music::Progression &progression) const -> ValidationResult {
    ValidationResult result;
    for (const auto &rule : rules_) {
        rule->validate(progression, context_, result.violations);
    }
    return result;
}

auto Harness::repair(const music::Progression &progression) const
    -> std::optional<music::Progression> {
    auto key = progression.key();
    std::vector<music::ChordEvent> events(progression.events().begin(), progression.events().end());

    const auto iteration_bound = std::max<std::size_t>(8, (events.size() + 1) * rules_.size() * 4);

    for (std::size_t iteration = 0; iteration < iteration_bound; ++iteration) {
        const music::Progression working{key, events};
        if (validate(working).ok()) {
            return working;
        }

        bool changed = false;
        for (const auto &rule : rules_) {
            changed = rule->repair(key, events, context_) || changed;
        }
        if (!changed) {
            return std::nullopt;
        }
    }

    return std::nullopt;
}

} // namespace selfsynth::harness
