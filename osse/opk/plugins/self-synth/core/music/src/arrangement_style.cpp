#include "selfsynth/music/arrangement.hpp"

#include "selfsynth/music/motif.hpp"
#include "selfsynth/music/style.hpp"
#include "selfsynth/music/theory.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>

namespace selfsynth::music {
namespace {

constexpr int steps_per_bar = 16;

struct ToneSet {
    std::array<int, 8> midi{};
    int count{0};
};

struct MotifSpec {
    std::array<MotifEvent, 5> events;
    int count {};
};

constexpr std::array<MotifSpec, 4> motif_specs{{
    MotifSpec{{{MotifEvent{0, 2, 2, 0.60F}, MotifEvent{3, 1, 2, 0.55F}, MotifEvent{6, 3, 2, 0.52F},
                MotifEvent{10, 2, 2, 0.50F}, MotifEvent{14, 1, 2, 0.48F}}},
              5},
    MotifSpec{{{MotifEvent{2, 3, 2, 0.58F}, MotifEvent{5, 2, 2, 0.53F}, MotifEvent{8, 3, 2, 0.52F},
                MotifEvent{12, 1, 2, 0.50F}, MotifEvent{14, 2, 2, 0.48F}}},
              5},
    MotifSpec{{{MotifEvent{0, 1, 2, 0.60F}, MotifEvent{2, 2, 2, 0.54F}, MotifEvent{7, 0, 2, 0.52F},
                MotifEvent{11, 3, 2, 0.50F}, MotifEvent{14, 2, 2, 0.48F}}},
              5},
    MotifSpec{{{MotifEvent{0, 2, 1, 0.60F}, MotifEvent{4, 3, 1, 0.54F}, MotifEvent{7, 1, 1, 0.52F},
                MotifEvent{10, 2, 1, 0.50F}, MotifEvent{13, 0, 1, 0.48F}}},
              5},
}};

auto clamp_velocity(float value) noexcept -> float {
    return std::clamp(value, 0.05F, 1.0F);
}

auto swung_step(int step, const Groove &groove) noexcept -> int {
    if (groove.swing != 0 && step % 4 == 2) {
        return std::min(steps_per_bar - 1, step + 1);
    }
    return step;
}

auto next_root(const ChordEvent &current, const ChordEvent *next) noexcept -> int {
    if (next != nullptr) {
        return static_cast<int>(next->chord.root());
    }
    return (static_cast<int>(current.chord.root()) + 7) % 12;
}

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

auto lead_register(int midi) noexcept -> int {
    while (midi > 84) {
        midi -= 12;
    }
    while (midi < 67) {
        midi += 12;
    }
    return midi;
}

auto normalise_tones(ToneSet tones) noexcept -> ToneSet {
    const auto count = std::clamp(tones.count, 0, static_cast<int>(tones.midi.size()));
    for (int i = 1; i < count; ++i) {
        const auto key = tones.midi[static_cast<std::size_t>(i)];
        int j = i - 1;
        while (j >= 0 && tones.midi[static_cast<std::size_t>(j)] > key) {
            tones.midi[static_cast<std::size_t>(j + 1)] = tones.midi[static_cast<std::size_t>(j)];
            --j;
        }
        tones.midi[static_cast<std::size_t>(j + 1)] = key;
    }
    int unique = 0;
    for (int index = 0; index < count; ++index) {
        const auto note = tones.midi[static_cast<std::size_t>(index)];
        if (unique == 0 || tones.midi[static_cast<std::size_t>(unique - 1)] != note) {
            tones.midi[static_cast<std::size_t>(unique)] = note;
            unique += 1;
        }
    }
    tones.count = unique;
    return tones;
}

auto base_tones(const ChordEvent &event, int lowest_midi, int highest_midi) noexcept -> ToneSet {
    ToneSet result;
    if (event.voicing.has_value()) {
        for (const auto &note : event.voicing->notes()) {
            if (result.count >= static_cast<int>(result.midi.size())) {
                break;
            }
            if (note.midi() < lowest_midi || note.midi() > highest_midi) {
                continue;
            }
            result.midi[static_cast<std::size_t>(result.count)] = note.midi();
            result.count += 1;
        }
    }

    if (result.count == 0) {
        const auto root = static_cast<int>(event.chord.root());
        for (const auto interval : chord_intervals(event.chord.quality())) {
            if (result.count >= static_cast<int>(result.midi.size())) {
                break;
            }
            auto midi = 60 + root + interval;
            while (midi > highest_midi) {
                midi -= 12;
            }
            while (midi < lowest_midi) {
                midi += 12;
            }
            if (midi < lowest_midi || midi > highest_midi) {
                continue;
            }
            result.midi[static_cast<std::size_t>(result.count)] = midi;
            result.count += 1;
        }
    }

    if (result.count == 0) {
        auto midi = 60 + static_cast<int>(event.chord.root());
        while (midi > highest_midi) {
            midi -= 12;
        }
        while (midi < lowest_midi) {
            midi += 12;
        }
        result.midi[0] = midi;
        result.count = 1;
    }

    return normalise_tones(result);
}

auto apply_voicing_style(ToneSet base, VoicingStyle style, PitchClass root, int lowest_midi,
                         int highest_midi) noexcept -> ToneSet {
    base = normalise_tones(base);
    if (style == VoicingStyle::close || base.count < 2) {
        return base;
    }

    auto candidate = base;
    switch (style) {
    case VoicingStyle::close:
        return base;
    case VoicingStyle::open:
        for (int index = 1; index < candidate.count; index += 2) {
            const auto moved = candidate.midi[static_cast<std::size_t>(index)] + 12;
            if (moved > highest_midi) {
                return base;
            }
            candidate.midi[static_cast<std::size_t>(index)] = moved;
        }
        break;
    case VoicingStyle::drop2: {
        if (candidate.count < 2) {
            return base;
        }
        const auto index = candidate.count - 2;
        const auto moved = candidate.midi[static_cast<std::size_t>(index)] - 12;
        if (moved < lowest_midi) {
            return base;
        }
        candidate.midi[static_cast<std::size_t>(index)] = moved;
        break;
    }
    case VoicingStyle::drop3: {
        if (candidate.count < 3) {
            return base;
        }
        const auto index = candidate.count - 3;
        const auto moved = candidate.midi[static_cast<std::size_t>(index)] - 12;
        if (moved < lowest_midi) {
            return base;
        }
        candidate.midi[static_cast<std::size_t>(index)] = moved;
        break;
    }
    case VoicingStyle::rootless: {
        int kept = 0;
        for (int index = 0; index < candidate.count; ++index) {
            const auto midi = candidate.midi[static_cast<std::size_t>(index)];
            const auto pitch = static_cast<PitchClass>(((midi % 12) + 12) % 12);
            if (pitch == root) {
                continue;
            }
            candidate.midi[static_cast<std::size_t>(kept)] = midi;
            kept += 1;
        }
        candidate.count = kept;
        if (candidate.count < 2) {
            return base;
        }
        break;
    }
    }

    candidate = normalise_tones(candidate);
    if (candidate.count < 2 || candidate.midi[0] < lowest_midi ||
        candidate.midi[static_cast<std::size_t>(candidate.count - 1)] > highest_midi ||
        candidate.midi[static_cast<std::size_t>(candidate.count - 1)] - candidate.midi[0] > 24) {
        return base;
    }
    return candidate;
}

auto styled_tones(const ChordEvent &event, VoicingStyle style, int lowest_midi,
                  int highest_midi) noexcept -> ToneSet {
    auto result = base_tones(event, lowest_midi, highest_midi);
    return apply_voicing_style(result, style, event.chord.root(), lowest_midi, highest_midi);
}

auto tone_limit(const ToneSet &tones, int density) noexcept -> int {
    if (tones.count <= 2) {
        return tones.count;
    }
    const auto limit = 2 + (density * (tones.count - 2)) / 100;
    return std::clamp(limit, 2, tones.count);
}

void add_tones(BarArrangement &bar, ArrangementPart part, const ToneSet &tones, int limit, int step,
               float velocity, int length) noexcept {
    for (int index = 0; index < limit && index < tones.count; ++index) {
        bar.add_note(part, tones.midi[static_cast<std::size_t>(index)], velocity, step, length);
    }
}

auto motif_for_bar(int bar_index) noexcept -> Motif {
    const auto spec = motif_specs[static_cast<std::size_t>(bar_index) % motif_specs.size()];
    const auto motif = Motif::from_events(
        std::span<const MotifEvent>{spec.events.data(), static_cast<std::size_t>(spec.count)});
    return motif.value_or(Motif{});
}

auto drum_velocity(float base, float scale) noexcept -> float {
    return clamp_velocity(base * scale);
}

} // namespace

auto arrangement_options(PlayStyle style) noexcept -> ArrangementOptions {
    const auto profile = style_profile(style);
    ArrangementOptions options;
    options.style = style;
    options.density = profile.density;
    options.syncopation_target = profile.syncopation;
    options.pad_voicing = VoicingStyle::open;
    options.strings_voicing = VoicingStyle::open;
    options.keys_voicing = VoicingStyle::close;
    options.guitar_voicing = VoicingStyle::close;

    switch (style) {
    case PlayStyle::straight:
        options.keys_voicing = VoicingStyle::close;
        break;
    case PlayStyle::swing:
    case PlayStyle::shuffle:
        options.keys_voicing = VoicingStyle::drop2;
        break;
    case PlayStyle::laid_back:
        options.keys_voicing = VoicingStyle::drop2;
        break;
    case PlayStyle::pushed:
        options.keys_voicing = VoicingStyle::drop2;
        break;
    case PlayStyle::dilla:
        options.keys_voicing = VoicingStyle::rootless;
        break;
    case PlayStyle::trap:
        options.keys_voicing = VoicingStyle::close;
        options.guitar_voicing = VoicingStyle::rootless;
        break;
    case PlayStyle::half_time:
        options.keys_voicing = VoicingStyle::drop3;
        break;
    }
    return options;
}

auto arrange_bar_styled(const ChordEvent &current, const ChordEvent *next, int bar_index,
                        const ArrangementOptions &options,
                        const Key *key) noexcept -> BarArrangement {
    BarArrangement bar;
    const auto profile = style_profile(options.style);
    const auto energy = std::clamp(options.energy, 0, 100);
    const auto density = std::clamp(options.density, 0, 100);
    const auto target = std::clamp(
        options.syncopation_target >= 0 ? options.syncopation_target : profile.syncopation, 0, 100);
    const auto phrase_bars = std::clamp(options.phrase_bars, 1, 8);
    const auto safe_bar = std::max(0, bar_index);
    const auto groove = Groove{profile.swing, profile.push, profile.laid_back};
    const auto energy_scale = 0.72F + static_cast<float>(energy) * 0.0028F;

    const auto pad = styled_tones(current, options.pad_voicing, 48, 78);
    const auto strings = styled_tones(current, options.strings_voicing, 60, 88);
    const auto keys = styled_tones(current, options.keys_voicing, 60, 84);
    const auto guitar = styled_tones(current, options.guitar_voicing, 60, 84);
    if (pad.count == 0) {
        return bar;
    }

    const auto pad_limit = tone_limit(pad, density);
    const auto strings_limit = tone_limit(strings, density);
    const auto keys_limit = tone_limit(keys, density);
    const auto guitar_limit = tone_limit(guitar, density);

    add_tones(bar, ArrangementPart::pad, pad, pad_limit, 0, clamp_velocity(0.40F * energy_scale),
              16);
    if (energy >= 35 && strings.count > 0) {
        add_tones(bar, ArrangementPart::strings, strings, strings_limit, 0,
                  clamp_velocity(0.25F * energy_scale), 16);
    }

    if (energy >= 20 && keys.count > 0) {
        constexpr std::array<int, 5> high_steps{0, 3, 7, 10, 14};
        constexpr std::array<int, 3> mid_steps{0, 6, 10};
        constexpr std::array<int, 2> low_steps{0, 8};
        const int *steps = low_steps.data();
        std::size_t step_count = low_steps.size();
        if (target >= 70) {
            steps = high_steps.data();
            step_count = high_steps.size();
        } else if (target >= 45) {
            steps = mid_steps.data();
            step_count = mid_steps.size();
        }

        for (std::size_t index = 0; index < step_count; ++index) {
            if (density < 35 && step_count > 2 && index + 1 == step_count) {
                continue;
            }
            const auto step = swung_step(steps[index], groove);
            add_tones(bar, ArrangementPart::keys, keys, keys_limit, step,
                      clamp_velocity((index == 0 ? 0.58F : 0.42F) * energy_scale), 2);
        }
    }

    if (energy < 10) {
        return bar;
    }

    const auto chord_root = static_cast<int>(current.chord.root());
    const auto bass_pitch =
        static_cast<int>(current.chord.slash_bass().value_or(current.chord.root()));
    const auto bass_root = 36 + bass_pitch;
    const auto fifth =
        current.chord.has_slash_bass()
            ? (36 + chord_root + (chord_root < bass_pitch ? 12 : 0))
            : std::max(28, bass_root + chord_fifth_interval(current.chord.quality()));
    const auto octave = bass_root + 12;
    const auto approach_target = 36 + next_root(current, next);
    const auto approach = std::max(28, diatonic_approach(key, approach_target));

    if (target >= 70) {
        bar.add_note(ArrangementPart::bass, bass_root, clamp_velocity(0.92F * energy_scale), 0, 4);
        bar.add_note(ArrangementPart::bass, fifth, clamp_velocity(0.72F * energy_scale), 7, 2);
        bar.add_note(ArrangementPart::bass, octave, clamp_velocity(0.76F * energy_scale), 10, 2);
    } else if (target >= 45) {
        bar.add_note(ArrangementPart::bass, bass_root, clamp_velocity(0.92F * energy_scale), 0, 6);
        bar.add_note(ArrangementPart::bass, fifth, clamp_velocity(0.72F * energy_scale), 8, 2);
        bar.add_note(ArrangementPart::bass, octave, clamp_velocity(0.76F * energy_scale), 12, 2);
    } else {
        bar.add_note(ArrangementPart::bass, bass_root, clamp_velocity(0.92F * energy_scale), 0, 7);
        bar.add_note(ArrangementPart::bass, fifth, clamp_velocity(0.72F * energy_scale), 8, 3);
        bar.add_note(ArrangementPart::bass, octave, clamp_velocity(0.76F * energy_scale), 12, 2);
    }
    bar.add_note(ArrangementPart::bass, approach, clamp_velocity(0.64F * energy_scale), 14, 2);

    if (energy >= 45) {
        auto motif = motif_for_bar(safe_bar);
        if (!motif.empty()) {
            if (options.style == PlayStyle::dilla || options.style == PlayStyle::trap ||
                options.style == PlayStyle::pushed) {
                motif = transform_motif(motif, MotifTransform::retrograde);
            } else if (safe_bar % phrase_bars == phrase_bars - 1) {
                motif = transform_motif(motif, MotifTransform::retrograde);
            }

            const auto events = motif.events();
            auto note_count = events.size();
            if (safe_bar % phrase_bars == phrase_bars - 1) {
                note_count = std::min<std::size_t>(note_count, 3);
            }

            const auto &source = keys.count > 0 ? keys : pad;
            const auto source_count = std::max(1, source.count);
            for (std::size_t index = 0; index < note_count; ++index) {
                const auto &event = events[index];
                const auto degree = ((event.degree % source_count) + source_count) % source_count;
                const auto note = lead_register(source.midi[static_cast<std::size_t>(degree)] + 12);
                const auto step = swung_step(event.step, groove);
                const auto velocity =
                    index == 0 ? 0.62F : static_cast<float>(0.48F + profile.accent * 0.0015F);
                bar.add_note(ArrangementPart::lead, note, clamp_velocity(velocity * energy_scale),
                             step, std::clamp(event.length, 1, 3));
            }
        }
    }

    if (energy >= 55 && guitar.count > 0) {
        constexpr std::array<int, 7> high_steps{0, 2, 3, 6, 8, 11, 14};
        constexpr std::array<int, 6> mid_steps{0, 2, 4, 6, 8, 10};
        constexpr std::array<int, 4> low_steps{0, 2, 4, 6};
        const int *steps = low_steps.data();
        std::size_t step_count = low_steps.size();
        if (target >= 65) {
            steps = high_steps.data();
            step_count = high_steps.size();
        } else if (target >= 45) {
            steps = mid_steps.data();
            step_count = mid_steps.size();
        }

        for (std::size_t index = 0; index < step_count; ++index) {
            const auto degree = static_cast<int>(index) % guitar_limit;
            const auto note = guitar.midi[static_cast<std::size_t>(degree)];
            const auto step = swung_step(steps[index], groove);
            bar.add_note(ArrangementPart::guitar, note,
                         clamp_velocity((index == 0 ? 0.54F : 0.38F) * energy_scale), step, 2);
        }
    }

    if (energy < 20) {
        return bar;
    }

    const auto backbeat = profile.laid_back != 0 ? 13 : 12;
    const auto two = profile.laid_back != 0 ? 5 : 4;

    switch (options.style) {
    case PlayStyle::straight:
        bar.add_drum(DrumVoice::kick, drum_velocity(0.95F, energy_scale), 0);
        bar.add_drum(DrumVoice::kick, drum_velocity(0.76F, energy_scale), 8);
        bar.add_drum(DrumVoice::kick, drum_velocity(0.76F, energy_scale), 14);
        bar.add_drum(DrumVoice::snare, drum_velocity(0.88F, energy_scale), two);
        bar.add_drum(DrumVoice::snare, drum_velocity(0.92F, energy_scale), backbeat);
        break;
    case PlayStyle::swing:
    case PlayStyle::shuffle:
        bar.add_drum(DrumVoice::kick, drum_velocity(0.95F, energy_scale), 0);
        bar.add_drum(DrumVoice::kick, drum_velocity(0.76F, energy_scale), 7);
        bar.add_drum(DrumVoice::kick, drum_velocity(0.76F, energy_scale), 14);
        bar.add_drum(DrumVoice::snare, drum_velocity(0.88F, energy_scale), two);
        bar.add_drum(DrumVoice::snare, drum_velocity(0.92F, energy_scale), backbeat);
        break;
    case PlayStyle::laid_back:
        bar.add_drum(DrumVoice::kick, drum_velocity(0.95F, energy_scale), 0);
        bar.add_drum(DrumVoice::kick, drum_velocity(0.76F, energy_scale), 8);
        bar.add_drum(DrumVoice::kick, drum_velocity(0.76F, energy_scale), 14);
        bar.add_drum(DrumVoice::snare, drum_velocity(0.88F, energy_scale), two);
        bar.add_drum(DrumVoice::snare, drum_velocity(0.92F, energy_scale), backbeat);
        break;
    case PlayStyle::pushed:
        bar.add_drum(DrumVoice::kick, drum_velocity(0.95F, energy_scale), 0);
        bar.add_drum(DrumVoice::kick, drum_velocity(0.76F, energy_scale), 8);
        bar.add_drum(DrumVoice::kick, drum_velocity(0.68F, energy_scale), 15);
        bar.add_drum(DrumVoice::snare, drum_velocity(0.88F, energy_scale), two);
        bar.add_drum(DrumVoice::snare, drum_velocity(0.92F, energy_scale), backbeat);
        break;
    case PlayStyle::dilla:
        for (const auto step : {0, 3, 7, 10, 14}) {
            bar.add_drum(DrumVoice::kick, drum_velocity(step == 0 ? 0.95F : 0.70F, energy_scale),
                         step);
        }
        bar.add_drum(DrumVoice::snare, drum_velocity(0.88F, energy_scale), two);
        bar.add_drum(DrumVoice::snare, drum_velocity(0.92F, energy_scale), backbeat);
        break;
    case PlayStyle::trap:
        for (const auto step : {0, 6, 10, 14}) {
            bar.add_drum(DrumVoice::kick, drum_velocity(step == 0 ? 0.98F : 0.72F, energy_scale),
                         step);
        }
        bar.add_drum(DrumVoice::snare, drum_velocity(0.92F, energy_scale), 8);
        break;
    case PlayStyle::half_time:
        bar.add_drum(DrumVoice::kick, drum_velocity(0.95F, energy_scale), 0);
        bar.add_drum(DrumVoice::kick, drum_velocity(0.70F, energy_scale), 8);
        bar.add_drum(DrumVoice::snare, drum_velocity(0.92F, energy_scale), 8);
        break;
    }

    if (profile.push != 0 && options.style != PlayStyle::pushed) {
        bar.add_drum(DrumVoice::kick, drum_velocity(0.54F, energy_scale), 15);
    }
    if (profile.ghost >= 30) {
        bar.add_drum(DrumVoice::snare, drum_velocity(0.16F, energy_scale), 6);
        bar.add_drum(DrumVoice::snare, drum_velocity(0.14F, energy_scale), 14);
    }
    if (safe_bar % phrase_bars == phrase_bars - 1) {
        bar.add_drum(DrumVoice::snare, drum_velocity(0.42F, energy_scale), 13);
        bar.add_drum(DrumVoice::snare, drum_velocity(0.48F, energy_scale), 14);
        bar.add_drum(DrumVoice::snare, drum_velocity(0.54F, energy_scale), 15);
    }
    if (energy >= 65 && safe_bar >= 4) {
        bar.add_drum(DrumVoice::clap, drum_velocity(0.50F, energy_scale), backbeat);
    }

    if (options.style == PlayStyle::dilla) {
        for (const auto step : {0, 2, 3, 6, 8, 10, 11, 14}) {
            bar.add_drum(DrumVoice::hat, drum_velocity(step % 4 == 0 ? 0.46F : 0.26F, energy_scale),
                         step);
        }
    } else if (options.style == PlayStyle::trap) {
        for (int step = 0; step < steps_per_bar; ++step) {
            bar.add_drum(DrumVoice::hat, drum_velocity(step % 4 == 0 ? 0.44F : 0.24F, energy_scale),
                         step);
        }
    } else {
        for (int step = 0; step < steps_per_bar; step += 2) {
            const auto accent = step % 4 == 0;
            bar.add_drum(DrumVoice::hat, drum_velocity(accent ? 0.46F : 0.26F, energy_scale),
                         swung_step(step, groove));
        }
    }

    return bar;
}

} // namespace selfsynth::music
