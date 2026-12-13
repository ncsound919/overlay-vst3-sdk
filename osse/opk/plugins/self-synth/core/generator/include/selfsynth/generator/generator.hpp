#pragma once

#include "selfsynth/generator/model.hpp"
#include "selfsynth/generator/preset.hpp"
#include "selfsynth/harness/harness.hpp"
#include "selfsynth/taste/taste.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace selfsynth::generator {

struct GenerateRequest {
    /// Every random choice in the result derives from this value.
    std::uint64_t seed{0};
    music::Key key{music::PitchClass::c, music::Mode::major};
    taste::TasteBias taste{};
    /// Conditioning only (pinned/previous progressions); never emitted.
    std::vector<TokenId> history{};
    /// 0 uses the generator preset's bar count.
    int bars{0};
};

struct GenerationStats {
    /// Model attempts, including the fallback and the last-resort pass.
    int attempts{0};
    bool used_fallback{false};
    /// True when a harness-validated progression was produced. With
    /// `Harness::universal()` this is always true; a hostile custom ruleset can
    /// still fail, and callers must not send such a result to the engine.
    bool harness_validated{false};
    /// Violations the harness repaired on the accepted candidate.
    int repaired_violations{0};
};

struct GenerationResult {
    music::Progression progression;
    GenerationStats stats;
};

/// Drives a model through constrained decoding, then hands the proposal to the
/// harness. Bounded retries use derived seeds; if every attempt fails, a
/// deterministic functional-harmony fallback runs so a session never stalls.
class Generator {
  public:
    Generator(const IModel &model, harness::Harness harness, Preset preset = {},
              bool eighty_style = false);

    [[nodiscard]] auto generate(const GenerateRequest &request) const -> GenerationResult;

    [[nodiscard]] auto model_id() const -> std::string_view { return model_.id(); }
    [[nodiscard]] auto preset() const noexcept -> const Preset & { return preset_; }

  private:
    [[nodiscard]] auto attempt(const IModel &model, const GenerateRequest &request, int bars,
                               std::uint64_t seed,
                               bool greedy) const -> std::optional<music::Progression>;

    const IModel &model_;
    harness::Harness harness_;
    Preset preset_;
    bool eighty_style_{false};
};

} // namespace selfsynth::generator
