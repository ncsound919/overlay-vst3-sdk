#pragma once

#include "selfsynth/generator/model.hpp"
#include "selfsynth/taste/taste.hpp"

#include <span>

namespace selfsynth::generator {

/// Adds bounded, taste-derived offsets to model logits. This is sampling bias,
/// not learning: model weights are never touched, the effect is immediate, and
/// a fresh session reproduces stock behaviour exactly (PLATFORM.md §5).
void apply_taste_bias(std::span<float> logits, const ModelInput &input,
                      const taste::TasteBias &taste) noexcept;

} // namespace selfsynth::generator
