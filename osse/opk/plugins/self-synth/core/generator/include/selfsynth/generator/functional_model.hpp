#pragma once

#include "selfsynth/generator/model.hpp"

namespace selfsynth::generator {

/// Deterministic functional-harmony prior: scale-degree transition weights plus
/// diatonic quality preference, evaluated in any key and mode. It is the
/// platform's stock model (no weights to download) and the guaranteed fallback
/// when a learned backend is unavailable or its output cannot be repaired.
class FunctionalHarmonyModel final : public IModel {
  public:
    [[nodiscard]] auto id() const noexcept -> std::string_view override;
    [[nodiscard]] auto vocabulary_size() const noexcept -> std::size_t override;
    void logits(const ModelInput &input, std::span<float> out) const override;
};

} // namespace selfsynth::generator
