#include "smokin/harmony/reharmonize.hpp"

#include "smokin/common/rng.hpp"
#include "smokin/music/chord.hpp"
#include "smokin/music/jazz.hpp"
#include "smokin/music/key.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace smokin::harmony {
namespace {

using music::Chord;
using music::ChordEvent;
using music::ChordQuality;
using music::PitchClass;
using music::Progression;

/// How a flavour spends the shared controls (multiplied by intensity).
struct FlavorProfile {
    double substitute;
    double insert;
    double colour;
    double borrow;
    double mediant;
    double lineBass;
};

constexpr auto profileFor(ReharmFlavor flavor) noexcept -> FlavorProfile {
    switch (flavor) {
    case ReharmFlavor::functional:
        return {0.35, 0.20, 0.45, 0.15, 0.05, 0.20};
    case ReharmFlavor::jazz:
        return {0.80, 0.60, 0.80, 0.35, 0.10, 0.40};
    case ReharmFlavor::gospel:
        return {0.60, 0.75, 0.70, 0.60, 0.15, 0.50};
    case ReharmFlavor::neoSoul:
        return {0.50, 0.40, 0.90, 0.65, 0.30, 0.60};
    case ReharmFlavor::cinematic:
        return {0.25, 0.25, 0.50, 0.45, 0.60, 0.30};
    case ReharmFlavor::pop:
        return {0.30, 0.15, 0.40, 0.20, 0.05, 0.15};
    }
    return {0.50, 0.40, 0.60, 0.30, 0.10, 0.30};
}

constexpr auto transpose(PitchClass pitch, int semitones) noexcept -> PitchClass {
    return music::transpose_pitch_class(pitch, semitones);
}

auto isDominant(ChordQuality quality) noexcept -> bool {
    return music::jazz::is_dominant_family(quality);
}

/// Keeps the root and slash bass, replaces the quality.
auto withQuality(const Chord &chord, ChordQuality quality) -> Chord {
    if (quality == chord.quality()) {
        return chord;
    }
    return chord.has_slash_bass() ? Chord{chord.root(), quality, *chord.slash_bass()}
                                 : Chord{chord.root(), quality};
}

/// Moves root (and slash bass) by an interval, keeping the quality.
auto transposedChord(const Chord &chord, int semitones) -> Chord {
    const auto root = transpose(chord.root(), semitones);
    return chord.has_slash_bass()
               ? Chord{root, chord.quality(), transpose(*chord.slash_bass(), semitones)}
               : Chord{root, chord.quality()};
}

/// Richer voicing of the same root; the input when nothing applies.
constexpr auto colouredQuality(ChordQuality quality, bool upper) noexcept -> ChordQuality {
    switch (quality) {
    case ChordQuality::major:
        return upper ? ChordQuality::major9 : ChordQuality::major7;
    case ChordQuality::minor:
        return upper ? ChordQuality::minor9 : ChordQuality::minor7;
    case ChordQuality::dominant7:
        return upper ? ChordQuality::dominant13 : ChordQuality::dominant9;
    case ChordQuality::minor7:
        return upper ? ChordQuality::minor9 : ChordQuality::minor11;
    case ChordQuality::major7:
        return upper ? ChordQuality::major9 : ChordQuality::major7;
    case ChordQuality::diminished:
        return ChordQuality::halfDiminished7;
    default:
        return quality;
    }
}

} // namespace

auto reharmFlavorName(ReharmFlavor flavor) noexcept -> std::string_view {
    switch (flavor) {
    case ReharmFlavor::functional:
        return "functional";
    case ReharmFlavor::jazz:
        return "jazz";
    case ReharmFlavor::gospel:
        return "gospel";
    case ReharmFlavor::neoSoul:
        return "neo-soul";
    case ReharmFlavor::cinematic:
        return "cinematic";
    case ReharmFlavor::pop:
        return "pop";
    }
    return "jazz";
}

auto parseReharmFlavor(std::string_view name) noexcept -> std::optional<ReharmFlavor> {
    for (int index = 0; index < reharmFlavorCount; ++index) {
        const auto flavor = static_cast<ReharmFlavor>(index);
        if (reharmFlavorName(flavor) == name) {
            return flavor;
        }
    }
    return std::nullopt;
}

auto reharmonize(const Progression &progression, const ReharmOptions &options) -> ReharmResult {
    ReharmResult result{progression, 0, 0, 0};
    if (!options.enabled || options.intensity <= 0 || progression.events().empty()) {
        return result;
    }

    const auto profile = profileFor(options.flavor);
    const auto intensity =
        static_cast<double>(std::clamp(options.intensity, 0, 100)) / 100.0;
    common::Rng rng(options.seed);
    const auto chance = [&rng, intensity](double weight) {
        return rng.unit() < weight * intensity;
    };
    const auto &key = progression.key();
    const auto tonic = key.tonic();
    const auto maxChords = std::max(1, options.maxChords);

    std::vector<ChordEvent> events(progression.events().begin(), progression.events().end());

    // Pass 1 - colour and modal interchange. Roots never move here, so the
    // final chord keeps its root.
    for (auto &event : events) {
        const auto degree = key.degree_of(event.chord.root());

        if (options.extensions && chance(profile.colour)) {
            const auto upper = chance(0.5);
            const auto quality = colouredQuality(event.chord.quality(), upper);
            if (quality != event.chord.quality()) {
                event.chord = withQuality(event.chord, quality);
                event.voicing = std::nullopt;
                ++result.colourings;
            }
        }

        if (options.modalInterchange && chance(profile.borrow)) {
            auto quality = event.chord.quality();
            switch (degree) {
            case 2: // ii -> iiø7, the minor-key predominant
                quality = ChordQuality::halfDiminished7;
                break;
            case 3: // iii -> III7, secondary dominant of vi
                quality = ChordQuality::dominant7;
                break;
            case 4: // IV -> iv, the minor plagal
                quality = ChordQuality::minor7;
                break;
            default:
                break;
            }
            if (quality != event.chord.quality()) {
                event.chord = withQuality(event.chord, quality);
                event.voicing = std::nullopt;
                ++result.colourings;
            }
        }
    }

    // Pass 2 - substitutions on chord pairs; the last chord stays untouched.
    if (options.substitutions) {
        for (std::size_t i = 0; i + 1 < events.size(); ++i) {
            auto &event = events[i];
            const auto &next = events[i + 1];
            const auto degree = key.degree_of(event.chord.root());
            const auto nextDegree = key.degree_of(next.chord.root());
            if (event.chord.root() == next.chord.root() || !chance(profile.substitute)) {
                continue;
            }
            if (degree == 5 && nextDegree == 1) {
                // Tritone substitution of the cadential dominant: bII7 -> I.
                event.chord = Chord{transpose(tonic, 1), ChordQuality::dominant7};
                event.voicing = std::nullopt;
                ++result.substitutions;
            } else if (nextDegree != 0 && !isDominant(event.chord.quality())) {
                // Secondary dominant: retonicise the next chord.
                event.chord = Chord{transpose(next.chord.root(), 7), ChordQuality::dominant7};
                event.voicing = std::nullopt;
                ++result.substitutions;
            }
        }
    }

    // Pass 3 - passing diminished chords. They borrow one bar from the chord
    // they resolve into, so the section length never changes.
    if (options.passingChords) {
        std::vector<ChordEvent> withPassing;
        withPassing.reserve(events.size() + 8);
        for (std::size_t i = 0; i < events.size(); ++i) {
            auto event = events[i];
            if (i > 0 && event.bars > 1 &&
                static_cast<int>(withPassing.size()) < maxChords && chance(profile.insert)) {
                event.bars -= 1;
                withPassing.push_back(ChordEvent{
                    Chord{transpose(event.chord.root(), -1), ChordQuality::diminished7}, 1,
                    std::nullopt});
                ++result.inserts;
            }
            withPassing.push_back(event);
        }
        events = std::move(withPassing);
    }

    // Pass 4 - chromatic mediants on inner, non-functional chords.
    if (options.modalInterchange && profile.mediant > 0.0) {
        for (std::size_t i = 1; i + 1 < events.size(); ++i) {
            auto &event = events[i];
            const auto degree = key.degree_of(event.chord.root());
            if (degree < 2 || degree > 6 || !chance(profile.mediant)) {
                continue;
            }
            event.chord = transposedChord(event.chord, chance(0.5) ? 4 : 8);
            event.voicing = std::nullopt;
            ++result.colourings;
        }
    }

    // Pass 5 - line-cliche slash bass under repeated roots.
    if (options.inversions) {
        for (std::size_t i = 1; i < events.size(); ++i) {
            auto &event = events[i];
            if (event.chord.root() != events[i - 1].chord.root() ||
                event.chord.has_slash_bass() || !chance(profile.lineBass)) {
                continue;
            }
            const auto drop = 1 + static_cast<int>(rng.uniform(2));
            event.chord = Chord{event.chord.root(), event.chord.quality(),
                                transpose(event.chord.root(), -drop)};
            event.voicing = std::nullopt;
            ++result.colourings;
        }
    }

    result.progression = Progression{progression.key(), std::move(events)};
    return result;
}

} // namespace smokin::harmony
