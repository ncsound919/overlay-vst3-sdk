#pragma once

#include "selfsynth/generator/generator.hpp"

#include <vector>

namespace selfsynth::generator {

/// Authored jazz harmony plus the chromatic roots it uses. Callers build a
/// harness context with `allowed_chromatic_roots = arrangement.chromatic_roots`
/// (keeping `Harness::universal` strict otherwise) so secondary dominants,
/// tritone substitutions and backdoor bVII chords survive validation.
struct JazzArrangement {
    music::Progression progression;
    std::vector<music::PitchClass> chromatic_roots;
};

/// Deterministic jazz composer. Picks an authored cell from the seed (ii-V-I,
/// tritone-substituted ii-V-I, backdoor ii-V, twelve-bar blues, rhythm changes,
/// secondary-dominant chains), repeats it to fill `bars`, colours the qualities
/// and voices every chord for the engine. The cell is then run through
/// `Harness::universal` with its chromatic roots whitelisted, so the returned
/// progression already satisfies the same rules the Generator enforces.
/// Same request, same arrangement.
[[nodiscard]] auto compose_jazz(const GenerateRequest &request, int bars) -> JazzArrangement;

} // namespace selfsynth::generator
