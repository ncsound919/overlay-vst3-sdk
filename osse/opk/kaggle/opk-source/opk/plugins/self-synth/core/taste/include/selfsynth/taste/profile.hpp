#pragma once

#include "selfsynth/taste/taste.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace selfsynth::taste {

/// One observation kept in the persistent profile: a bias snapshot and the
/// number of Keep events that promoted it. Multiple "inspirations" accumulate;
/// the weighted average becomes the profile prior.
struct ProfileEntry {
    TasteBias bias{};
    int weight{1}; ///< keep count that contributed this snapshot

    friend auto operator==(const ProfileEntry &, const ProfileEntry &) noexcept -> bool = default;
};

/// Persistent cross-session taste profile (PLAN.md §3, Phase 6).
///
/// Kept progressions promote their bias snapshot into the profile. The
/// profile_prior() is a weighted mean of all entries; it conditions new
/// sessions the same way a ported profile does. Removing an inspiration
/// subtracts its entry from the pool.
///
/// The pool is bounded: snapshots that are identical on every dimension merge
/// into one entry whose weight is the keep count, and once `capacity()` distinct
/// observations exist the oldest is evicted. That keeps a profile that has been
/// kept into for years both a manageable size and O(capacity) to consult, while
/// still remembering more than a single global average.
///
/// Thread safety: not thread-safe; callers synchronise externally.
class Profile {
  public:
    /// Distinct observations retained. Older ones are evicted first.
    static constexpr std::size_t default_capacity = 32;

    /// Snapshots this close on every dimension count as the same observation.
    static constexpr double merge_epsilon = 1.0e-9;

    Profile() = default;

    /// A pool holding at most `capacity` distinct observations (minimum 1).
    explicit Profile(std::size_t capacity);

    /// Push a bias observation with the given keep-count weight. The bias is
    /// sanitised before it enters the pool; `weight` is clamped to >= 1.
    void promote(const TasteBias &bias, int weight = 1);

    /// Remove the entry at `index` (0-based). No-op if out of range.
    void remove(std::size_t index);

    /// Replace all entries (used when loading from persistent storage).
    /// Entries with a non-positive weight are dropped, hostile values are
    /// sanitised, duplicates merge, and the pool is trimmed to capacity.
    void set_entries(std::vector<ProfileEntry> entries);

    [[nodiscard]] auto entries() const noexcept -> const std::vector<ProfileEntry> & {
        return entries_;
    }

    [[nodiscard]] auto entry_count() const noexcept -> std::size_t { return entries_.size(); }
    [[nodiscard]] auto empty() const noexcept -> bool { return entries_.empty(); }
    [[nodiscard]] auto capacity() const noexcept -> std::size_t { return capacity_; }

    /// Sum of every entry's keep weight (0 when empty).
    [[nodiscard]] auto total_weight() const noexcept -> long long;

    /// Weighted mean of all entries. Returns the neutral default when empty.
    [[nodiscard]] auto profile_prior() const noexcept -> TasteBias;

    /// Reset to factory state (no entries, neutral prior).
    void clear() noexcept { entries_.clear(); }

    friend auto operator==(const Profile &, const Profile &) noexcept -> bool = default;

  private:
    std::vector<ProfileEntry> entries_;
    std::size_t capacity_{default_capacity};
};

} // namespace selfsynth::taste
