#include "selfsynth/generator/eighty.hpp"

#include "selfsynth/common/rng.hpp"
#include "selfsynth/music/theory.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace selfsynth::generator {
namespace {

using music::ChordQuality;
using music::Mode;

struct Step {
    int degree{1};
    ChordQuality quality{ChordQuality::major7};
    int bars{2};
};

struct Template {
    std::array<Step, 8> steps{};
    int count{0};
};

// Major-key 80s vocabulary. Roots are scale degrees; every quality below is
// diatonic to the major scale, so the harness never has to repair the harmony.
constexpr std::array<Template, 8> major_templates{{
    Template{{{Step{1, ChordQuality::major7, 2}, Step{6, ChordQuality::minor7, 2},
               Step{2, ChordQuality::minor7, 2}, Step{5, ChordQuality::dominant7, 2}}},
             4},
    Template{{{Step{4, ChordQuality::major7, 2}, Step{3, ChordQuality::minor7, 2},
               Step{2, ChordQuality::minor7, 2}, Step{5, ChordQuality::dominant7, 2}}},
             4},
    Template{{{Step{6, ChordQuality::minor7, 2}, Step{4, ChordQuality::major7, 2},
               Step{1, ChordQuality::major7, 2}, Step{5, ChordQuality::dominant7, 2}}},
             4},
    Template{{{Step{1, ChordQuality::major7, 2}, Step{5, ChordQuality::dominant7, 2},
               Step{6, ChordQuality::minor7, 2}, Step{4, ChordQuality::major7, 2}}},
             4},
    Template{{{Step{4, ChordQuality::major7, 2}, Step{5, ChordQuality::dominant7, 2},
               Step{3, ChordQuality::minor7, 2}, Step{6, ChordQuality::minor7, 2}}},
             4},
    Template{{{Step{1, ChordQuality::major7, 2}, Step{4, ChordQuality::major7, 2},
               Step{2, ChordQuality::minor7, 1}, Step{5, ChordQuality::dominant7, 1},
               Step{1, ChordQuality::major7, 2}}},
             5},
    // One-chord-per-bar rotations: the 80s default. The phrase is repeated by
    // the composer instead of being stretched across the whole session.
    Template{{{Step{1, ChordQuality::major7, 1}, Step{6, ChordQuality::minor7, 1},
               Step{4, ChordQuality::major7, 1}, Step{5, ChordQuality::dominant7, 1},
               Step{1, ChordQuality::major7, 1}, Step{6, ChordQuality::minor7, 1},
               Step{2, ChordQuality::minor7, 1}, Step{5, ChordQuality::dominant7, 1}}},
             8},
    Template{{{Step{6, ChordQuality::minor7, 1}, Step{4, ChordQuality::major7, 1},
               Step{1, ChordQuality::major7, 1}, Step{5, ChordQuality::dominant7, 1},
               Step{6, ChordQuality::minor7, 1}, Step{4, ChordQuality::major7, 1},
               Step{2, ChordQuality::minor7, 1}, Step{5, ChordQuality::dominant7, 1}}},
             8},
}};

// Natural-minor vocabulary. i7, VI maj7, III maj7 and VII7 are the harmonic
// world of 80s minor pop; no leading-tone borrowing, so it stays in key.
constexpr std::array<Template, 7> minor_templates{{
    Template{{{Step{1, ChordQuality::minor7, 2}, Step{6, ChordQuality::major7, 2},
               Step{3, ChordQuality::major7, 2}, Step{7, ChordQuality::dominant7, 2}}},
             4},
    Template{{{Step{1, ChordQuality::minor7, 2}, Step{4, ChordQuality::minor7, 2},
               Step{7, ChordQuality::dominant7, 2}, Step{3, ChordQuality::major7, 2}}},
             4},
    Template{{{Step{1, ChordQuality::minor7, 2}, Step{7, ChordQuality::dominant7, 2},
               Step{6, ChordQuality::major7, 2}, Step{7, ChordQuality::dominant7, 2}}},
             4},
    Template{{{Step{1, ChordQuality::minor7, 2}, Step{6, ChordQuality::major7, 2},
               Step{4, ChordQuality::minor7, 2}, Step{5, ChordQuality::dominant7, 2}}},
             4},
    Template{{{Step{1, ChordQuality::minor7, 1}, Step{6, ChordQuality::major7, 1},
               Step{3, ChordQuality::major7, 2}, Step{7, ChordQuality::dominant7, 2},
               Step{1, ChordQuality::minor7, 2}}},
             5},
    // i-VI-III-VII with a harmonic-minor V7 at the turn. This is the
    // "one chord per bar" synth-pop loop; the V7 supplies the leading tone.
    Template{{{Step{1, ChordQuality::minor7, 1}, Step{6, ChordQuality::major7, 1},
               Step{3, ChordQuality::major7, 1}, Step{7, ChordQuality::dominant7, 1},
               Step{1, ChordQuality::minor7, 1}, Step{6, ChordQuality::major7, 1},
               Step{4, ChordQuality::minor7, 1}, Step{5, ChordQuality::dominant7, 1}}},
             8},
    Template{{{Step{1, ChordQuality::minor7, 1}, Step{7, ChordQuality::dominant7, 1},
               Step{6, ChordQuality::major7, 1}, Step{7, ChordQuality::dominant7, 1},
               Step{1, ChordQuality::minor7, 1}, Step{6, ChordQuality::major7, 1},
               Step{3, ChordQuality::major7, 1}, Step{5, ChordQuality::dominant7, 1}}},
             8},
}};

/// Salt keeps the template draw independent of the chord-colour draw, so a
/// change in one does not silently reshuffle the other.
constexpr std::uint64_t selection_salt = 0x80E1C0DE5EED1234ULL;
constexpr std::uint64_t colour_salt = 0x0C0100A55EED5678ULL;

[[nodiscard]] auto is_minor(const music::Key &key) noexcept -> bool {
    return key.mode() != Mode::major && key.mode() != Mode::mixolydian;
}

[[nodiscard]] auto degree_root(const music::Key &key, int degree) -> music::PitchClass {
    const auto scale = music::scale_intervals(key.mode());
    if (scale.empty() || degree < 1) {
        return key.tonic();
    }
    const auto index = static_cast<std::size_t>(degree - 1) % scale.size();
    return music::transpose_pitch_class(key.tonic(), scale[index]);
}

[[nodiscard]] auto template_bars(const Template &shape) noexcept -> int {
    int bars = 0;
    for (int index = 0; index < shape.count; ++index) {
        bars += shape.steps[static_cast<std::size_t>(index)].bars;
    }
    return bars;
}

/// Smallest circular distance between two pitch classes, in semitones (0-6).
[[nodiscard]] auto root_interval(music::PitchClass from, music::PitchClass to) noexcept -> int {
    const auto difference = std::abs(static_cast<int>(from) - static_cast<int>(to));
    return std::min(difference, 12 - difference);
}

/// Mean root movement of one loop of the template, normalised to 0-1.
[[nodiscard]] auto template_motion(const music::Key &key,
                                   const Template &shape) noexcept -> double {
    if (shape.count < 2) {
        return 0.0;
    }
    auto total = 0.0;
    for (int index = 0; index < shape.count; ++index) {
        const auto current = degree_root(key, shape.steps[static_cast<std::size_t>(index)].degree);
        const auto next = degree_root(
            key, shape.steps[static_cast<std::size_t>((index + 1) % shape.count)].degree);
        total += static_cast<double>(root_interval(current, next));
    }
    return total / static_cast<double>(shape.count) / 6.0;
}

/// Maps a raw value onto 0-1 across the candidate range. A degenerate range
/// (every template identical) sits in the middle, where taste is indifferent.
[[nodiscard]] auto span(double value, double low, double high) noexcept -> double {
    if (!(high > low)) {
        return 0.5;
    }
    return (value - low) / (high - low);
}

/// Chooses the phrase template that best matches the learned density and root
/// motion, with a seeded jitter so equal fits still vary between sessions.
/// Deterministic for a given seed and taste.
template <std::size_t N>
[[nodiscard]] auto select_template(const std::array<Template, N> &templates, const music::Key &key,
                                   const taste::TasteBias &taste,
                                   std::uint64_t seed) -> const Template & {
    std::array<double, N> density{};
    std::array<double, N> motion{};

    auto density_low = std::numeric_limits<double>::max();
    auto density_high = std::numeric_limits<double>::lowest();
    auto motion_low = std::numeric_limits<double>::max();
    auto motion_high = std::numeric_limits<double>::lowest();

    for (std::size_t index = 0; index < N; ++index) {
        const auto &shape = templates[index];
        const auto bars = template_bars(shape);
        density[index] =
            bars > 0 ? static_cast<double>(shape.count) / static_cast<double>(bars) : 0.0;
        motion[index] = template_motion(key, shape);

        density_low = std::min(density_low, density[index]);
        density_high = std::max(density_high, density[index]);
        motion_low = std::min(motion_low, motion[index]);
        motion_high = std::max(motion_high, motion[index]);
    }

    const auto density_target = std::clamp(taste.chord_density, 0.0, 1.0);
    const auto motion_target = std::clamp(taste.root_motion, 0.0, 1.0);

    common::Rng jitter{seed ^ selection_salt};
    auto best_fit = -std::numeric_limits<double>::infinity();
    std::size_t best = 0;
    for (std::size_t index = 0; index < N; ++index) {
        const auto density_error = span(density[index], density_low, density_high) - density_target;
        const auto motion_error = span(motion[index], motion_low, motion_high) - motion_target;
        // Jitter is narrower than any real taste difference, so a strong bias
        // still wins while neutral taste keeps the template rotation varied.
        const auto fit = -(density_error * density_error + motion_error * motion_error) +
                         0.30 * (jitter.unit() * 2.0 - 1.0);
        if (fit > best_fit) {
            best_fit = fit;
            best = index;
        }
    }

    return templates[best];
}

/// One step richer, still diatonic.
[[nodiscard]] auto upgrade(ChordQuality quality) noexcept -> ChordQuality {
    switch (quality) {
    case ChordQuality::major7:
        return ChordQuality::major9;
    case ChordQuality::minor7:
        return ChordQuality::minor9;
    case ChordQuality::dominant7:
        return ChordQuality::dominant9;
    default:
        return quality;
    }
}

/// One step plainer, still diatonic. Always produces triads so note counts stay
/// uniform across the phrase.
[[nodiscard]] auto simplify(ChordQuality quality) noexcept -> ChordQuality {
    switch (quality) {
    case ChordQuality::major7:
    case ChordQuality::dominant7:
        return ChordQuality::major;
    case ChordQuality::minor7:
        return ChordQuality::minor;
    default:
        return quality;
    }
}

/// How much colour the whole phrase carries. The decision is per progression,
/// not per chord: a phrase is either lush (sevenths extended) or lean
/// (sevenths reduced). Besides sounding intentional, this keeps every chord in
/// a phrase at the same note count — a phrase mixing five-note ninths with
/// four-note sevenths is unrepairable under the harness's voice-leading rule
/// (its distance is a sum across voices), which used to send the authored
/// composer down the generic fallback path on those seeds.
enum class ColourMode { plain, stock, rich };

/// Learned harmonic colour as one phrase-level switch. High values make rich
/// phrases likelier, low values make plain ones likelier, and the middle keeps
/// the stock seventh vocabulary. Deterministic from the seed and taste.
[[nodiscard]] auto phrase_colour_mode(const taste::TasteBias &taste,
                                      std::uint64_t seed) noexcept -> ColourMode {
    const auto richness = std::clamp(taste.harmonic_colour, 0.0, 1.0);

    common::Rng draw{seed ^ colour_salt};
    const auto value = draw.unit();

    // At full colour 60% of phrases are extended; at none 60% are reduced.
    constexpr double reach = 0.6;
    if (value < reach * richness) {
        return ColourMode::rich;
    }
    if (value > 1.0 - reach * (1.0 - richness)) {
        return ColourMode::plain;
    }
    return ColourMode::stock;
}

[[nodiscard]] auto colourise(ChordQuality quality, ColourMode mode) noexcept -> ChordQuality {
    if (mode == ColourMode::rich) {
        return upgrade(quality);
    }
    if (mode == ColourMode::plain) {
        return simplify(quality);
    }
    return quality;
}

} // namespace

auto compose_eighty(const GenerateRequest &request, int bars) -> music::Progression {
    const auto taste = taste::sanitise(request.taste);
    const auto colour_mode = phrase_colour_mode(taste, request.seed);

    const Template *chosen = nullptr;
    if (is_minor(request.key)) {
        chosen = &select_template(minor_templates, request.key, taste, request.seed);
    } else {
        chosen = &select_template(major_templates, request.key, taste, request.seed);
    }

    const auto total_bars = std::max(1, bars);
    const auto template_bars_total = template_bars(*chosen);
    const auto template_bar_count = template_bars_total > 0 ? template_bars_total : total_bars;

    std::vector<music::ChordEvent> events;
    events.reserve(
        static_cast<std::size_t>(chosen->count) *
        static_cast<std::size_t>((total_bars + template_bar_count - 1) / template_bar_count));
    std::optional<music::Voicing> previous_voicing;
    int assigned = 0;
    const auto cycles = (total_bars + template_bar_count - 1) / template_bar_count;
    for (int cycle = 0; cycle < cycles && assigned < total_bars; ++cycle) {
        for (int index = 0; index < chosen->count && assigned < total_bars; ++index) {
            const auto &step = chosen->steps[static_cast<std::size_t>(index)];
            const auto duration = std::min(step.bars, total_bars - assigned);
            if (duration <= 0) {
                break;
            }

            const auto chord =
                music::Chord{degree_root(request.key, step.degree),
                             colourise(step.quality, colour_mode)};
            auto voicing = music::voice_chord(
                chord, 48, 84, previous_voicing.has_value() ? &*previous_voicing : nullptr);
            if (!voicing.has_value()) {
                voicing = music::chord_to_notes(chord, 48);
            }
            if (voicing.has_value()) {
                previous_voicing = *voicing;
            }
            events.push_back(music::ChordEvent{chord, duration, voicing});
            assigned += duration;
        }
    }

    if (events.empty()) {
        const auto fallback_quality =
            is_minor(request.key) ? ChordQuality::minor7 : ChordQuality::major7;
        const auto chord = music::Chord{request.key.tonic(), fallback_quality};
        events.push_back(music::ChordEvent{chord, total_bars, music::chord_to_notes(chord, 48)});
    }

    return music::Progression{request.key, std::move(events)};
}

} // namespace selfsynth::generator
