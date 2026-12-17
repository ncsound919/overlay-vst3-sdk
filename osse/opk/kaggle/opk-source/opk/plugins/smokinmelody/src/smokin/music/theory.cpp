#include "smokin/music/theory.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace smokin::music {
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

auto voice_chord(const Chord &chord, int lowest_midi, int highest_midi, const Voicing *previous,
                 int max_span) -> std::optional<Voicing> {
    if (lowest_midi > highest_midi || max_span <= 0) {
        return std::nullopt;
    }

    const auto intervals = chord_intervals(chord.quality());
    if (intervals.empty()) {
        return std::nullopt;
    }

    const auto root = static_cast<int>(chord.root());
    const auto target_centre = (lowest_midi + highest_midi) / 2;
    std::optional<Voicing> best;
    int best_distance = std::numeric_limits<int>::max();
    int best_centre_distance = std::numeric_limits<int>::max();
    int best_span = std::numeric_limits<int>::max();

    for (std::size_t inversion = 0; inversion < intervals.size(); ++inversion) {
        const auto inversion_pitch =
            static_cast<PitchClass>(((root + intervals[inversion]) % 12 + 12) % 12);
        if (chord.has_slash_bass() && inversion_pitch != *chord.slash_bass()) {
            continue;
        }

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
            if (!candidate.has_value() || candidate->span() > max_span) {
                continue;
            }

            const auto distance =
                previous == nullptr ? 0 : voice_leading_distance(*previous, *candidate);
            const auto centre_distance = std::abs(
                (candidate->lowest().midi() + candidate->highest().midi()) / 2 - target_centre);
            const auto span = candidate->span();

            const auto better = !best.has_value() || distance < best_distance ||
                                (distance == best_distance &&
                                 (centre_distance < best_centre_distance ||
                                  (centre_distance == best_centre_distance && span < best_span)));
            if (better) {
                best = std::move(candidate);
                best_distance = distance;
                best_centre_distance = centre_distance;
                best_span = span;
            }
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
        std::optional<Chord> chord;
        if (event.chord.has_slash_bass()) {
            const auto bass = transpose_pitch_class(*event.chord.slash_bass(), interval.semitones);
            chord = Chord{root, event.chord.quality(), bass};
        } else {
            chord = Chord{root, event.chord.quality()};
        }
        std::optional<Voicing> voicing;
        if (event.voicing.has_value()) {
            voicing = event.voicing->transposed(interval);
            if (!voicing.has_value()) {
                return std::nullopt;
            }
        }
        events.push_back(ChordEvent{*chord, event.bars, voicing});
    }

    const auto tonic = transpose_pitch_class(progression.key().tonic(), interval.semitones);
    return Progression{Key{tonic, progression.key().mode()}, std::move(events)};
}

auto root_motion(const Chord &from, const Chord &to) noexcept -> int {
    return (static_cast<int>(to.root()) - static_cast<int>(from.root()) + 12) % 12;
}

} // namespace smokin::music
