#include "smokin/harmony/generator.hpp"

#include "smokin/common/rng.hpp"
#include "smokin/harmony/coherence.hpp"
#include "smokin/music/chord.hpp"
#include "smokin/music/theory.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>
#include <optional>
#include <vector>

namespace smokin::harmony {
namespace {

using music::ChordQuality;

auto sampleWeighted(common::Rng &rng, const std::array<double, 7> &weights) -> int {
    double total = 0.0;
    for (const auto w : weights) {
        total += std::max(w, 0.0);
    }
    if (total <= 0.0) {
        return 0;
    }
    double roll = rng.unit() * total;
    for (int i = 0; i < 7; ++i) {
        roll -= std::max(weights[static_cast<std::size_t>(i)], 0.0);
        if (roll <= 0.0) {
            return i;
        }
    }
    return 0;
}

/// Scale-stacked chord tones for a degree: k-th third above the degree.
auto stackedInterval(music::Mode mode, int degree, int stackIndex) -> int {
    const auto scale = music::scale_intervals(mode);
    const int index = degree + stackIndex * 2;
    const int octave = index / 7;
    return scale[static_cast<std::size_t>(index % 7)] + 12 * octave;
}

auto matchQuality(const std::vector<int> &intervals) -> std::optional<ChordQuality> {
    std::optional<ChordQuality> best;
    std::size_t bestSize = 0;
    for (int q = 0; q < static_cast<int>(music::chord_quality_count); ++q) {
        const auto quality = static_cast<ChordQuality>(q);
        const auto candidate = music::chord_intervals(quality);
        if (candidate.size() != intervals.size()) {
            continue;
        }
        bool equal = true;
        for (std::size_t i = 0; i < candidate.size(); ++i) {
            if (candidate[i] != intervals[i]) {
                equal = false;
                break;
            }
        }
        if (equal && candidate.size() > bestSize) {
            best = quality;
            bestSize = candidate.size();
        }
    }
    return best;
}

/// Turns a major-ish quality into its parallel-minor colour, and vice versa.
auto borrowQuality(ChordQuality quality) -> ChordQuality {
    using Q = ChordQuality;
    switch (quality) {
    case Q::major: return Q::minor;
    case Q::minor: return Q::major;
    case Q::major7: return Q::minor7;
    case Q::minor7: return Q::major7;
    case Q::major9: return Q::minor9;
    case Q::minor9: return Q::major9;
    case Q::major6: return Q::minor6;
    case Q::minor6: return Q::major6;
    case Q::dominant7: return Q::minor7;
    case Q::diminished: return Q::major;
    default: return quality;
    }
}

} // namespace

auto colourChord(const GenerateOptions &options, const BlendedProfile &profile, int degree,
                 std::uint64_t barSeed) -> music::Chord {
    common::Rng rng(barSeed);
    const auto scale = music::scale_intervals(options.key.mode());
    const int rootPc = (static_cast<int>(options.key.tonic()) +
                        scale[static_cast<std::size_t>(degree % 7)]) %
                       12;
    const auto root = static_cast<music::PitchClass>(rootPc);

    // Stack in-scale thirds up to a 13th, then trim to the colour level.
    // Intervals are measured from the chord root, not from the tonic.
    const int rootOffset = scale[static_cast<std::size_t>(degree % 7)];
    std::vector<int> intervals;
    for (int k = 0; k < 7; ++k) {
        intervals.push_back(stackedInterval(options.key.mode(), degree, k) - rootOffset);
    }
    int notes = 3;
    if (rng.unit() < profile.extension) {
        notes = 4;
        if (rng.unit() < profile.upperStack) {
            notes = 5;
            if (rng.unit() < profile.upperStack * 0.6) {
                notes = 6;
                if (rng.unit() < profile.upperStack * 0.4) {
                    notes = 7;
                }
            }
        }
    }

    // Largest vocabulary match at or below the colour level.
    std::optional<ChordQuality> quality;
    std::vector<int> chosen;
    for (int n = notes; n >= 3 && !quality; --n) {
        chosen.assign(intervals.begin(), intervals.begin() + n);
        quality = matchQuality(chosen);
    }
    if (!quality) {
        chosen.assign(intervals.begin(), intervals.begin() + 3);
        quality = ChordQuality::major;
    }

    auto q = *quality;
    const bool dominantFamily = q == ChordQuality::dominant7 ||
                                q == ChordQuality::dominant9 ||
                                q == ChordQuality::dominant11 ||
                                q == ChordQuality::dominant13;

    if (dominantFamily && degree == 4) { // V chord colours
        if (rng.unit() < profile.sus) {
            q = ChordQuality::dominant7sus4;
        } else if (rng.unit() < profile.altered) {
            const std::array<ChordQuality, 3> altered = {
                ChordQuality::dominant7b9, ChordQuality::dominant7sharp9,
                ChordQuality::dominant7sharp5};
            q = altered[static_cast<std::size_t>(rng.uniform(3))];
        }
    }

    if (rng.unit() < profile.borrowed) {
        q = borrowQuality(q);
    }

    return music::Chord(root, q);
}

namespace {

auto generateTake(const GenerateOptions &options, const BlendedProfile &profile,
                  std::uint64_t seed) -> Generated {
    const int bars = std::clamp(options.bars, 1, 32);
    common::Rng rng(seed);

    std::vector<int> degrees;
    degrees.reserve(static_cast<std::size_t>(bars));

    // Opening chord from the blended opening weights.
    int degree = sampleWeighted(rng, profile.opening);

    for (int bar = 0; bar < bars; ++bar) {
        if (bar > 0) {
            if (bar == bars - 1) {
                // Land the phrase: cadence-weighted final chord.
                auto cadence = profile.cadence;
                degree = sampleWeighted(rng, cadence);
            } else {
                auto row = profile.transitions[static_cast<std::size_t>(degree)];
                // Discourage a third repeat of the same chord in a row.
                if (bars > 2 && degrees.size() >= 2 &&
                    degrees[degrees.size() - 1] == degrees[degrees.size() - 2]) {
                    row[static_cast<std::size_t>(degree)] *= 0.25;
                }
                degree = sampleWeighted(rng, row);
            }
        }
        degrees.push_back(degree);
    }

    // Guarantee a cadence: if the last chord is the tonic, make the penultimate
    // chord the dominant (or the subdominant for plagal-flavoured strains).
    if (bars >= 2 && degrees.back() == 0 && degrees[degrees.size() - 2] != 4) {
        const bool plagal = options.blend.dominant() == Strain::gospel ||
                            options.blend.dominant() == Strain::neoSoul;
        degrees[degrees.size() - 2] = plagal ? 3 : 4;
    }

    std::vector<music::Chord> chords;
    chords.reserve(degrees.size());
    for (std::size_t i = 0; i < degrees.size(); ++i) {
        chords.push_back(colourChord(options, profile, degrees[i],
                                     seed + 0x9E37U * (i + 1)));
    }
    chords = applyHarmonyTricks(options, profile, std::move(chords), seed ^ 0xA5A5A5A5U);

    std::vector<music::ChordEvent> events;
    events.reserve(chords.size());
    for (const auto &chord : chords) {
        events.push_back(music::ChordEvent{chord, 1, std::nullopt});
    }

    music::Progression progression(options.key, std::move(events));
    return Generated{std::move(progression), profile, degrees};
}

} // namespace

auto applyHarmonyTricks(const GenerateOptions &options, const BlendedProfile &profile,
                        std::vector<music::Chord> chords, std::uint64_t seed)
    -> std::vector<music::Chord> {
    using music::Chord;
    using music::ChordQuality;

    if (chords.empty()) {
        return chords;
    }

    const auto &tricks = profile.tricks;
    const auto tonic = options.key.tonic();
    common::Rng rng(seed);

    const auto transpose = [](music::PitchClass pitchClass, int semitones) {
        return music::transpose_pitch_class(pitchClass, semitones);
    };
    const auto dominant = [](music::PitchClass root) {
        return Chord(root, ChordQuality::dominant7);
    };

    // Mu major: brighten plain major-ish chords (the classic mu-major colour).
    for (auto &chord : chords) {
        if ((chord.quality() == ChordQuality::major || chord.quality() == ChordQuality::major7 ||
             chord.quality() == ChordQuality::major9) &&
            rng.unit() < tricks.muMajor) {
            chord = Chord(chord.root(), ChordQuality::add9);
        }
    }

    // One-chord vamp: echo the opening pair through the phrase.
    if (chords.size() >= 4 && rng.unit() < tricks.vamp) {
        for (std::size_t i = 2; i + 1 < chords.size(); ++i) {
            if (rng.unit() < 0.6) {
                chords[i] = chords[i % 2];
            }
        }
    }

    // Chromatic mediant: third-related substitution on an inner chord.
    if (chords.size() >= 3 && rng.unit() < tricks.chromaticMediant) {
        const auto index = std::size_t{1} + rng.uniform(static_cast<std::uint32_t>(chords.size() - 2));
        const int shift = rng.unit() < 0.5 ? 4 : 8;
        chords[index] = Chord(transpose(chords[index].root(), shift), chords[index].quality());
    }

    // Passing diminished: a dim7 a semitone below the next root.
    if (chords.size() >= 3 && rng.unit() < tricks.passingDiminished) {
        const auto index = std::size_t{1} + rng.uniform(static_cast<std::uint32_t>(chords.size() - 2));
        chords[index] = Chord(transpose(chords[index + 1].root(), -1), ChordQuality::diminished7);
    }

    // Planing: slide a pair of chords chromatically, keeping their colour.
    if (chords.size() >= 4 && rng.unit() < tricks.planing) {
        const int direction = rng.unit() < 0.5 ? -1 : 1;
        const auto index = std::size_t{1} + rng.uniform(static_cast<std::uint32_t>(chords.size() - 3));
        for (int k = 0; k < 2; ++k) {
            auto &chord = chords[index + static_cast<std::size_t>(k)];
            const auto slash = chord.has_slash_bass()
                                   ? std::optional<music::PitchClass>(
                                         transpose(*chord.slash_bass(), direction))
                                   : std::nullopt;
            if (slash) {
                chord = Chord(transpose(chord.root(), direction), chord.quality(), *slash);
            } else {
                chord = Chord(transpose(chord.root(), direction), chord.quality());
            }
        }
    }

    // Secondary dominants: retonicise the following chord.
    if (chords.size() >= 3) {
        for (std::size_t i = 1; i + 1 < chords.size(); ++i) {
            if (rng.unit() < tricks.secondaryDominant) {
                chords[i] = dominant(transpose(chords[i + 1].root(), 7));
            }
        }
    }

    // Minor plagal: IV becomes iv before the final tonic.
    if (chords.size() >= 2 && rng.unit() < tricks.minorPlagal) {
        auto &penultimate = chords[chords.size() - 2];
        if (penultimate.root() == transpose(tonic, 5)) {
            penultimate = Chord(penultimate.root(), ChordQuality::minor7);
        }
    }

    // Tritone substitution of the dominant before the tonic.
    if (chords.size() >= 2 && rng.unit() < tricks.tritoneSub) {
        auto &penultimate = chords[chords.size() - 2];
        if (penultimate.root() == transpose(tonic, 7)) {
            penultimate = dominant(transpose(tonic, 1));
        }
    }

    // Backdoor cadence at the phrase end: ivm7 - bVII7 - I.
    if (chords.size() >= 3 && rng.unit() < tricks.backdoor && chords.back().root() == tonic) {
        chords[chords.size() - 2] = dominant(transpose(tonic, 10));
        chords[chords.size() - 3] = Chord(transpose(tonic, 5), ChordQuality::minor7);
    }

    // Slash-bass line cliche under repeated roots.
    if (rng.unit() < tricks.slashBass) {
        for (std::size_t i = 1; i < chords.size(); ++i) {
            if (chords[i].root() == chords[i - 1].root() && !chords[i].has_slash_bass()) {
                const int drop = 1 + static_cast<int>(i % 2);
                chords[i] = Chord(chords[i].root(), chords[i].quality(),
                                  transpose(chords[i].root(), -drop));
            }
        }
    }

    return chords;
}

auto generateProgression(const GenerateOptions &options) -> Generated {
    auto profile = blendProfiles(options.blend);
    const auto clamp01 = [](double value) { return std::clamp(value, 0.0, 1.0); };
    profile.extension = clamp01(profile.extension * std::max(0.0, options.extensionScale));
    profile.upperStack = clamp01(profile.upperStack * std::max(0.0, options.upperStackScale));
    profile.groove.swing = std::max(profile.groove.swing, clamp01(options.swingFloor));

    // Generate a few takes and keep the most coherent one. Deterministic:
    // take seeds derive from the requested seed.
    constexpr int attempts = 4;
    std::optional<Generated> best;
    double bestScore = -1.0;
    for (int attempt = 0; attempt < attempts; ++attempt) {
        const auto takeSeed =
            options.seed + 0x9E3779B97F4A7C15ULL * static_cast<std::uint64_t>(attempt);
        auto candidate = generateTake(options, profile, takeSeed);
        const double score = coherenceScore(candidate.progression);
        if (score > bestScore) {
            bestScore = score;
            best = std::move(candidate);
        }
    }
    return std::move(*best);
}

} // namespace smokin::harmony
