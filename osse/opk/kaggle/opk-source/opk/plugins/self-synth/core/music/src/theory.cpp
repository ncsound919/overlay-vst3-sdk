#include "selfsynth/music/theory.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace selfsynth::music {
namespace {

constexpr std::array<std::string_view, 7> roman_degrees{"I", "II", "III", "IV", "V", "VI", "VII"};

[[nodiscard]] auto is_minor_quality(ChordQuality quality) noexcept -> bool {
    switch (quality) {
    case ChordQuality::minor:
    case ChordQuality::minor6:
    case ChordQuality::minor7:
    case ChordQuality::minor9:
    case ChordQuality::minor11:
    case ChordQuality::minorMajor9:
    case ChordQuality::minorMajor7:
    case ChordQuality::diminished:
    case ChordQuality::diminished7:
    case ChordQuality::halfDiminished7:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] auto roman_quality_suffix(ChordQuality quality) -> std::string_view {
    switch (quality) {
    case ChordQuality::major:
    case ChordQuality::minor:
        return "";
    case ChordQuality::diminished:
        return "\xC2\xB0"; // °
    case ChordQuality::augmented:
        return "+";
    case ChordQuality::major7:
        return "maj7";
    case ChordQuality::minor7:
    case ChordQuality::dominant7:
        return "7";
    case ChordQuality::minorMajor7:
        return "mMaj7";
    case ChordQuality::halfDiminished7:
        return "\xC3\xB8"
               "7"; // ø7
    case ChordQuality::diminished7:
        return "\xC2\xB0"
               "7"; // °7
    case ChordQuality::major6:
    case ChordQuality::minor6:
        return "6";
    case ChordQuality::major9:
        return "maj9";
    case ChordQuality::minor9:
    case ChordQuality::dominant9:
        return "9";
    case ChordQuality::sus2:
        return "sus2";
    case ChordQuality::sus4:
        return "sus4";
    case ChordQuality::add9:
        return "add9";
    case ChordQuality::minor11:
    case ChordQuality::dominant11:
        return "11";
    case ChordQuality::major13:
        return "maj13";
    case ChordQuality::dominant7sus4:
        return "7sus4";
    case ChordQuality::dominant7b9:
        return "7b9";
    case ChordQuality::dominant7sharp9:
        return "7#9";
    case ChordQuality::dominant7sharp11:
        return "7#11";
    case ChordQuality::dominant7sharp5:
        return "7#5";
    case ChordQuality::major7sharp11:
        return "maj7#11";
    case ChordQuality::minorMajor9:
        return "mMaj9";
    case ChordQuality::dominant13:
        return "13";
    }
    return "";
}

[[nodiscard]] auto lowercase(std::string text) -> std::string {
    for (auto &character : text) {
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
        }
    }
    return text;
}

/// Validate a spaced candidate with the same register and span ceilings as the
/// close-position search. Duplicate MIDI notes are collapsed.
[[nodiscard]] auto styled_voicing(std::vector<Note> notes, int lowest_midi, int highest_midi,
                                  int max_span) -> std::optional<Voicing> {
    std::sort(notes.begin(), notes.end());
    notes.erase(std::unique(notes.begin(), notes.end()), notes.end());
    if (notes.size() < 2 || notes.front().midi() < lowest_midi ||
        notes.back().midi() > highest_midi) {
        return std::nullopt;
    }

    auto candidate = Voicing::from_notes(std::move(notes));
    if (!candidate.has_value() || candidate->span() > max_span) {
        return std::nullopt;
    }
    return candidate;
}

} // namespace

auto chord_to_notes(const Chord &chord, int lowest_midi) -> std::optional<Voicing> {
    std::vector<Note> notes;
    const auto intervals = chord_intervals(chord.quality());
    notes.reserve(intervals.size());

    for (const auto interval : intervals) {
        const auto note = Note::from_midi(lowest_midi + interval);
        if (!note.has_value()) {
            return std::nullopt;
        }
        notes.push_back(*note);
    }
    return Voicing::from_notes(std::move(notes));
}

auto voicing_candidates(const Chord &chord, int lowest_midi, int highest_midi,
                        int max_span) -> std::vector<Voicing> {
    std::vector<Voicing> result;
    if (lowest_midi > highest_midi || max_span <= 0) {
        return result;
    }

    const auto intervals = chord_intervals(chord.quality());
    if (intervals.empty()) {
        return result;
    }

    const auto root = static_cast<int>(chord.root());
    bool matched_chord_tone_bass = false;

    for (std::size_t inversion = 0; inversion < intervals.size(); ++inversion) {
        const auto inversion_pitch =
            static_cast<PitchClass>(((root + intervals[inversion]) % 12 + 12) % 12);
        if (chord.has_slash_bass() && inversion_pitch != *chord.slash_bass()) {
            continue;
        }
        matched_chord_tone_bass = true;

        for (int bass = lowest_midi; bass <= highest_midi; ++bass) {
            const auto bass_pitch = static_cast<PitchClass>(((bass % 12) + 12) % 12);
            if (bass_pitch != inversion_pitch) {
                continue;
            }

            std::vector<Note> notes;
            notes.reserve(intervals.size());
            int last_midi = -1;
            bool fits = true;
            for (std::size_t index = 0; index < intervals.size(); ++index) {
                const auto source = (inversion + index) % intervals.size();
                auto semitones = intervals[source] - intervals[inversion];
                while (semitones < 0) {
                    semitones += 12;
                }
                auto midi = bass + semitones;
                while (midi <= last_midi) {
                    midi += 12;
                }
                if (midi > highest_midi) {
                    fits = false;
                    break;
                }
                const auto note = Note::from_midi(midi);
                if (!note.has_value()) {
                    fits = false;
                    break;
                }
                notes.push_back(*note);
                last_midi = midi;
            }
            if (!fits) {
                continue;
            }

            auto candidate = Voicing::from_notes(std::move(notes));
            if (candidate.has_value() && candidate->span() <= max_span) {
                result.push_back(std::move(*candidate));
            }
        }
    }

    // Non-chord-tone slash bass (e.g., F/G, C/D): place the slash note in the
    // bass and stack the upper chord tones above it.
    if (chord.has_slash_bass() && !matched_chord_tone_bass) {
        const auto slash_pitch = *chord.slash_bass();
        for (int bass = lowest_midi; bass <= highest_midi; ++bass) {
            const auto bass_pitch = static_cast<PitchClass>(((bass % 12) + 12) % 12);
            if (bass_pitch != slash_pitch) {
                continue;
            }

            std::vector<Note> notes;
            notes.reserve(intervals.size() + 1);
            const auto bass_note = Note::from_midi(bass);
            if (!bass_note.has_value()) {
                continue;
            }
            notes.push_back(*bass_note);
            int last_midi = bass;
            bool fits = true;
            for (const auto interval : intervals) {
                auto semitones = ((root + interval - static_cast<int>(slash_pitch)) % 12 + 12) % 12;
                if (semitones == 0) {
                    semitones = 12;
                }
                auto midi = bass + semitones;
                while (midi <= last_midi) {
                    midi += 12;
                }
                if (midi > highest_midi) {
                    fits = false;
                    break;
                }
                const auto note = Note::from_midi(midi);
                if (!note.has_value()) {
                    fits = false;
                    break;
                }
                notes.push_back(*note);
                last_midi = midi;
            }
            if (!fits) {
                continue;
            }
            auto candidate = Voicing::from_notes(std::move(notes));
            if (candidate.has_value() && candidate->span() <= max_span) {
                result.push_back(std::move(*candidate));
            }
        }
    }

    return result;
}

auto voice_chord(const Chord &chord, int lowest_midi, int highest_midi, const Voicing *previous,
                 int max_span) -> std::optional<Voicing> {
    const auto candidates = voicing_candidates(chord, lowest_midi, highest_midi, max_span);
    if (candidates.empty()) {
        return std::nullopt;
    }

    const auto target_centre = (lowest_midi + highest_midi) / 2;
    std::optional<Voicing> best;
    int best_distance = std::numeric_limits<int>::max();
    int best_centre_distance = std::numeric_limits<int>::max();
    int best_span = std::numeric_limits<int>::max();

    for (const auto &candidate : candidates) {
        const auto distance =
            previous == nullptr ? 0 : voice_leading_distance(*previous, candidate);
        const auto centre_distance =
            std::abs((candidate.lowest().midi() + candidate.highest().midi()) / 2 - target_centre);
        const auto span = candidate.span();

        const auto better = !best.has_value() || distance < best_distance ||
                            (distance == best_distance &&
                             (centre_distance < best_centre_distance ||
                              (centre_distance == best_centre_distance && span < best_span)));
        if (better) {
            best = candidate;
            best_distance = distance;
            best_centre_distance = centre_distance;
            best_span = span;
        }
    }

    return best;
}

auto voice_chord_styled(const Chord &chord, int lowest_midi, int highest_midi, VoicingStyle style,
                        const Voicing *previous, int max_span) -> std::optional<Voicing> {
    const auto base = voice_chord(chord, lowest_midi, highest_midi, previous, max_span);
    if (!base.has_value() || style == VoicingStyle::close) {
        return base;
    }

    std::vector<Note> notes{base->notes().begin(), base->notes().end()};
    switch (style) {
    case VoicingStyle::close:
        return base;
    case VoicingStyle::open:
        for (std::size_t index = 1; index < notes.size(); index += 2) {
            const auto moved = transpose_note(notes[index], Interval{12});
            if (!moved.has_value() || moved->midi() > highest_midi) {
                return base;
            }
            notes[index] = *moved;
        }
        break;
    case VoicingStyle::drop2: {
        if (notes.size() < 2) {
            return base;
        }
        const auto index = notes.size() - 2;
        const auto moved = transpose_note(notes[index], Interval{-12});
        if (!moved.has_value() || moved->midi() < lowest_midi) {
            return base;
        }
        notes[index] = *moved;
        break;
    }
    case VoicingStyle::drop3: {
        if (notes.size() < 3) {
            return base;
        }
        const auto index = notes.size() - 3;
        const auto moved = transpose_note(notes[index], Interval{-12});
        if (!moved.has_value() || moved->midi() < lowest_midi) {
            return base;
        }
        notes[index] = *moved;
        break;
    }
    case VoicingStyle::rootless:
        notes.erase(
            std::remove_if(notes.begin(), notes.end(),
                           [&chord](Note note) { return note.pitch_class() == chord.root(); }),
            notes.end());
        if (notes.size() < 2) {
            return base;
        }
        break;
    }

    const auto styled = styled_voicing(std::move(notes), lowest_midi, highest_midi, max_span);
    return styled.has_value() ? styled : base;
}

auto roman_numeral(const Chord &chord, const Key &key) -> std::string {
    const auto degree = key.degree_of(chord.root());
    if (degree < 1) {
        return "?" + chord.symbol();
    }

    auto numeral = std::string{roman_degrees[static_cast<std::size_t>(degree - 1)]};
    if (is_minor_quality(chord.quality())) {
        numeral = lowercase(numeral);
    }
    numeral.append(roman_quality_suffix(chord.quality()));
    if (chord.has_slash_bass()) {
        numeral.push_back('/');
        numeral.append(pitch_class_name(*chord.slash_bass()));
    }
    return numeral;
}

auto transpose(const Progression &progression, Interval interval) -> std::optional<Progression> {
    std::vector<ChordEvent> events;
    events.reserve(progression.events().size());

    for (const auto &event : progression.events()) {
        const auto root = transpose_pitch_class(event.chord.root(), interval.semitones);
        const auto chord =
            event.chord.has_slash_bass()
                ? Chord{root, event.chord.quality(),
                        transpose_pitch_class(*event.chord.slash_bass(), interval.semitones)}
                : Chord{root, event.chord.quality()};
        std::optional<Voicing> voicing;
        if (event.voicing.has_value()) {
            voicing = event.voicing->transposed(interval);
            if (!voicing.has_value()) {
                return std::nullopt;
            }
        }
        events.push_back(ChordEvent{chord, event.bars, std::move(voicing)});
    }

    const auto tonic = transpose_pitch_class(progression.key().tonic(), interval.semitones);
    return Progression{Key{tonic, progression.key().mode()}, std::move(events)};
}

auto root_motion(const Chord &from, const Chord &to) noexcept -> int {
    return (static_cast<int>(to.root()) - static_cast<int>(from.root()) + 12) % 12;
}

auto chord_fifth_interval(ChordQuality quality) noexcept -> int {
    switch (quality) {
    case ChordQuality::diminished:
    case ChordQuality::diminished7:
    case ChordQuality::halfDiminished7:
        return 6;
    case ChordQuality::augmented:
    case ChordQuality::dominant7sharp5:
        return 8;
    default:
        return 7;
    }
}

auto degree_triad(const Key &key, int degree) noexcept -> ChordQuality {
    const auto scale = scale_intervals(key.mode());
    if (scale.size() < 5U || degree < 1 || degree > 7) {
        return ChordQuality::major;
    }

    const auto step = static_cast<std::size_t>(degree - 1);
    const auto semitone_at = [scale](std::size_t index) noexcept {
        const auto size = scale.size();
        return scale[index % size] + 12 * static_cast<int>(index / size);
    };

    const auto third = semitone_at(step + 2) - semitone_at(step);
    const auto fifth = semitone_at(step + 4) - semitone_at(step);
    if (third == 3 && fifth == 6) {
        return ChordQuality::diminished;
    }
    if (third == 4 && fifth == 8) {
        return ChordQuality::augmented;
    }
    return third == 3 ? ChordQuality::minor : ChordQuality::major;
}

auto degree_seventh(const Key &key, int degree) noexcept -> ChordQuality {
    const auto scale = scale_intervals(key.mode());
    if (scale.size() < 7U || degree < 1 || degree > 7) {
        return ChordQuality::major7;
    }

    const auto step = static_cast<std::size_t>(degree - 1);
    const auto semitone_at = [scale](std::size_t index) noexcept {
        const auto size = scale.size();
        return scale[index % size] + 12 * static_cast<int>(index / size);
    };

    const auto third = semitone_at(step + 2) - semitone_at(step);
    const auto fifth = semitone_at(step + 4) - semitone_at(step);
    const auto seventh = semitone_at(step + 6) - semitone_at(step);

    if (third == 3 && fifth == 6) {
        return seventh == 9 ? ChordQuality::diminished7 : ChordQuality::halfDiminished7;
    }
    if (third == 3) {
        return seventh == 11 ? ChordQuality::minorMajor7 : ChordQuality::minor7;
    }
    if (third == 4 && fifth == 8) {
        return seventh == 10 ? ChordQuality::dominant7sharp5 : ChordQuality::augmented;
    }
    return seventh == 11 ? ChordQuality::major7 : ChordQuality::dominant7;
}

auto diatonic_chord(const Key &key, int degree, bool seventh) -> std::optional<Chord> {
    if (degree < 1 || degree > 7) {
        return std::nullopt;
    }
    const auto scale = scale_intervals(key.mode());
    if (scale.size() < 7U) {
        return std::nullopt;
    }
    const auto root = transpose_pitch_class(key.tonic(), scale[static_cast<std::size_t>(degree - 1)]);
    const auto quality = seventh ? degree_seventh(key, degree) : degree_triad(key, degree);
    return Chord{root, quality};
}

auto chord_is_diatonic(const Key &key, const Chord &chord) noexcept -> bool {
    if (chord.has_slash_bass() && !key.contains(*chord.slash_bass())) {
        return false;
    }
    for (const auto interval : chord_intervals(chord.quality())) {
        if (!key.contains(transpose_pitch_class(chord.root(), interval))) {
            return false;
        }
    }
    return true;
}

auto borrowed_chords(const Key &key) -> std::vector<Chord> {
    std::vector<Chord> result;
    const auto add = [&](int semitones, ChordQuality quality) {
        const auto root = transpose_pitch_class(key.tonic(), semitones);
        result.emplace_back(root, quality);
    };

    const bool is_major_family = (key.mode() == Mode::major || key.mode() == Mode::mixolydian);
    if (is_major_family) {
        // Borrowed from parallel natural minor / Dorian / Mixolydian.
        add(3, ChordQuality::major7);          // bIIImaj7
        add(5, ChordQuality::minor7);          // ivm7
        add(8, ChordQuality::major7);          // bVImaj7
        add(10, ChordQuality::dominant7);      // bVII7 (backdoor)
        add(2, ChordQuality::halfDiminished7); // iiø7
        if (key.mode() == Mode::mixolydian) {
            // Mixolydian already has bVII; add major V7 and IVmaj7.
            result.pop_back();
            result.pop_back();
            add(7, ChordQuality::dominant7);
            add(5, ChordQuality::major7);
        }
    } else {
        // Minor modes: Dorian IV, harmonic-minor V7, Phrygian bII, Picardy I.
        if (key.mode() != Mode::harmonicMinor && key.mode() != Mode::melodicMinor) {
            add(7, ChordQuality::dominant7); // V7
        }
        if (key.mode() != Mode::dorian && key.mode() != Mode::melodicMinor) {
            add(5, ChordQuality::dominant7); // IV7 (Dorian)
        }
        add(1, ChordQuality::major7); // bIImaj7 (Neapolitan / Phrygian)
        add(8, ChordQuality::major7); // bVImaj7 (if Dorian/melodic minor)
    }

    // Keep only chords whose root is not already in the scale, or whose quality
    // differs from the diatonic seventh on that root.
    std::vector<Chord> filtered;
    for (const auto &chord : result) {
        const auto degree = key.degree_of(chord.root());
        if (degree >= 1 && degree_seventh(key, degree) == chord.quality()) {
            continue;
        }
        if (std::find(filtered.begin(), filtered.end(), chord) == filtered.end()) {
            filtered.push_back(chord);
        }
    }
    return filtered;
}

auto modal_interchange_roots(const Key &key) -> std::vector<PitchClass> {
    std::vector<PitchClass> roots;
    for (const auto &chord : borrowed_chords(key)) {
        if (!key.contains(chord.root()) &&
            std::find(roots.begin(), roots.end(), chord.root()) == roots.end()) {
            roots.push_back(chord.root());
        }
    }
    return roots;
}

auto suggest_next_chords(const Key &key, const Progression *so_far, const Voicing *previous_voicing,
                         bool include_borrowed,
                         std::size_t max_results) -> std::vector<ChordSuggestion> {
    if (max_results == 0) {
        return {};
    }

    const Chord *previous_chord = nullptr;
    if (so_far != nullptr && !so_far->events().empty()) {
        previous_chord = &so_far->events().back().chord;
    }

    std::optional<Voicing> inferred_voicing;
    const Voicing *prev_v = previous_voicing;
    if (prev_v == nullptr && previous_chord != nullptr) {
        if (so_far->events().back().voicing.has_value()) {
            prev_v = &*so_far->events().back().voicing;
        } else {
            inferred_voicing = voice_chord(*previous_chord, 48, 84);
            if (inferred_voicing.has_value()) {
                prev_v = &*inferred_voicing;
            }
        }
    }

    const auto prev_degree =
        previous_chord != nullptr ? key.degree_of(previous_chord->root()) : 0;

    // Functional transition preference (scale degree 1..7 -> 1..7).
    static constexpr std::array<std::array<int, 7>, 7> degree_affinity{{
        {1, 5, 3, 7, 7, 6, 2}, // from I
        {2, 0, 1, 3, 9, 1, 5}, // from ii
        {2, 4, 0, 6, 2, 8, 1}, // from iii
        {6, 5, 1, 0, 8, 3, 4}, // from IV
        {9, 1, 2, 2, 0, 7, 1}, // from V
        {3, 7, 2, 6, 5, 0, 2}, // from vi
        {8, 1, 4, 1, 3, 4, 0}, // from vii
    }};

    std::vector<ChordSuggestion> candidates;
    const auto push_candidate = [&](const Chord &chord, SuggestionCategory category,
                                    int harmonic_score) {
        if (previous_chord != nullptr && chord == *previous_chord) {
            return;
        }
        int vl_distance = 0;
        if (prev_v != nullptr) {
            const auto voiced = voice_chord(chord, 48, 84, prev_v);
            if (voiced.has_value()) {
                vl_distance = voice_leading_distance(*prev_v, *voiced);
            }
        }
        const int score = harmonic_score * 4 - vl_distance;
        candidates.push_back(
            ChordSuggestion{chord, roman_numeral(chord, key), category, vl_distance, score});
    };

    for (int degree = 1; degree <= 7; ++degree) {
        const auto chord = diatonic_chord(key, degree, true);
        if (!chord.has_value()) {
            continue;
        }
        int affinity = 4;
        if (prev_degree >= 1 && prev_degree <= 7) {
            affinity = degree_affinity[static_cast<std::size_t>(prev_degree - 1)]
                                      [static_cast<std::size_t>(degree - 1)];
        } else if (degree == 1) {
            affinity = 9;
        } else if (degree == 4 || degree == 5 || degree == 6) {
            affinity = 6;
        }
        push_candidate(*chord, SuggestionCategory::diatonic, affinity);
    }

    if (include_borrowed) {
        for (const auto &chord : borrowed_chords(key)) {
            int affinity = 4;
            if (previous_chord != nullptr &&
                root_motion(*previous_chord, chord) == 10) { // bVII -> I or stepwise
                affinity = 6;
            }
            push_candidate(chord, SuggestionCategory::borrowed, affinity);
        }

        // Secondary dominants targeting ii, IV, V, vi.
        for (const int target_degree : {2, 4, 5, 6}) {
            const auto target = diatonic_chord(key, target_degree, true);
            if (!target.has_value()) {
                continue;
            }
            const auto sec_root = transpose_pitch_class(target->root(), 7);
            const Chord sec_dom{sec_root, ChordQuality::dominant7};
            const auto duplicate = std::any_of(
                candidates.begin(), candidates.end(),
                [&](const ChordSuggestion &s) { return s.chord == sec_dom; });
            if (!duplicate) {
                int affinity = 4;
                if (prev_degree == 1 || prev_degree == 6 || prev_degree == 4) {
                    affinity = 5;
                }
                push_candidate(sec_dom, SuggestionCategory::secondary_dominant, affinity);
            }
        }
    }

    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const ChordSuggestion &lhs, const ChordSuggestion &rhs) {
                         if (lhs.score != rhs.score) {
                             return lhs.score > rhs.score;
                         }
                         if (lhs.voice_leading_distance != rhs.voice_leading_distance) {
                             return lhs.voice_leading_distance < rhs.voice_leading_distance;
                         }
                         return static_cast<int>(lhs.category) < static_cast<int>(rhs.category);
                     });

    if (candidates.size() > max_results) {
        candidates.erase(candidates.begin() + static_cast<std::ptrdiff_t>(max_results),
                         candidates.end());
    }
    return candidates;
}

} // namespace selfsynth::music
