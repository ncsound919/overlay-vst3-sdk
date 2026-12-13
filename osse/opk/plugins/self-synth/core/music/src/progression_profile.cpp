#include "selfsynth/music/progression_profile.hpp"

#include "selfsynth/music/theory.hpp"

#include <algorithm>
#include <cstdlib>

namespace selfsynth::music {
namespace {

/// Six broad families: major, minor, dominant, diminished, suspended, other.
auto quality_family(ChordQuality quality) noexcept -> std::size_t {
    switch (quality) {
    case ChordQuality::major:
    case ChordQuality::major6:
    case ChordQuality::major7:
    case ChordQuality::major9:
    case ChordQuality::major13:
    case ChordQuality::add9:
    case ChordQuality::major7sharp11:
        return 0;
    case ChordQuality::minor:
    case ChordQuality::minor6:
    case ChordQuality::minor7:
    case ChordQuality::minor9:
    case ChordQuality::minor11:
    case ChordQuality::minorMajor7:
    case ChordQuality::minorMajor9:
        return 1;
    case ChordQuality::dominant7:
    case ChordQuality::dominant9:
    case ChordQuality::dominant11:
    case ChordQuality::dominant13:
    case ChordQuality::dominant7sus4:
    case ChordQuality::dominant7b9:
    case ChordQuality::dominant7sharp9:
    case ChordQuality::dominant7sharp11:
    case ChordQuality::dominant7sharp5:
        return 2;
    case ChordQuality::diminished:
    case ChordQuality::diminished7:
    case ChordQuality::halfDiminished7:
        return 3;
    case ChordQuality::sus2:
    case ChordQuality::sus4:
        return 4;
    case ChordQuality::augmented:
        return 5;
    }
    return 5;
}

} // namespace

auto profile_progression(const Progression &progression) -> ProgressionProfile {
    ProgressionProfile profile;
    const auto events = progression.events();
    profile.events = static_cast<int>(events.size());
    profile.bars = progression.bars();

    std::array<bool, pitch_class_count> roots{};
    for (int index = 0; index < profile.events; ++index) {
        const auto &event = events[static_cast<std::size_t>(index)];
        const auto root = static_cast<std::size_t>(event.chord.root());
        roots[root] = true;

        const auto degree = progression.key().degree_of(event.chord.root());
        profile.degree_histogram[static_cast<std::size_t>(degree)] += 1;
        profile.quality_family[quality_family(event.chord.quality())] += 1;

        profile.roman_fingerprint.append(roman_numeral(event.chord, progression.key()));
        if (index + 1 < profile.events) {
            profile.roman_fingerprint.push_back('-');
        }

        if (index > 0) {
            const auto &previous = events[static_cast<std::size_t>(index - 1)];
            const auto motion = root_motion(previous.chord, event.chord);
            profile.root_motion_histogram[static_cast<std::size_t>(motion)] += 1;
        }
    }

    profile.distinct_roots = static_cast<int>(std::count(roots.begin(), roots.end(), true));
    profile.chromatic_roots = profile.degree_histogram[0];
    profile.repeated_roots = profile.events - profile.distinct_roots;

    if (profile.events >= 2) {
        const auto &last = events[static_cast<std::size_t>(profile.events - 1)];
        if (last.chord.root() == progression.key().tonic()) {
            const auto &previous = events[static_cast<std::size_t>(profile.events - 2)];
            const auto previous_degree = progression.key().degree_of(previous.chord.root());
            const auto motion = root_motion(previous.chord, last.chord);
            if (previous_degree == 5 || previous_degree == 7 || motion == 11) {
                // Authentic (V->I), leading-tone (vii°->I), or tritone-sub/Phrygian (bII->I).
                profile.cadence_strength = 2;
            } else if (previous_degree == 4 || motion == 2) {
                // Plagal (IV->I) or backdoor/mixolydian (bVII->I).
                profile.cadence_strength = 1;
            }
        }
    }

    return profile;
}

auto progression_distance(const ProgressionProfile &from,
                          const ProgressionProfile &to) noexcept -> int {
    int distance = 0;
    for (std::size_t index = 0; index < from.root_motion_histogram.size(); ++index) {
        distance +=
            std::abs(from.root_motion_histogram[index] - to.root_motion_histogram[index]) * 2;
    }
    for (std::size_t index = 0; index < from.degree_histogram.size(); ++index) {
        distance += std::abs(from.degree_histogram[index] - to.degree_histogram[index]) * 3;
    }
    for (std::size_t index = 0; index < from.quality_family.size(); ++index) {
        distance += std::abs(from.quality_family[index] - to.quality_family[index]) * 2;
    }

    distance += std::abs(from.distinct_roots - to.distinct_roots) * 2;
    distance += std::abs(from.chromatic_roots - to.chromatic_roots) * 3;
    distance += std::abs(from.repeated_roots - to.repeated_roots);
    distance += std::abs(from.cadence_strength - to.cadence_strength) * 2;
    distance += std::abs(from.events - to.events);
    distance += std::abs(from.bars - to.bars);
    return distance;
}

auto progression_distance(const Progression &from, const Progression &to) -> int {
    return progression_distance(profile_progression(from), profile_progression(to));
}

auto is_distinct(const Progression &from, const Progression &to, int threshold) -> bool {
    return progression_distance(from, to) >= std::max(1, threshold);
}

} // namespace selfsynth::music
