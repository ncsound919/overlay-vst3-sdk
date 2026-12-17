#include "smokin/harmony/coherence.hpp"

#include "smokin/music/theory.hpp"

#include <algorithm>
#include <set>

namespace smokin::harmony {

auto analyseCoherence(const music::Progression &progression) -> CoherenceReport {
    CoherenceReport report;
    const auto events = progression.events();
    if (events.empty()) {
        return report;
    }
    const auto tonic = progression.key().tonic();
    const double bars = static_cast<double>(progression.bars());

    // Root diversity: aim for at least ~4 distinct roots in a phrase.
    std::set<int> roots;
    for (const auto &event : events) {
        roots.insert(static_cast<int>(event.chord.root()));
    }
    const double targetRoots = std::min(4.0, bars);
    report.diversity =
        targetRoots > 0.0 ? std::clamp(static_cast<double>(roots.size()) / targetRoots, 0.0, 1.0)
                         : 0.0;

    // Idiomatic root motions (thirds, fourths, fifths, steps and their inverses).
    int goodMotions = 0;
    int totalMotions = 0;
    for (std::size_t i = 1; i < events.size(); ++i) {
        const int motion = music::root_motion(events[i - 1].chord, events[i].chord);
        ++totalMotions;
        switch (motion) {
        case 1:
        case 2:
        case 3:
        case 4:
        case 5:
        case 7:
        case 9:
        case 10:
            ++goodMotions;
            break;
        default:
            break;
        }
    }
    report.motion =
        totalMotions > 0 ? static_cast<double>(goodMotions) / totalMotions : 0.5;

    // Cadence: a tonic landing is best, and stronger coming from V or IV.
    const int lastPc = static_cast<int>(events.back().chord.root());
    if (events.size() >= 2 && lastPc == static_cast<int>(tonic)) {
        const int motion = music::root_motion(events[events.size() - 2].chord, events.back().chord);
        report.cadence = (motion == 7 || motion == 5) ? 1.0 : 0.6;
    } else if (events.size() >= 2) {
        report.cadence = 0.2;
    }

    // Repetition: penalise runs of the identical chord.
    int run = 1;
    int maxRun = 1;
    for (std::size_t i = 1; i < events.size(); ++i) {
        if (events[i].chord == events[i - 1].chord) {
            ++run;
            maxRun = std::max(maxRun, run);
        } else {
            run = 1;
        }
    }
    report.repetition = maxRun <= 2 ? 1.0 : (maxRun == 3 ? 0.5 : 0.0);

    report.score = 0.30 * report.diversity + 0.25 * report.motion + 0.30 * report.cadence +
                   0.15 * report.repetition;
    return report;
}

auto coherenceScore(const music::Progression &progression) -> double {
    return analyseCoherence(progression).score;
}

} // namespace smokin::harmony
