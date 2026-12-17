#pragma once

#include "selfsynth/generator/generator.hpp"

namespace selfsynth::generator {

/// Curated 80s functional-harmony composer. Unlike the stock transition model,
/// this follows authored phrase templates (ii-V-I, vi-IV-I-V, IV-iii-ii-V,
/// minor i-VI-III-VII) with idiomatic sevenths and ninths, then voices every
/// chord for the engine. It is deterministic from the request seed, key and
/// taste: `chord_density` and `root_motion` select the phrase shape, and
/// `harmonic_colour` chooses how far each chord is extended or stripped back.
/// This is why feedback on the five buttons actually changes what it plays.
///
/// Used by the plugin's default session so the first sound out of the box is
/// musical rather than a random diatonic walk. The stock model remains the
/// fallback and the test oracle.
[[nodiscard]] auto compose_eighty(const GenerateRequest &request, int bars) -> music::Progression;

} // namespace selfsynth::generator
