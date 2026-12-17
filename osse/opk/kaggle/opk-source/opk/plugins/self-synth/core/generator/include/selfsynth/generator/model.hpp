#pragma once

#include "selfsynth/generator/vocabulary.hpp"
#include "selfsynth/music/key.hpp"

#include <cstddef>
#include <span>
#include <string_view>

namespace selfsynth::generator {

/// Everything a backend may condition on. Backends receive token history only —
/// never audio, session state or user data — which keeps inference pure and
/// reproducible from the seed.
struct ModelInput {
    music::Key key{music::PitchClass::c, music::Mode::major};
    /// Conditioning tokens, oldest first: prior progressions plus the chords
    /// already chosen for this one.
    std::span<const TokenId> history{};
    int bars_remaining{1};
    int chord_index{0};
    /// True for the final chord of the progression.
    bool cadence{false};
};

/// A symbolic chord model. `logits()` must be pure and deterministic: the same
/// `ModelInput` always produces the same scores, and no state is mutated. This
/// is what makes "same seed + preset = identical progression" provable rather
/// than hoped for.
class IModel {
  public:
    virtual ~IModel() = default;

    [[nodiscard]] virtual auto id() const noexcept -> std::string_view = 0;

    /// Must equal `generator::token_count`; the generator refuses models whose
    /// vocabulary does not match the platform's chord alphabet.
    [[nodiscard]] virtual auto vocabulary_size() const noexcept -> std::size_t = 0;

    /// Writes exactly `vocabulary_size()` scores, indexed by `TokenId`. Higher
    /// is more likely. Backends must fill every slot.
    virtual void logits(const ModelInput &input, std::span<float> out) const = 0;
};

} // namespace selfsynth::generator
