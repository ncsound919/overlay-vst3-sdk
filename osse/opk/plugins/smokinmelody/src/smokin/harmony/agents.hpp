#pragma once

#include "smokin/music/progression.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace smokin::harmony {

/// The deterministic agent team that revises a progression. Each member has
/// its own job and its own `shift` amount (0..100): how far it may move the
/// harmony in one revision. Same input + same seed = same output.
enum class AgentRole : std::uint8_t {
    critic = 0,     ///< scores the take, never edits
    melodicShaper,  ///< smooths root motion and awkward leaps
    creativity,     ///< adds colour: extensions, mediants, secondary dominants
    cohesion,       ///< repairs what the critic flags: key, cadence, repeats
};

inline constexpr int agentRoleCount = 4;

[[nodiscard]] auto agentRoleName(AgentRole role) noexcept -> std::string_view;

struct AgentSettings {
    bool enabled = true;
    int shift = 50; ///< 0..100
};

struct TeamSettings {
    std::array<AgentSettings, agentRoleCount> agents{};
    std::uint64_t seed = 1;
    /// The team stops once the critic reaches this score (0..100).
    int targetScore = 75;
    int maxRevisions = 4;
};

struct AgentReport {
    int criticScore = 0;
    int revisions = 0;
    int melodicMoves = 0;
    int creativeMoves = 0;
    int cohesionRepairs = 0;
};

struct TeamResult {
    music::Progression progression;
    AgentReport report;
};

/// Runs the team on a progression: creativity proposes, the melodic shaper
/// smooths, the critic scores, the cohesion agent repairs, repeat until the
/// target score or the revision cap.
[[nodiscard]] auto runAgentTeam(const music::Progression &progression,
                                const TeamSettings &settings) -> TeamResult;

/// The critic's score (0..100) for one take.
[[nodiscard]] auto criticScore(const music::Progression &progression) -> int;

} // namespace smokin::harmony
