#pragma once

#include <cmath>
#include <cstddef>

namespace selfsynth::taste {

/// Bounded sampling bias derived from feedback. This is deliberately outside
/// model weights: it nudges sampling and style priors only (PLATFORM.md §5).
struct TasteBias {
    /// 0 = plain triads, 1 = maximum 7/9/11/13 colour.
    double harmonic_colour{0.5};
    /// 0 = stepwise/functional motion, 1 = wider root leaps and pedal points.
    double root_motion{0.5};
    /// 0 = long chords, 1 = short/dense chord changes.
    double chord_density{0.5};
    /// Probability of a key lift at a phrase boundary.
    double key_lift{0.0};
    /// 0 = straight, 1 = heavy swing.
    double swing{0.0};
    /// 0 = dark, 1 = bright.
    double brightness{0.5};
    /// 0 = mono, 1 = wide.
    double width{0.5};
    /// Sampling temperature used by the generator.
    double temperature{0.7};

    friend auto operator==(const TasteBias &, const TasteBias &) noexcept -> bool = default;
};

/// The learnable dimensions, in declaration order. Feedback keeps one decay
/// counter per dimension, so buttons that move the same dimension
/// (vibe/chords → harmonic_colour, bop/feel → swing) also share its
/// diminishing-returns curve.
enum class Dimension : std::size_t {
    harmonic_colour = 0,
    root_motion,
    chord_density,
    key_lift,
    swing,
    brightness,
    width,
    temperature,
};

inline constexpr std::size_t dimension_count = 8;
static_assert(static_cast<std::size_t>(Dimension::temperature) + 1 == dimension_count);

/// Clamps a learned value into [0, 1]. A non-finite value falls back instead of
/// being clamped, so NaN cannot masquerade as "no preference" or as 0/1.
[[nodiscard]] inline auto sanitise(double value, double fallback) noexcept -> double {
    if (!std::isfinite(value)) {
        return fallback;
    }
    if (value < 0.0) {
        return 0.0;
    }
    if (value > 1.0) {
        return 1.0;
    }
    return value;
}

/// Returns a copy whose every field is finite and inside [0, 1]. A non-finite
/// field takes its neutral default, so corrupt state cannot become an extreme
/// preference by accident.
[[nodiscard]] inline auto sanitise(const TasteBias &bias) noexcept -> TasteBias {
    const TasteBias neutral{};
    TasteBias out;
    out.harmonic_colour = sanitise(bias.harmonic_colour, neutral.harmonic_colour);
    out.root_motion = sanitise(bias.root_motion, neutral.root_motion);
    out.chord_density = sanitise(bias.chord_density, neutral.chord_density);
    out.key_lift = sanitise(bias.key_lift, neutral.key_lift);
    out.swing = sanitise(bias.swing, neutral.swing);
    out.brightness = sanitise(bias.brightness, neutral.brightness);
    out.width = sanitise(bias.width, neutral.width);
    out.temperature = sanitise(bias.temperature, neutral.temperature);
    return out;
}

} // namespace selfsynth::taste
