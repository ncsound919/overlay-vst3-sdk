#include "smokin/harmony/strain.hpp"

#include <algorithm>
#include <array>
#include <numeric>

namespace smokin::harmony {
namespace {

using Row = std::array<double, 7>;
using Matrix = std::array<Row, 7>;

constexpr std::array<std::string_view, strainCount> names = {
    "Trap", "Drill", "House", "Pop", "Jazz", "Gospel", "Hip Hop", "R&B", "Neo Soul"};
constexpr std::array<std::string_view, strainCount> ids = {
    "trap", "drill", "house", "pop", "jazz", "gospel", "hip-hop", "rnb", "neo-soul"};

/// Functional-harmony base matrix: a soft I-vi-ii-V engine with room to roam.
auto baseMatrix() -> Matrix {
    Matrix m{};
    m[0] = Row{1, 2, 1, 4, 6, 4, 1};
    m[1] = Row{1, 0, 1, 1, 8, 0, 2};
    m[2] = Row{0, 2, 0, 3, 2, 6, 0};
    m[3] = Row{4, 3, 0, 0, 6, 2, 1};
    m[4] = Row{10, 0, 1, 2, 0, 4, 0};
    m[5] = Row{1, 4, 1, 4, 4, 0, 0};
    m[6] = Row{4, 0, 4, 0, 2, 2, 0};
    return m;
}

constexpr Row baseOpening() { return Row{10, 2, 1, 3, 2, 4, 1}; }
constexpr Row baseCadence() { return Row{10, 0, 0, 2, 1, 2, 0}; }

void boostRow(Matrix &m, int from, std::initializer_list<std::pair<int, double>> entries) {
    for (const auto &[to, weight] : entries) {
        m[from][to] = weight;
    }
}

#include "learned_profiles.inc"

auto makeProfile(Strain strain) -> StrainProfile {
    StrainProfile profile;
    profile.strain = strain;
    profile.transitions = baseMatrix();
    profile.opening = baseOpening();
    profile.cadence = baseCadence();

    switch (strain) {
    case Strain::trap:
        boostRow(profile.transitions, 0, {{5, 8}, {6, 6}, {3, 4}, {4, 3}, {0, 2}});
        boostRow(profile.transitions, 5, {{0, 4}, {3, 4}, {6, 4}, {4, 3}});
        profile.opening = Row{8, 1, 1, 2, 1, 7, 2};
        profile.extension = 0.55;
        profile.upperStack = 0.2;
        profile.borrowed = 0.15;
        profile.sus = 0.3;
        profile.altered = 0.2;
        profile.groove = Groove{0.0, 0.7, 0.55, 0.02, 0.2};
        profile.bass = BassStyle::eight08;
        profile.accent = AccentStyle::stabs;
        profile.tricks = HarmonyTricks{0.15, 0.1, 0.05, 0.1, 0.05, 0.05, 0.05, 0.1, 0.15, 0.3};
        break;
    case Strain::drill:
        boostRow(profile.transitions, 0, {{5, 7}, {2, 6}, {3, 5}, {0, 3}, {4, 2}});
        boostRow(profile.transitions, 5, {{2, 5}, {3, 5}, {0, 3}});
        boostRow(profile.transitions, 1, {{4, 6}, {6, 4}});
        profile.opening = Row{9, 1, 2, 2, 1, 6, 3};
        profile.extension = 0.5;
        profile.upperStack = 0.25;
        profile.borrowed = 0.25;
        profile.sus = 0.2;
        profile.altered = 0.3;
        profile.groove = Groove{0.1, 0.75, 0.5, 0.0, 0.15};
        profile.bass = BassStyle::subSlide;
        profile.accent = AccentStyle::plucks;
        profile.tricks = HarmonyTricks{0.2, 0.15, 0.15, 0.2, 0.05, 0.1, 0.0, 0.15, 0.3, 0.25};
        break;
    case Strain::house:
        boostRow(profile.transitions, 0, {{4, 8}, {5, 4}, {3, 5}, {1, 3}});
        boostRow(profile.transitions, 3, {{0, 7}, {4, 6}, {1, 3}});
        boostRow(profile.transitions, 1, {{4, 9}, {6, 2}});
        profile.extension = 0.6;
        profile.upperStack = 0.5;
        profile.borrowed = 0.12;
        profile.sus = 0.15;
        profile.altered = 0.1;
        profile.groove = Groove{0.05, 0.45, 0.7, 0.0, 0.1};
        profile.bass = BassStyle::pump;
        profile.accent = AccentStyle::plucks;
        profile.tricks = HarmonyTricks{0.25, 0.1, 0.1, 0.15, 0.1, 0.15, 0.15, 0.1, 0.1, 0.2};
        break;
    case Strain::pop:
        boostRow(profile.transitions, 0, {{4, 8}, {5, 7}, {3, 6}, {1, 2}});
        boostRow(profile.transitions, 5, {{3, 6}, {0, 3}, {4, 4}});
        boostRow(profile.transitions, 3, {{0, 7}, {4, 6}});
        profile.opening = Row{9, 2, 1, 4, 2, 5, 0};
        profile.extension = 0.35;
        profile.upperStack = 0.35;
        profile.borrowed = 0.06;
        profile.sus = 0.2;
        profile.altered = 0.05;
        profile.groove = Groove{0.0, 0.35, 0.55, 0.0, 0.15};
        profile.bass = BassStyle::eighties;
        profile.accent = AccentStyle::plucks;
        profile.voicing = music::VoicingStyle::drop2;
        profile.tricks = HarmonyTricks{0.2, 0.1, 0.15, 0.1, 0.05, 0.1, 0.3, 0.35, 0.05, 0.1};
        break;
    case Strain::jazz:
        boostRow(profile.transitions, 1, {{4, 10}, {6, 2}});
        boostRow(profile.transitions, 4, {{0, 10}, {5, 5}, {2, 2}});
        boostRow(profile.transitions, 0, {{1, 6}, {5, 5}, {3, 4}});
        boostRow(profile.transitions, 5, {{1, 6}, {3, 3}, {4, 3}});
        profile.extension = 0.9;
        profile.upperStack = 0.75;
        profile.borrowed = 0.3;
        profile.sus = 0.1;
        profile.altered = 0.4;
        profile.groove = Groove{0.85, 0.5, 0.6, 0.03, 0.3};
        profile.bass = BassStyle::walk;
        profile.accent = AccentStyle::horns;
        profile.voicing = music::VoicingStyle::drop2;
        profile.tricks = HarmonyTricks{0.5, 0.45, 0.15, 0.25, 0.15, 0.15, 0.1, 0.2, 0.05, 0.1};
        break;
    case Strain::gospel:
        boostRow(profile.transitions, 3, {{0, 9}, {4, 5}, {1, 3}});
        boostRow(profile.transitions, 5, {{1, 6}, {3, 4}, {6, 3}});
        boostRow(profile.transitions, 1, {{4, 8}, {6, 3}});
        profile.extension = 0.8;
        profile.upperStack = 0.6;
        profile.borrowed = 0.35;
        profile.sus = 0.15;
        profile.altered = 0.2;
        profile.groove = Groove{0.35, 0.55, 0.65, 0.02, 0.3};
        profile.bass = BassStyle::slap;
        profile.accent = AccentStyle::stabs;
        profile.voicing = music::VoicingStyle::open;
        profile.tricks = HarmonyTricks{0.45, 0.25, 0.2, 0.5, 0.15, 0.45, 0.2, 0.25, 0.1, 0.15};
        break;
    case Strain::hipHop:
        boostRow(profile.transitions, 0, {{3, 6}, {5, 5}, {1, 4}, {4, 4}});
        boostRow(profile.transitions, 5, {{1, 6}, {3, 5}, {4, 4}});
        boostRow(profile.transitions, 1, {{4, 8}, {5, 2}});
        profile.extension = 0.6;
        profile.upperStack = 0.3;
        profile.borrowed = 0.18;
        profile.sus = 0.2;
        profile.altered = 0.15;
        profile.groove = Groove{0.55, 0.6, 0.5, 0.05, 0.35};
        profile.bass = BassStyle::eight08;
        profile.accent = AccentStyle::stabs;
        profile.voicing = music::VoicingStyle::drop2;
        profile.tricks = HarmonyTricks{0.2, 0.15, 0.1, 0.15, 0.05, 0.1, 0.15, 0.2, 0.2, 0.35};
        break;
    case Strain::rnb:
        boostRow(profile.transitions, 5, {{1, 7}, {3, 4}, {4, 4}});
        boostRow(profile.transitions, 1, {{4, 9}, {0, 2}});
        boostRow(profile.transitions, 3, {{0, 6}, {1, 4}});
        profile.extension = 0.8;
        profile.upperStack = 0.5;
        profile.borrowed = 0.2;
        profile.sus = 0.2;
        profile.altered = 0.15;
        profile.groove = Groove{0.3, 0.5, 0.5, 0.04, 0.3};
        profile.bass = BassStyle::soulPocket;
        profile.accent = AccentStyle::plucks;
        profile.voicing = music::VoicingStyle::open;
        profile.tricks = HarmonyTricks{0.35, 0.2, 0.15, 0.2, 0.1, 0.3, 0.25, 0.25, 0.15, 0.25};
        break;
    case Strain::neoSoul:
        boostRow(profile.transitions, 1, {{4, 9}, {6, 3}});
        boostRow(profile.transitions, 3, {{0, 8}, {1, 4}, {4, 3}});
        boostRow(profile.transitions, 5, {{1, 7}, {3, 4}});
        profile.extension = 0.95;
        profile.upperStack = 0.8;
        profile.borrowed = 0.4;
        profile.sus = 0.2;
        profile.altered = 0.25;
        profile.groove = Groove{0.45, 0.55, 0.45, 0.07, 0.4};
        profile.bass = BassStyle::slap;
        profile.accent = AccentStyle::horns;
        profile.voicing = music::VoicingStyle::open;
        profile.tricks = HarmonyTricks{0.4, 0.25, 0.25, 0.3, 0.15, 0.35, 0.2, 0.35, 0.45, 0.4};
        break;
    }

    return profile;
}

/// Bayesian update of one row: authored prior + corpus counts of the
/// strain's cluster.
void applyLearned(StrainProfile &profile, int strainIndex) {
    const int clusterIndex =
        learnedClusterForStrain[static_cast<std::size_t>(strainIndex)];
    const auto &cluster = learnedClusters[static_cast<std::size_t>(clusterIndex)];
    for (std::size_t row = 0; row < profile.transitions.size(); ++row) {
        const auto &authored = profile.transitions[row];
        const double rowSum =
            authored[0] + authored[1] + authored[2] + authored[3] + authored[4] + authored[5] +
            authored[6];
        if (rowSum <= 0.0 || cluster.rowTotals[row] <= 0.0) {
            continue;
        }
        for (std::size_t col = 0; col < authored.size(); ++col) {
            const double prior = authored[col] / rowSum;
            profile.transitions[row][col] =
                (learnedPriorStrength * prior + cluster.counts[row][col]) /
                (learnedPriorStrength + cluster.rowTotals[row]);
        }
    }
}

const std::array<StrainProfile, strainCount> &authoredProfiles() {
    static const auto table = [] {
        std::array<StrainProfile, strainCount> out{};
        for (int i = 0; i < strainCount; ++i) {
            out[static_cast<std::size_t>(i)] = makeProfile(static_cast<Strain>(i));
        }
        return out;
    }();
    return table;
}

const std::array<StrainProfile, strainCount> &profiles() {
    static const auto table = [] {
        auto out = authoredProfiles();
        for (int i = 0; i < strainCount; ++i) {
            applyLearned(out[static_cast<std::size_t>(i)], i);
        }
        return out;
    }();
    return table;
}

} // namespace

auto strainName(Strain strain) noexcept -> std::string_view {
    return names[static_cast<std::size_t>(strain)];
}

auto strainId(Strain strain) noexcept -> std::string_view {
    return ids[static_cast<std::size_t>(strain)];
}

auto strainProfile(Strain strain) noexcept -> const StrainProfile & {
    return profiles()[static_cast<std::size_t>(strain)];
}

auto authoredStrainProfile(Strain strain) noexcept -> const StrainProfile & {
    return authoredProfiles()[static_cast<std::size_t>(strain)];
}

} // namespace smokin::harmony
