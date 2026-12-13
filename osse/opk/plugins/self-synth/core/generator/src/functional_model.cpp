#include "selfsynth/generator/functional_model.hpp"

#include "selfsynth/music/chord.hpp"
#include "selfsynth/music/theory.hpp"

#include <array>
#include <cstddef>
#include <optional>

namespace selfsynth::generator {
namespace {

using music::ChordQuality;
using music::Mode;

// Rows: previous scale degree (1-7). Columns: next scale degree (1-7).
// Common-practice major-mode root motion.
constexpr std::array<std::array<float, 7>, 7> major_transitions{{
    {0.5F, 1.5F, 0.5F, 2.5F, 2.5F, 2.0F, 0.5F}, // I
    {1.0F, 0.0F, 0.0F, 1.0F, 3.2F, 0.0F, 2.0F}, // ii
    {0.5F, 1.0F, 0.0F, 2.0F, 0.0F, 2.8F, 0.0F}, // iii
    {2.0F, 1.2F, 0.0F, 0.0F, 2.8F, 1.5F, 0.5F}, // IV
    {3.2F, 0.0F, 0.0F, 0.0F, 0.0F, 2.5F, 0.0F}, // V
    {0.5F, 2.5F, 0.0F, 2.2F, 1.5F, 0.0F, 0.0F}, // vi
    {2.8F, 0.0F, 1.5F, 0.0F, 0.5F, 1.0F, 0.0F}, // vii°
}};

// Minor-mode (Aeolian / Harmonic / Melodic) tendencies: i-VI-III-VII, i-iv-V-i.
constexpr std::array<std::array<float, 7>, 7> minor_transitions{{
    {0.5F, 1.0F, 2.2F, 2.5F, 2.2F, 2.8F, 2.2F}, // i
    {1.0F, 0.0F, 0.5F, 1.0F, 3.0F, 0.5F, 1.5F}, // ii°
    {1.2F, 0.5F, 0.0F, 2.0F, 0.5F, 2.8F, 1.5F}, // III
    {2.0F, 1.0F, 1.0F, 0.0F, 2.8F, 1.5F, 2.2F}, // iv
    {3.2F, 0.0F, 0.5F, 0.5F, 0.0F, 2.4F, 0.0F}, // v/V
    {1.2F, 1.5F, 2.2F, 2.2F, 2.0F, 0.0F, 2.4F}, // VI
    {2.4F, 0.0F, 2.8F, 1.0F, 1.0F, 1.8F, 0.0F}, // VII
}};

// Dorian vamp tendencies: i-IV-VII-i, i-ii-IV.
constexpr std::array<std::array<float, 7>, 7> dorian_transitions{{
    {0.5F, 1.8F, 1.5F, 3.0F, 1.5F, 0.5F, 2.4F},
    {1.5F, 0.0F, 1.0F, 2.2F, 2.2F, 0.0F, 1.5F},
    {1.5F, 1.0F, 0.0F, 2.4F, 0.5F, 1.0F, 1.5F},
    {2.8F, 1.5F, 0.5F, 0.0F, 2.0F, 0.5F, 2.4F},
    {2.6F, 0.5F, 0.5F, 1.2F, 0.0F, 0.5F, 1.5F},
    {1.0F, 1.0F, 1.0F, 1.5F, 1.0F, 0.0F, 1.0F},
    {2.6F, 0.5F, 1.5F, 2.4F, 1.0F, 0.5F, 0.0F},
}};

// Mixolydian rock/funk tendencies: I-bVII-IV-I.
constexpr std::array<std::array<float, 7>, 7> mixolydian_transitions{{
    {0.5F, 1.2F, 0.5F, 2.8F, 2.0F, 1.5F, 3.0F},
    {1.0F, 0.0F, 0.5F, 1.5F, 2.6F, 0.5F, 1.5F},
    {0.5F, 1.0F, 0.0F, 2.0F, 0.5F, 2.0F, 1.0F},
    {2.8F, 1.0F, 0.5F, 0.0F, 2.2F, 1.2F, 2.4F},
    {2.8F, 0.5F, 0.5F, 1.5F, 0.0F, 1.5F, 1.2F},
    {1.0F, 2.0F, 0.5F, 2.2F, 1.5F, 0.0F, 1.5F},
    {2.8F, 0.5F, 0.5F, 2.8F, 1.0F, 1.0F, 0.0F},
}};

[[nodiscard]] auto transitions_for(Mode mode) noexcept
    -> const std::array<std::array<float, 7>, 7> & {
    switch (mode) {
    case Mode::major:
        return major_transitions;
    case Mode::dorian:
        return dorian_transitions;
    case Mode::mixolydian:
        return mixolydian_transitions;
    case Mode::naturalMinor:
    case Mode::harmonicMinor:
    case Mode::melodicMinor:
        return minor_transitions;
    }
    return major_transitions;
}

constexpr std::array<float, 7> opening_weights{2.2F, 0.5F, -1.0F, 0.8F, 1.0F, 1.2F, -1.0F};
constexpr std::array<float, 7> cadence_weights{3.2F, 0.0F, 0.0F, 0.4F, 1.0F, 0.6F, 0.0F};

constexpr float chromatic_logit = -10.0F;
constexpr float end_logit = -12.0F;

[[nodiscard]] auto quality_weight(ChordQuality quality, ChordQuality triad,
                                  ChordQuality seventh) noexcept -> float {
    if (quality == seventh) {
        return 2.5F;
    }
    if (quality == triad) {
        return 2.0F;
    }

    const auto intervals = music::chord_intervals(quality);
    const auto triad_intervals = music::chord_intervals(triad);
    const auto quality_third = intervals.size() > 1U ? intervals[1] : 0;
    const auto triad_third = triad_intervals.size() > 1U ? triad_intervals[1] : 0;
    return quality_third == triad_third ? 0.5F : -2.0F;
}

} // namespace

auto FunctionalHarmonyModel::id() const noexcept -> std::string_view {
    return "functional-harmony-v1";
}

auto FunctionalHarmonyModel::vocabulary_size() const noexcept -> std::size_t {
    return token_count;
}

void FunctionalHarmonyModel::logits(const ModelInput &input, std::span<float> out) const {
    if (out.size() != token_count) {
        return;
    }

    out[end_token] = end_logit;

    const auto previous_degree = [&input]() noexcept -> int {
        if (input.history.empty()) {
            return 0;
        }
        const auto previous = input.history.back();
        if (previous >= chord_token_count) {
            return 0;
        }
        return input.key.degree_of(token_root(previous));
    }();

    const auto previous_root = [&input]() noexcept -> std::optional<music::PitchClass> {
        if (input.history.empty() || input.history.back() >= chord_token_count) {
            return std::nullopt;
        }
        return token_root(input.history.back());
    }();

    const auto &transitions = transitions_for(input.key.mode());

    for (std::size_t token = 0; token < chord_token_count; ++token) {
        const auto id = static_cast<TokenId>(token);
        const auto root = token_root(id);
        if (!input.key.contains(root)) {
            out[token] = chromatic_logit;
            continue;
        }

        const auto degree = input.key.degree_of(root);
        if (degree < 1) {
            out[token] = chromatic_logit;
            continue;
        }

        const auto triad = music::degree_triad(input.key, degree);
        const auto seventh = music::degree_seventh(input.key, degree);
        const auto column = static_cast<std::size_t>(degree - 1);

        auto score = quality_weight(token_quality(id), triad, seventh);
        if (!music::chord_is_diatonic(input.key, music::Chord{root, token_quality(id)})) {
            score -= 9.0F;
        }
        if (previous_degree == 0) {
            score += opening_weights[column];
        } else {
            score += transitions[static_cast<std::size_t>(previous_degree - 1)][column];
        }
        if (previous_root.has_value() && *previous_root == root) {
            score -= 1.2F;
        }
        if (input.bars_remaining == 2) {
            score += (degree == 5 || degree == 7) ? 2.4F : (degree == 2 || degree == 4 ? 0.8F : 0.0F);
        }
        if (input.cadence) {
            score += cadence_weights[column];
        }
        out[token] = score;
    }
}

} // namespace selfsynth::generator
