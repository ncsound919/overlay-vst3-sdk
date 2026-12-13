#include "selfsynth/taste/mapper.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace selfsynth::taste {
namespace {

/// Step size for the first button press on a dimension (PLATFORM.md §5).
/// Chosen so 10 consecutive presses saturate a dimension from neutral (0.5).
constexpr double alpha = 0.05;

/// Geometric decay applied per press so early feedback matters more.
/// After n presses on a dimension the effective step is alpha * decay^n.
constexpr double decay = 0.85;

/// Effective step for the n-th press on a dimension (n = presses before this
/// one). A huge press count underflows to zero, which is the intended cap.
[[nodiscard]] auto step(int n) noexcept -> double {
    if (n <= 0) {
        return alpha;
    }
    return alpha * std::pow(decay, static_cast<double>(n));
}

// ── Button → dimension mapping ──────────────────────────────────────────────
//
// Each button nudges one or more TasteBias dimensions in a specific direction.
// Positive direction = increase the field; negative = decrease.
//
//   mix    → brightness ↑, width ↑   ("make it more present and wide")
//   vibe   → harmonic_colour ↑, temperature ↑  ("more colour, more variation")
//   chords → harmonic_colour ↑, chord_density ↑ ("richer, denser chords")
//   bop    → swing ↑, root_motion ↑             ("groovier, jumpier roots")
//   feel   → key_lift ↑, swing ↑               ("more harmonic movement")
//   keep   → (no bias change; promotes to profile)

struct DimDelta {
    double TasteBias::*field;
    Dimension dimension;
    double direction; // +1.0 or -1.0
};

// clang-format off
constexpr std::array<DimDelta, 2> button_deltas[button_count] = {
    // mix
    std::array<DimDelta, 2>{DimDelta{&TasteBias::brightness,      Dimension::brightness,      +1.0},
                            DimDelta{&TasteBias::width,           Dimension::width,           +1.0}},
    // vibe
    std::array<DimDelta, 2>{DimDelta{&TasteBias::harmonic_colour, Dimension::harmonic_colour, +1.0},
                            DimDelta{&TasteBias::temperature,     Dimension::temperature,     +1.0}},
    // chords
    std::array<DimDelta, 2>{DimDelta{&TasteBias::harmonic_colour, Dimension::harmonic_colour, +1.0},
                            DimDelta{&TasteBias::chord_density,   Dimension::chord_density,   +1.0}},
    // bop
    std::array<DimDelta, 2>{DimDelta{&TasteBias::swing,           Dimension::swing,           +1.0},
                            DimDelta{&TasteBias::root_motion,     Dimension::root_motion,     +1.0}},
    // feel
    std::array<DimDelta, 2>{DimDelta{&TasteBias::key_lift,        Dimension::key_lift,        +1.0},
                            DimDelta{&TasteBias::swing,           Dimension::swing,           +1.0}},
    // keep — no dimension nudge
    std::array<DimDelta, 2>{DimDelta{nullptr, Dimension::harmonic_colour, 0.0},
                            DimDelta{nullptr, Dimension::harmonic_colour, 0.0}},
};
// clang-format on

} // namespace

FeedbackMapper::FeedbackMapper(TasteBias prior) : prior_(sanitise(prior)), bias_(prior_) {}

auto FeedbackMapper::apply(Button button, Profile &profile) -> TasteBias {
    const auto index = static_cast<std::size_t>(button);
    if (index >= button_count) {
        return bias_;
    }

    if (button == Button::keep) {
        // Keep: promote the current ephemeral bias into the persistent profile.
        // Promotion happens here and only here, so one keep is one observation.
        profile.promote(bias_, 1);
        return bias_;
    }

    for (const auto &delta : button_deltas[index]) {
        if (delta.field == nullptr) {
            continue;
        }
        const auto dimension = static_cast<std::size_t>(delta.dimension);
        const auto s = step(dimension_counts_[dimension]);

        auto &field = bias_.*delta.field;
        // Fall back to the prior's value for this field, not a global constant:
        // a NaN can never turn into an invented preference.
        field = sanitise(field + s * delta.direction, prior_.*delta.field);

        if (dimension_counts_[dimension] < std::numeric_limits<int>::max()) {
            ++dimension_counts_[dimension];
        }
    }
    if (press_counts_[index] < std::numeric_limits<int>::max()) {
        ++press_counts_[index];
    }

    return bias_;
}

void FeedbackMapper::reset() noexcept {
    reset(prior_);
}

void FeedbackMapper::reset(TasteBias prior) noexcept {
    prior_ = sanitise(prior);
    bias_ = prior_;
    press_counts_.fill(0);
    dimension_counts_.fill(0);
}

auto FeedbackMapper::press_count(Button button) const noexcept -> int {
    const auto index = static_cast<std::size_t>(button);
    if (index >= button_count) {
        return 0;
    }
    return press_counts_[index];
}

auto FeedbackMapper::dimension_press_count(Dimension dimension) const noexcept -> int {
    const auto index = static_cast<std::size_t>(dimension);
    if (index >= dimension_count) {
        return 0;
    }
    return dimension_counts_[index];
}

} // namespace selfsynth::taste
