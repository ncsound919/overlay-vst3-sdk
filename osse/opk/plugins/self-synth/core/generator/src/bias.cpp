#include "selfsynth/generator/bias.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::generator {
namespace {

/// 0 = bare triad, 0.5 = sixth/add9 colour, 1 = seventh chord, 1.5 = extended.
[[nodiscard]] auto colour_rank(music::ChordQuality quality) noexcept -> double {
    switch (quality) {
    case music::ChordQuality::major:
    case music::ChordQuality::minor:
    case music::ChordQuality::diminished:
    case music::ChordQuality::augmented:
    case music::ChordQuality::sus2:
    case music::ChordQuality::sus4:
        return 0.0;
    case music::ChordQuality::major6:
    case music::ChordQuality::minor6:
    case music::ChordQuality::add9:
        return 0.5;
    case music::ChordQuality::major7:
    case music::ChordQuality::minor7:
    case music::ChordQuality::dominant7:
    case music::ChordQuality::minorMajor7:
    case music::ChordQuality::halfDiminished7:
    case music::ChordQuality::diminished7:
        return 1.0;
    case music::ChordQuality::major9:
    case music::ChordQuality::minor9:
    case music::ChordQuality::dominant9:
    case music::ChordQuality::minor11:
    case music::ChordQuality::dominant11:
    case music::ChordQuality::major13:
    case music::ChordQuality::dominant7b9:
    case music::ChordQuality::dominant7sharp9:
    case music::ChordQuality::dominant7sharp11:
    case music::ChordQuality::dominant7sharp5:
    case music::ChordQuality::major7sharp11:
    case music::ChordQuality::minorMajor9:
    case music::ChordQuality::dominant13:
        return 1.5;
    case music::ChordQuality::dominant7sus4:
        // Suspended seventh: seventh-chord colour, no extension.
        return 1.0;
    }
    return 0.0;
}

/// 1 = semitone/stepwise motion, 0 = tritone.
[[nodiscard]] auto stepwise_weight(music::PitchClass from,
                                   music::PitchClass to) noexcept -> double {
    const auto difference = std::abs(static_cast<int>(from) - static_cast<int>(to));
    const auto smallest = std::min(difference, 12 - difference);
    return (6.0 - static_cast<double>(smallest)) / 6.0;
}

} // namespace

void apply_taste_bias(std::span<float> logits, const ModelInput &input,
                      const taste::TasteBias &taste) noexcept {
    if (logits.size() != token_count) {
        return;
    }

    // Strong enough to be measurable against the diatonic filter: feedback
    // must change what the next progression sounds like, not just a weight.
    const auto harmonic_weight = (std::clamp(taste.harmonic_colour, 0.0, 1.0) - 0.5) * 20.0;
    const auto motion_weight = (0.5 - std::clamp(taste.root_motion, 0.0, 1.0)) * 14.0;

    const auto has_previous = !input.history.empty() && input.history.back() < chord_token_count;
    const auto previous_root =
        has_previous ? token_root(input.history.back()) : music::PitchClass::c;

    for (std::size_t token = 0; token < chord_token_count; ++token) {
        const auto id = static_cast<TokenId>(token);
        const auto colour = colour_rank(token_quality(id));

        auto offset = (colour - 1.0) * harmonic_weight;
        if (has_previous) {
            const auto stepwise = stepwise_weight(previous_root, token_root(id));
            offset += (stepwise - 0.5) * motion_weight;
        }
        logits[token] = static_cast<float>(static_cast<double>(logits[token]) + offset);
    }
}

} // namespace selfsynth::generator
