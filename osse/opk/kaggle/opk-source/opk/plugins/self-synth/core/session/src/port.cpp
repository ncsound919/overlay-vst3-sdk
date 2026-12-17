#include "selfsynth/session/port.hpp"

#include <algorithm>

namespace selfsynth::session {
namespace {

[[nodiscard]] auto lerp(double from, double to, double amount) noexcept -> double {
    return from + (to - from) * amount;
}

} // namespace

auto blend_taste(const taste::TasteBias &imported, const taste::TasteBias &fresh,
                 double ratio) noexcept -> taste::TasteBias {
    const auto amount = std::clamp(ratio, 0.0, 1.0);

    taste::TasteBias blended;
    blended.harmonic_colour = lerp(fresh.harmonic_colour, imported.harmonic_colour, amount);
    blended.root_motion = lerp(fresh.root_motion, imported.root_motion, amount);
    blended.chord_density = lerp(fresh.chord_density, imported.chord_density, amount);
    blended.key_lift = lerp(fresh.key_lift, imported.key_lift, amount);
    blended.swing = lerp(fresh.swing, imported.swing, amount);
    blended.brightness = lerp(fresh.brightness, imported.brightness, amount);
    blended.width = lerp(fresh.width, imported.width, amount);
    blended.temperature = lerp(fresh.temperature, imported.temperature, amount);
    return blended;
}

} // namespace selfsynth::session
