#pragma once

#include "selfsynth/taste/feedback.hpp"
#include "selfsynth/taste/profile.hpp"
#include "selfsynth/taste/taste.hpp"

#include <array>
#include <cstddef>

namespace selfsynth::taste {

/// Per-session ephemeral weights produced by feedback (PLAN.md §3, Phase 6).
///
/// Rules:
///   - Each button press adds a bounded, decaying delta to one or more
///     dimensions of the session bias.
///   - Decay is per *dimension*, not per button: pressing either button that
///     moves a dimension advances that dimension's diminishing-returns curve.
///   - No-input = neutral-not-negative: absent feedback never pulls a
///     dimension below its prior.
///   - Pressing Keep additionally snapshots the current session bias into the
///     persistent Profile (via promote()), exactly once per keep.
///   - A full reset returns the session bias to the prior it started from, so
///     a new session cannot inherit ephemeral state.
///
/// Design: a bounded bandit: each button maps to a fixed direction vector; the
/// update is `bias += alpha * direction * decay^n` where n is the press count
/// for that dimension and alpha/decay are compile-time constants.
class FeedbackMapper {
  public:
    /// `prior` is the profile-derived starting bias for this session.
    explicit FeedbackMapper(TasteBias prior = {});

    /// Apply one button press. Returns the updated session bias.
    /// If button == keep, the current bias is also promoted into `profile`.
    /// An out-of-range button value (a corrupt bridge frame) is ignored.
    auto apply(Button button, Profile &profile) -> TasteBias;

    /// Current session bias (prior + accumulated deltas, clamped [0,1]).
    [[nodiscard]] auto bias() const noexcept -> const TasteBias & { return bias_; }

    /// The prior this session started from (profile prior or ported blend).
    [[nodiscard]] auto prior() const noexcept -> const TasteBias & { return prior_; }

    /// Reset ephemeral deltas; bias returns to the session's stored prior.
    void reset() noexcept;

    /// Reset to a new prior, e.g. after a port-in blend or a profile reload.
    void reset(TasteBias prior) noexcept;

    /// Number of times each feedback button has been pressed (for auditing).
    [[nodiscard]] auto press_count(Button button) const noexcept -> int;

    /// Presses credited to one bias dimension; drives that dimension's decay.
    [[nodiscard]] auto dimension_press_count(Dimension dimension) const noexcept -> int;

  private:
    TasteBias prior_;
    TasteBias bias_;
    /// Per-button press counts (indexed by Button enum value).
    std::array<int, button_count> press_counts_{};
    /// Per-dimension press counts (indexed by Dimension enum value).
    std::array<int, dimension_count> dimension_counts_{};
};

} // namespace selfsynth::taste
