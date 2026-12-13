#pragma once

#include "selfsynth/analysis/features.hpp"
#include "selfsynth/taste/taste.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace selfsynth::analysis {

/// One analysed inspiration inside a profile. The `id` is the user's handle for
/// the reference; removing it removes exactly this entry's influence.
struct ProfileEntry {
    std::string id{};
    AnalysisFeatures features{};
    double weight{1.0};
};

/// A persistent, editable feature profile built from analysed references.
///
/// This is deliberately feature-only: the profile can regenerate statistics but
/// cannot reproduce the references (SELF-SYNTH §4). Entries are stored verbatim
/// so removal is exact and the aggregate is a pure weighted mean.
class InspirationProfile {
  public:
    /// Adds or replaces the entry with `id`. Non-positive weights are ignored.
    void add(std::string id, const AnalysisFeatures &features, double weight = 1.0);

    /// Removes `id`; returns false when it was not present.
    auto remove(std::string_view id) -> bool;

    void clear() noexcept;

    [[nodiscard]] auto entries() const noexcept -> std::span<const ProfileEntry> {
        return entries_;
    }
    [[nodiscard]] auto empty() const noexcept -> bool { return entries_.empty(); }
    [[nodiscard]] auto total_weight() const noexcept -> double;
    [[nodiscard]] auto find(std::string_view id) const -> const ProfileEntry *;

    /// Weighted mean of every numeric feature. Empty profile returns a neutral,
    /// invalid `AnalysisFeatures` so callers can distinguish "no data".
    [[nodiscard]] auto features() const -> AnalysisFeatures;

    [[nodiscard]] auto harmony() const -> HarmonicStatistics;

    /// Profile-derived session bias. Empty profile returns the neutral
    /// `TasteBias{}` — no inspirations means no opinion, never a negative one.
    [[nodiscard]] auto taste_bias() const -> taste::TasteBias;

    /// Port-in blend. `ratio` 0 keeps this profile, 1 keeps `other` entirely;
    /// aggregate values interpolate exactly because entry weights are scaled.
    [[nodiscard]] auto blend(const InspirationProfile &other,
                             double ratio) const -> InspirationProfile;

  private:
    std::vector<ProfileEntry> entries_{};
};

/// Moves `base` towards the bias implied by `profile` by `strength` (0 returns
/// `base` unchanged, 1 adopts the profile exactly). An empty profile is always a
/// no-op, so a session can call this unconditionally. This is the one place an
/// imported reference becomes musical intent: the analyzer produces features,
/// the profile averages them, and the session's taste is what generation reads.
[[nodiscard]] auto blend_towards_profile(const taste::TasteBias &base,
                                         const InspirationProfile &profile,
                                         double strength) -> taste::TasteBias;

} // namespace selfsynth::analysis
