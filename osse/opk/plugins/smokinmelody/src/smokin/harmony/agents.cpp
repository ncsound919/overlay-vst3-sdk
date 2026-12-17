#include "smokin/harmony/agents.hpp"

#include "smokin/common/rng.hpp"
#include "smokin/harmony/coherence.hpp"
#include "smokin/music/chord.hpp"
#include "smokin/music/key.hpp"
#include "smokin/music/theory.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace smokin::harmony {
namespace {

using music::Chord;
using music::ChordEvent;
using music::ChordQuality;
using music::Progression;

auto shiftAmount(const TeamSettings &settings, AgentRole role) -> double {
    const auto &agent = settings.agents[static_cast<std::size_t>(role)];
    if (!agent.enabled) {
        return 0.0;
    }
    return static_cast<double>(std::clamp(agent.shift, 0, 100)) / 100.0;
}

auto withQuality(const Chord &chord, ChordQuality quality) -> Chord {
    if (quality == chord.quality()) {
        return chord;
    }
    return chord.has_slash_bass() ? Chord{chord.root(), quality, *chord.slash_bass()}
                                 : Chord{chord.root(), quality};
}

auto withRoot(const Chord &chord, music::PitchClass root) -> Chord {
    return chord.has_slash_bass() ? Chord{root, chord.quality(), *chord.slash_bass()}
                                 : Chord{root, chord.quality()};
}

/// The in-key tone closest to `target` (a chromatic root lands next to its
/// neighbours). Returns `target` when the key has no nearer tone.
auto nearestScaleTone(const music::Key &key, music::PitchClass target) -> music::PitchClass {
    const int pc = static_cast<int>(target);
    for (int offset = 1; offset <= 6; ++offset) {
        for (const int candidate : {pc - offset, pc + offset}) {
            const auto wrapped = static_cast<music::PitchClass>(((candidate % 12) + 12) % 12);
            if (key.contains(wrapped)) {
                return wrapped;
            }
        }
    }
    return target;
}

auto isAwkwardMotion(int motion) noexcept -> bool {
    return motion == 1 || motion == 6 || motion == 11;
}

/// Adds colour: extensions, chromatic mediants, secondary dominants.
auto creativePass(const Progression &in, double amount, common::Rng &rng, int &moves)
    -> Progression {
    std::vector<ChordEvent> events(in.events().begin(), in.events().end());
    for (std::size_t i = 0; i < events.size(); ++i) {
        auto &event = events[i];
        if (rng.unit() >= amount) {
            continue;
        }
        switch (static_cast<int>(rng.uniform(3))) {
        case 0: { // extension
            auto quality = event.chord.quality();
            switch (quality) {
            case ChordQuality::major:
                quality = ChordQuality::major7;
                break;
            case ChordQuality::minor:
                quality = ChordQuality::minor7;
                break;
            case ChordQuality::dominant7:
                quality = ChordQuality::dominant9;
                break;
            case ChordQuality::major7:
                quality = ChordQuality::major9;
                break;
            case ChordQuality::minor7:
                quality = ChordQuality::minor9;
                break;
            default:
                break;
            }
            if (quality != event.chord.quality()) {
                event.chord = withQuality(event.chord, quality);
                event.voicing = std::nullopt;
                ++moves;
            }
            break;
        }
        case 1: { // chromatic mediant on an inner chord
            if (i == 0 || i + 1 >= events.size()) {
                break;
            }
            const int shift = rng.unit() < 0.5 ? 4 : 8;
            event.chord = withRoot(event.chord,
                                   music::transpose_pitch_class(event.chord.root(), shift));
            event.voicing = std::nullopt;
            ++moves;
            break;
        }
        default: { // secondary dominant of the next chord
            if (i + 1 >= events.size()) {
                break;
            }
            event.chord = Chord{
                music::transpose_pitch_class(events[i + 1].chord.root(), 7),
                ChordQuality::dominant7};
            event.voicing = std::nullopt;
            ++moves;
            break;
        }
        }
    }
    return Progression{in.key(), std::move(events)};
}

/// Smooths awkward root motion (minor 2nd, tritone, major 7th) by nudging the
/// later chord to a nearby in-key tone with an idiomatic interval.
auto melodicPass(const Progression &in, double amount, common::Rng &rng, int &moves)
    -> Progression {
    std::vector<ChordEvent> events(in.events().begin(), in.events().end());
    for (std::size_t i = 1; i < events.size(); ++i) {
        const int motion = music::root_motion(events[i - 1].chord, events[i].chord);
        if (!isAwkwardMotion(motion) || rng.unit() >= amount) {
            continue;
        }
        const auto from = events[i - 1].chord.root();
        const int preferred = motion == 6 ? -1 : 1;
        for (const int delta : {preferred, -preferred, 2, -2}) {
            const auto candidate = music::transpose_pitch_class(events[i].chord.root(), delta);
            if (!in.key().contains(candidate)) {
                continue;
            }
            const int newMotion =
                (static_cast<int>(candidate) - static_cast<int>(from) + 12) % 12;
            if (isAwkwardMotion(newMotion) || newMotion == 0) {
                continue;
            }
            events[i].chord = withRoot(events[i].chord, candidate);
            events[i].voicing = std::nullopt;
            ++moves;
            break;
        }
    }
    return Progression{in.key(), std::move(events)};
}

/// Repairs the critic's complaints: off-key roots, a missing cadence, a
/// broken final tonic and long identical runs.
auto cohesionPass(const Progression &in, double amount, common::Rng &rng, int &repairs)
    -> Progression {
    std::vector<ChordEvent> events(in.events().begin(), in.events().end());
    if (events.empty()) {
        return in;
    }
    const auto &key = in.key();
    const auto tonic = key.tonic();
    const auto tonicQuality = key.mode() == music::Mode::major ? ChordQuality::major7
                                                               : ChordQuality::minor7;

    // 1. Every root belongs to the key.
    for (auto &event : events) {
        if (key.contains(event.chord.root()) || rng.unit() >= amount) {
            continue;
        }
        event.chord = withRoot(event.chord, nearestScaleTone(key, event.chord.root()));
        event.voicing = std::nullopt;
        ++repairs;
    }

    // 2. The phrase lands on the tonic, with a cadence before it.
    auto &last = events.back();
    if (last.chord.root() != tonic && rng.unit() < amount) {
        last.chord = Chord{tonic, tonicQuality};
        last.voicing = std::nullopt;
        ++repairs;
    }
    if (events.size() >= 2 && events.back().chord.root() == tonic) {
        auto &penultimate = events[events.size() - 2];
        const auto degree = key.degree_of(penultimate.chord.root());
        if (degree != 5 && degree != 4 && rng.unit() < amount) {
            penultimate.chord =
                Chord{music::transpose_pitch_class(tonic, 7), ChordQuality::dominant7};
            penultimate.voicing = std::nullopt;
            ++repairs;
        }
    }

    // 3. Break runs of three identical chords.
    for (std::size_t i = 2; i < events.size(); ++i) {
        if (events[i].chord.root() != events[i - 1].chord.root() ||
            events[i].chord.root() != events[i - 2].chord.root() || rng.unit() >= amount) {
            continue;
        }
        const auto relative =
            music::transpose_pitch_class(events[i].chord.root(), key.mode() == music::Mode::major
                                                                       ? 9
                                                                       : 3);
        events[i].chord = withRoot(events[i].chord, relative);
        events[i].voicing = std::nullopt;
        ++repairs;
    }

    return Progression{key, std::move(events)};
}

} // namespace

auto agentRoleName(AgentRole role) noexcept -> std::string_view {
    switch (role) {
    case AgentRole::critic:
        return "critic";
    case AgentRole::melodicShaper:
        return "melodic-shaper";
    case AgentRole::creativity:
        return "creativity";
    case AgentRole::cohesion:
        return "cohesion";
    }
    return "critic";
}

auto criticScore(const Progression &progression) -> int {
    const auto score = static_cast<int>(std::lround(analyseCoherence(progression).score * 100.0));
    return std::clamp(score, 0, 100);
}

auto runAgentTeam(const Progression &progression, const TeamSettings &settings) -> TeamResult {
    TeamResult result{progression, {}};
    auto &report = result.report;
    common::Rng rng(settings.seed);

    int score = criticScore(result.progression);
    const int maxRevisions = std::max(0, settings.maxRevisions);
    while (report.revisions < maxRevisions && score < settings.targetScore) {
        ++report.revisions;
        if (shiftAmount(settings, AgentRole::creativity) > 0.0) {
            result.progression =
                creativePass(result.progression, shiftAmount(settings, AgentRole::creativity) * 0.5,
                             rng, report.creativeMoves);
        }
        if (shiftAmount(settings, AgentRole::melodicShaper) > 0.0) {
            result.progression = melodicPass(
                result.progression, shiftAmount(settings, AgentRole::melodicShaper) * 0.6, rng,
                report.melodicMoves);
        }
        score = criticScore(result.progression);
        if (score >= settings.targetScore) {
            break;
        }
        if (shiftAmount(settings, AgentRole::cohesion) > 0.0) {
            result.progression = cohesionPass(
                result.progression, shiftAmount(settings, AgentRole::cohesion), rng,
                report.cohesionRepairs);
            score = criticScore(result.progression);
        }
    }
    report.criticScore = score;
    return result;
}

} // namespace smokin::harmony
