#include "selfsynth/taste/profile.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace selfsynth::taste {
namespace {

/// True when two snapshots are the same observation on every dimension.
[[nodiscard]] auto same_observation(const TasteBias &lhs, const TasteBias &rhs) noexcept -> bool {
    constexpr auto epsilon = Profile::merge_epsilon;
    return std::abs(lhs.harmonic_colour - rhs.harmonic_colour) <= epsilon &&
           std::abs(lhs.root_motion - rhs.root_motion) <= epsilon &&
           std::abs(lhs.chord_density - rhs.chord_density) <= epsilon &&
           std::abs(lhs.key_lift - rhs.key_lift) <= epsilon &&
           std::abs(lhs.swing - rhs.swing) <= epsilon &&
           std::abs(lhs.brightness - rhs.brightness) <= epsilon &&
           std::abs(lhs.width - rhs.width) <= epsilon &&
           std::abs(lhs.temperature - rhs.temperature) <= epsilon;
}

} // namespace

Profile::Profile(std::size_t capacity) : capacity_(capacity == 0 ? 1 : capacity) {}

void Profile::promote(const TasteBias &bias, int weight) {
    if (weight < 1) {
        weight = 1;
    }
    const auto clean = sanitise(bias);

    for (auto &entry : entries_) {
        if (same_observation(entry.bias, clean)) {
            // Saturating add: a pathological weight can never overflow the count.
            const auto room = std::numeric_limits<int>::max() - entry.weight;
            entry.weight += std::min(weight, room);
            return;
        }
    }

    entries_.push_back(ProfileEntry{clean, weight});
    while (entries_.size() > capacity_) {
        entries_.erase(entries_.begin());
    }
}

void Profile::remove(std::size_t index) {
    if (index >= entries_.size()) {
        return;
    }
    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(index));
}

void Profile::set_entries(std::vector<ProfileEntry> entries) {
    entries_.clear();
    for (const auto &entry : entries) {
        // A stored weight of 0 or less is corrupt, not a weak observation.
        if (entry.weight < 1) {
            continue;
        }
        promote(entry.bias, entry.weight);
    }
}

auto Profile::total_weight() const noexcept -> long long {
    long long total = 0;
    for (const auto &entry : entries_) {
        total += entry.weight;
    }
    return total;
}

auto Profile::profile_prior() const noexcept -> TasteBias {
    if (entries_.empty()) {
        return TasteBias{};
    }

    // Weighted mean across all entries. Total weight is the sum of per-entry
    // keep counts so that progressions the user kept more often contribute more.
    const auto total_weight = this->total_weight();
    if (total_weight <= 0) {
        return TasteBias{};
    }

    double harmonic_colour = 0.0;
    double root_motion = 0.0;
    double chord_density = 0.0;
    double key_lift = 0.0;
    double swing = 0.0;
    double brightness = 0.0;
    double width = 0.0;
    double temperature = 0.0;

    for (const auto &entry : entries_) {
        const auto w = static_cast<double>(entry.weight);
        harmonic_colour += entry.bias.harmonic_colour * w;
        root_motion += entry.bias.root_motion * w;
        chord_density += entry.bias.chord_density * w;
        key_lift += entry.bias.key_lift * w;
        swing += entry.bias.swing * w;
        brightness += entry.bias.brightness * w;
        width += entry.bias.width * w;
        temperature += entry.bias.temperature * w;
    }

    const auto tw = static_cast<double>(total_weight);
    TasteBias result;
    result.harmonic_colour = harmonic_colour / tw;
    result.root_motion = root_motion / tw;
    result.chord_density = chord_density / tw;
    result.key_lift = key_lift / tw;
    result.swing = swing / tw;
    result.brightness = brightness / tw;
    result.width = width / tw;
    result.temperature = temperature / tw;
    return sanitise(result);
}

} // namespace selfsynth::taste
