#include "selfsynth/music/arrangement.hpp"

#include "selfsynth/music/theory.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace selfsynth::music {
namespace {

constexpr int steps_per_bar = 16;
constexpr int beats_per_bar = 4;

auto chord_tones(const ChordEvent &event, std::array<int, 8> &out) noexcept -> int {
    int count = 0;
    if (event.voicing.has_value() && !event.voicing->empty()) {
        for (const auto &note : event.voicing->notes()) {
            if (count >= static_cast<int>(out.size())) {
                break;
            }
            out[static_cast<std::size_t>(count)] = note.midi();
            count += 1;
        }
        return count;
    }

    const auto root = static_cast<int>(event.chord.root());
    for (const auto interval : chord_intervals(event.chord.quality())) {
        if (count >= static_cast<int>(out.size())) {
            break;
        }
        out[static_cast<std::size_t>(count)] = 60 + root + interval;
        count += 1;
    }
    if (count == 0) {
        out[0] = 60 + root;
        count = 1;
    }
    return count;
}

/// Off-beat eighths land on step 3/7/11/15 under a shuffle, not 2/6/10/14.
auto swung(int step, const Groove &groove) noexcept -> int {
    if (groove.swing != 0 && step % 4 == 2) {
        return std::min(steps_per_bar - 1, step + 1);
    }
    return step;
}

auto clamp_velocity(float value) noexcept -> float {
    return std::clamp(value, 0.05F, 1.0F);
}

/// Root of the chord that follows, in the bass register, for approach notes.
auto next_root(const ChordEvent &current, const ChordEvent *next) noexcept -> int {
    if (next != nullptr) {
        return static_cast<int>(next->chord.root());
    }
    return (static_cast<int>(current.chord.root()) + 7) % 12;
}

/// A step into the next root that stays inside the key when one is known.
/// Without a key (unit callers), keep the historical semitone approach.
auto diatonic_approach(const Key *key, int target) noexcept -> int {
    if (key != nullptr) {
        for (int delta = 1; delta <= 2; ++delta) {
            const auto pitch = static_cast<PitchClass>(((target - delta) % 12 + 12) % 12);
            if (key->contains(pitch)) {
                return target - delta;
            }
        }
    }
    return target - 1;
}

/// Keep a chord-tone figure inside a singable lead register.
auto lead_register(int midi) noexcept -> int {
    while (midi > 84) {
        midi -= 12;
    }
    while (midi < 67) {
        midi += 12;
    }
    return midi;
}

/// One four-bar phrase of the lead. Every cell is a chord-tone contour, not a
/// random walk: the same rhythm returns at the end of the phrase so the line
/// has a hook instead of four unrelated bars.
struct LeadCell {
    std::array<int, 5> steps;
    std::array<int, 5> degree;
};

constexpr std::array<LeadCell, 3> lead_cells{{
    {{{0, 3, 6, 10, 14}}, {{2, 1, 3, 2, 1}}},
    {{{2, 5, 8, 12, 14}}, {{3, 2, 3, 1, 2}}},
    {{{0, 2, 7, 11, 14}}, {{1, 2, 0, 3, 2}}},
}};

} // namespace

void BarArrangement::add_note(ArrangementPart part, int midi, float velocity, int step,
                              int length) noexcept {
    if (note_count_ >= max_notes || midi < 0 || midi > 127) {
        return;
    }
    notes_[static_cast<std::size_t>(note_count_)] =
        NoteHit{part, midi, clamp_velocity(velocity), std::clamp(step, 0, steps_per_bar - 1),
                std::clamp(length, 1, steps_per_bar)};
    note_count_ += 1;
}

void BarArrangement::add_drum(DrumVoice voice, float velocity, int step) noexcept {
    if (drum_count_ >= max_drums) {
        return;
    }
    drums_[static_cast<std::size_t>(drum_count_)] =
        DrumHit{voice, clamp_velocity(velocity), std::clamp(step, 0, steps_per_bar - 1)};
    drum_count_ += 1;
}

auto arrange_bar(const ChordEvent &current, const ChordEvent *next, int bar_index, Groove groove,
                 const Key *key) noexcept -> BarArrangement {
    BarArrangement bar;

    std::array<int, 8> tones{};
    const auto tone_count = chord_tones(current, tones);
    if (tone_count <= 0) {
        return bar;
    }
    const auto root = static_cast<int>(current.chord.root());
    const auto safe_bar = std::max(0, bar_index);

    // Pad: the close voicing, held for the bar. Deliberately quiet: it glues the
    // arrangement together instead of competing with the lead.
    for (int index = 0; index < tone_count; ++index) {
        bar.add_note(ArrangementPart::pad, tones[static_cast<std::size_t>(index)], 0.46F, 0,
                     steps_per_bar);
    }

    // Strings: the same harmony an octave above, soft and slow. This is the
    // 80s "ensemble" layer, not a second pad at the same pitch.
    for (int index = 0; index < tone_count; ++index) {
        const auto note = std::min(88, tones[static_cast<std::size_t>(index)] + 12);
        bar.add_note(ArrangementPart::strings, note, 0.30F, 0, steps_per_bar);
    }

    // Keys: two syncopated comping stabs, an octave above the pad. Two is
    // enough room for the lead; four chord tones at three steps is a wall.
    for (int index = 0; index < tone_count; ++index) {
        const auto note = std::min(88, tones[static_cast<std::size_t>(index)] + 12);
        bar.add_note(ArrangementPart::keys, note, 0.58F, 0, 3);
        bar.add_note(ArrangementPart::keys, note, 0.42F, swung(6, groove), 2);
        if (safe_bar % 2 == 0) {
            bar.add_note(ArrangementPart::keys, note, 0.34F, swung(10, groove), 1);
        }
    }

    // Bass: root (or slash bass) on the downbeat, chord fifth (or root when
    // inverted) on beat 3, octave at the turn, then a key-aware step into the
    // next root.
    const auto bass_pitch = static_cast<int>(current.chord.slash_bass().value_or(current.chord.root()));
    const auto bass_root = 36 + bass_pitch;
    const auto beat3 = current.chord.has_slash_bass()
                           ? (36 + root + (root < bass_pitch ? 12 : 0))
                           : std::max(28, bass_root + chord_fifth_interval(current.chord.quality()));
    bar.add_note(ArrangementPart::bass, bass_root, 0.92F, 0, 7);
    bar.add_note(ArrangementPart::bass, beat3, 0.72F, 8, 3);
    bar.add_note(ArrangementPart::bass, bass_root + 12, 0.76F, 12, 2);
    const auto target = 36 + next_root(current, next);
    bar.add_note(ArrangementPart::bass, std::max(28, diatonic_approach(key, target)), 0.64F, 14, 2);

    // Lead: a four-bar phrase built from chord tones. Bar 3 restates the opening
    // rhythm, which is what makes it read as a motif rather than a random line.
    const auto cell_index =
        safe_bar % 4 == 3 ? std::size_t{0} : static_cast<std::size_t>(safe_bar % 3);
    const auto &cell = lead_cells[cell_index];
    // The last bar of the phrase breathes: the hook returns, but only its first
    // three notes, leaving a hole for the next section.
    const auto note_count = safe_bar % 4 == 3 ? std::size_t{3} : cell.steps.size();
    for (std::size_t index = 0; index < note_count; ++index) {
        const auto degree = cell.degree[index] % std::max(1, tone_count);
        const auto note = lead_register(tones[static_cast<std::size_t>(degree)] + 12);
        const auto step = index == 1 ? swung(cell.steps[index], groove) : cell.steps[index];
        bar.add_note(ArrangementPart::lead, note, index == 0 ? 0.62F : 0.50F, step, 3);
    }

    // Guitar: a short arpeggio on the first half of the bar. The second half is
    // left to the keys and lead, so the texture breathes.
    for (int step = 0; step < 8; step += 2) {
        const auto degree = static_cast<std::size_t>((step / 2) % std::max(1, tone_count));
        const auto note = std::min(88, tones[degree]);
        bar.add_note(ArrangementPart::guitar, note, step == 0 ? 0.54F : 0.38F, swung(step, groove),
                     2);
    }

    // Drums: one stable backbeat per phrase. Kick on 1 and 3, snare on 2 and 4,
    // eighth-note hats, a syncopated kick on odd bars and a fill every fourth.
    const std::array<int, 3> kick_steps{0, 8, 14};
    for (const auto step : kick_steps) {
        bar.add_drum(DrumVoice::kick, step == 0 ? 0.95F : 0.76F, step);
    }
    if (bar_index % 2 == 1) {
        bar.add_drum(DrumVoice::kick, 0.58F, 10);
    }
    if (groove.push != 0) {
        bar.add_drum(DrumVoice::kick, 0.54F, 15);
    }

    const auto backbeat = groove.laid_back != 0 ? 13 : 12;
    const auto two = groove.laid_back != 0 ? 5 : 4;
    bar.add_drum(DrumVoice::snare, 0.88F, two);
    bar.add_drum(DrumVoice::snare, 0.92F, backbeat);
    if (bar_index % 2 == 1) {
        bar.add_drum(DrumVoice::snare, 0.16F, 7);
    }
    if (bar_index % 4 == 3) {
        bar.add_drum(DrumVoice::snare, 0.42F, 13);
        bar.add_drum(DrumVoice::snare, 0.48F, 14);
        bar.add_drum(DrumVoice::snare, 0.54F, 15);
    }
    if (bar_index >= 4) {
        bar.add_drum(DrumVoice::clap, 0.50F, backbeat);
    }

    for (int step = 0; step < steps_per_bar; step += 2) {
        const auto accent = step % beats_per_bar == 0;
        bar.add_drum(DrumVoice::hat, accent ? 0.46F : 0.26F, swung(step, groove));
    }

    return bar;
}

} // namespace selfsynth::music
