#include "selfsynth/music/jazz.hpp"

#include "selfsynth/music/theory.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <utility>
#include <vector>

namespace selfsynth::music::jazz {
namespace {

[[nodiscard]] auto scale_root(const Key &key, int degree) noexcept -> PitchClass {
    const auto scale = scale_intervals(key.mode());
    if (scale.empty()) {
        return key.tonic();
    }
    const auto index = static_cast<std::size_t>(((degree - 1) % 7 + 7) % 7);
    return transpose_pitch_class(key.tonic(), scale[index % scale.size()]);
}

[[nodiscard]] auto is_minor_key(const Key &key) noexcept -> bool {
    return key.mode() != Mode::major && key.mode() != Mode::mixolydian;
}

[[nodiscard]] auto chord_event(Chord chord, int bars) -> ChordEvent {
    return ChordEvent{chord, std::max(1, bars), std::nullopt};
}

} // namespace

auto is_dominant_family(ChordQuality quality) noexcept -> bool {
    switch (quality) {
    case ChordQuality::dominant7:
    case ChordQuality::dominant9:
    case ChordQuality::dominant11:
    case ChordQuality::dominant13:
    case ChordQuality::dominant7sus4:
    case ChordQuality::dominant7b9:
    case ChordQuality::dominant7sharp9:
    case ChordQuality::dominant7sharp11:
    case ChordQuality::dominant7sharp5:
        return true;
    default:
        return false;
    }
}

auto tritone_substitute(const Chord &chord) -> std::optional<Chord> {
    if (!is_dominant_family(chord.quality())) {
        return std::nullopt;
    }
    return Chord{transpose_pitch_class(chord.root(), 6), chord.quality()};
}

auto tritone_substitute(const Progression &progression) -> Progression {
    std::vector<ChordEvent> events;
    events.reserve(progression.events().size());
    for (const auto &event : progression.events()) {
        const auto substitute = tritone_substitute(event.chord);
        if (substitute.has_value()) {
            events.push_back(ChordEvent{*substitute, event.bars, std::nullopt});
        } else {
            events.push_back(event);
        }
    }
    return Progression{progression.key(), std::move(events)};
}

auto secondary_dominant(const Key &key, int degree) -> std::optional<Chord> {
    if (degree < 1 || degree > 7) {
        return std::nullopt;
    }
    const auto target = scale_root(key, degree);
    return Chord{transpose_pitch_class(target, 7), ChordQuality::dominant7};
}

auto guide_tones(const Chord &chord, int lowest_midi) -> std::optional<Voicing> {
    const auto intervals = chord_intervals(chord.quality());
    int third = -1;
    int seventh = -1;
    const bool is_dim7 = chord.quality() == ChordQuality::diminished7;
    for (const auto interval : intervals) {
        if (interval == 3 || interval == 4) {
            third = interval;
        } else if (interval == 10 || interval == 11 || (is_dim7 && interval == 9)) {
            seventh = interval;
        }
    }
    if (third < 0 || seventh < 0) {
        return std::nullopt;
    }

    const auto root_pitch = static_cast<int>(chord.root());
    const auto offset = ((root_pitch - (lowest_midi % 12)) % 12 + 12) % 12;
    const auto root_midi = lowest_midi + offset;
    const auto third_note = Note::from_midi(root_midi + third);
    const auto seventh_note = Note::from_midi(root_midi + seventh);
    if (!third_note.has_value() || !seventh_note.has_value()) {
        return std::nullopt;
    }

    return Voicing::from_notes({*third_note, *seventh_note});
}

auto two_five_one(const Key &key, TwoFiveOneOptions options) -> Progression {
    const auto ii_root = scale_root(key, 2);
    const auto v_root = scale_root(key, 5);

    Chord ii{ii_root, ChordQuality::minor7};
    Chord v{v_root, ChordQuality::dominant7};
    Chord tonic{key.tonic(), ChordQuality::major7};
    if (options.minor) {
        ii = Chord{ii_root, ChordQuality::halfDiminished7};
        tonic = Chord{key.tonic(), ChordQuality::minorMajor7};
    }

    std::vector<ChordEvent> events;
    events.reserve(3);
    events.push_back(chord_event(ii, options.ii_bars));
    events.push_back(chord_event(v, options.v_bars));
    events.push_back(chord_event(tonic, options.i_bars));
    return Progression{key, std::move(events)};
}

auto backdoor_two_five(const Key &key) -> Progression {
    const auto iv = Chord{scale_root(key, 4), ChordQuality::minor7};
    const auto flat_seven = Chord{transpose_pitch_class(key.tonic(), 10), ChordQuality::dominant7};
    const auto tonic =
        Chord{key.tonic(), is_minor_key(key) ? ChordQuality::minorMajor7 : ChordQuality::major7};

    std::vector<ChordEvent> events;
    events.reserve(3);
    events.push_back(chord_event(iv, 1));
    events.push_back(chord_event(flat_seven, 1));
    events.push_back(chord_event(tonic, 2));
    return Progression{key, std::move(events)};
}

auto twelve_bar_blues(const Key &key) -> Progression {
    // I7 IV7 I7 I7 | IV7 IV7 I7 VI7 | ii7 V7 I7 VI7
    constexpr std::array<int, 12> roots{1, 4, 1, 1, 4, 4, 1, 6, 2, 5, 1, 6};
    const auto minor = is_minor_key(key);

    std::vector<ChordEvent> events;
    events.reserve(roots.size());
    for (const auto degree : roots) {
        auto quality = ChordQuality::dominant7;
        if (degree == 2) {
            quality = minor ? ChordQuality::halfDiminished7 : ChordQuality::minor7;
        } else if (minor && (degree == 1 || degree == 4)) {
            quality = ChordQuality::minor7;
        }
        events.push_back(chord_event(Chord{scale_root(key, degree), quality}, 1));
    }
    return Progression{key, std::move(events)};
}

auto rhythm_changes_a(const Key &key) -> Progression {
    constexpr std::array<int, 8> degrees{1, 6, 2, 5, 1, 6, 2, 5};
    const auto minor = is_minor_key(key);
    const std::array<ChordQuality, 8> qualities{
        minor ? ChordQuality::minor7 : ChordQuality::major7,
        ChordQuality::minor7,
        minor ? ChordQuality::halfDiminished7 : ChordQuality::minor7,
        ChordQuality::dominant7,
        minor ? ChordQuality::minor7 : ChordQuality::major7,
        ChordQuality::minor7,
        minor ? ChordQuality::halfDiminished7 : ChordQuality::minor7,
        ChordQuality::dominant7};

    std::vector<ChordEvent> events;
    events.reserve(degrees.size());
    for (std::size_t index = 0; index < degrees.size(); ++index) {
        events.push_back(chord_event(Chord{scale_root(key, degrees[index]), qualities[index]}, 1));
    }
    return Progression{key, std::move(events)};
}

auto rhythm_changes_b(const Key &key) -> Progression {
    constexpr std::array<int, 8> degrees{3, 6, 2, 5, 3, 6, 2, 5};
    std::vector<ChordEvent> events;
    events.reserve(degrees.size());
    for (const auto degree : degrees) {
        events.push_back(chord_event(Chord{scale_root(key, degree), ChordQuality::dominant7}, 1));
    }
    return Progression{key, std::move(events)};
}

auto rhythm_changes(const Key &key) -> Progression {
    std::vector<ChordEvent> events;
    const auto append = [&events](const Progression &part) {
        events.insert(events.end(), part.events().begin(), part.events().end());
    };
    append(rhythm_changes_a(key));
    append(rhythm_changes_a(key));
    append(rhythm_changes_b(key));
    append(rhythm_changes_a(key));
    return Progression{key, std::move(events)};
}

} // namespace selfsynth::music::jazz
