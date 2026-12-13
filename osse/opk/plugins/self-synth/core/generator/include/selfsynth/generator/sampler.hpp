#pragma once

#include "selfsynth/common/rng.hpp"
#include "selfsynth/generator/preset.hpp"
#include "selfsynth/generator/vocabulary.hpp"
#include "selfsynth/music/key.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace selfsynth::generator {

struct SamplingConfig {
    /// Divides logits before the softmax. Lower is more conservative.
    double temperature{0.7};
    /// Candidate tokens kept before drawing.
    std::uint32_t top_k{8};
};

using TokenMask = std::array<bool, token_count>;

/// Enables in-key roots whose quality is in the preset palette, plus the end
/// token. The mask is the hard constraint; taste bias only re-weights within it.
void allowed_tokens(const music::Key &key, const Preset &preset, TokenMask &mask) noexcept;

/// Masked, temperature-scaled, top-k sampling from an explicit seed. All draws
/// come from `common::Rng`, so output is reproducible across platforms.
class ConstrainedSampler {
  public:
    explicit ConstrainedSampler(std::uint64_t seed, SamplingConfig config = {});

    /// `nullopt` when no token is both allowed and finite — callers treat that
    /// as a failed attempt rather than inventing a chord.
    [[nodiscard]] auto sample(std::span<const float> logits,
                              const TokenMask &mask) noexcept -> std::optional<TokenId>;

    [[nodiscard]] auto config() const noexcept -> const SamplingConfig & { return config_; }
    void set_config(SamplingConfig config) noexcept { config_ = config; }

  private:
    common::Rng rng_;
    SamplingConfig config_;
};

} // namespace selfsynth::generator
