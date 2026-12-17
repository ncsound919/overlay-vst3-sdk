#pragma once

#include "selfsynth/music/progression.hpp"
#include "selfsynth/music/style.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace selfsynth::music {

/// The parts an arrangement writes for. The engine maps these to its own parts.
enum class ArrangementPart : std::uint8_t {
    pad = 0,
    keys,
    bass,
    lead,
    guitar,
    strings,
};

enum class DrumVoice : std::uint8_t {
    kick = 0,
    snare,
    hat,
    clap,
};

/// One note on the 16th grid. `step` is 0..15 within the bar.
struct NoteHit {
    ArrangementPart part{ArrangementPart::pad};
    int midi{60};
    float velocity{0.6F};
    int step{0};
    int length{1};
};

struct DrumHit {
    DrumVoice voice{DrumVoice::kick};
    float velocity{0.8F};
    int step{0};
};

/// Groove controls. Everything is quantised to the 16th grid: `swing` delays
/// off-beat eighths by one step (a 75 % shuffle), `push` moves the last kick of
/// the bar to step 15 so the next bar is anticipated, and `laid_back` moves the
/// backbeat a 16th late.
struct Groove {
    int swing{0};     ///< 0 straight, 1 shuffle
    int push{0};      ///< 1 anticipate the next bar
    int laid_back{0}; ///< 1 delay the backbeat
};

/// A fixed-capacity bar. The generator writes into these arrays and the audio
/// thread only reads them, so building a bar never allocates.
class BarArrangement {
  public:
    static constexpr int max_notes = 64;
    static constexpr int max_drums = 32;

    void clear() noexcept {
        note_count_ = 0;
        drum_count_ = 0;
    }

    void add_note(ArrangementPart part, int midi, float velocity, int step, int length) noexcept;
    void add_drum(DrumVoice voice, float velocity, int step) noexcept;

    [[nodiscard]] auto notes() const noexcept -> std::span<const NoteHit> {
        return {notes_.data(), static_cast<std::size_t>(note_count_)};
    }
    [[nodiscard]] auto drums() const noexcept -> std::span<const DrumHit> {
        return {drums_.data(), static_cast<std::size_t>(drum_count_)};
    }
    [[nodiscard]] auto empty() const noexcept -> bool { return note_count_ == 0; }

  private:
    std::array<NoteHit, max_notes> notes_{};
    std::array<DrumHit, max_drums> drums_{};
    int note_count_{0};
    int drum_count_{0};
};

/// Turns a chord (and the chord that follows it) into one bar for every part.
///
/// Musical content, all deterministic from the chord, the bar index and `groove`:
/// - the pad and strings sustain close and upper voicings;
/// - keys comp on the off-beat, bass walks root → fifth → octave → approach;
/// - the lead plays a three-bar motif, sequenced onto chord tones, with a
///   chromatic approach into the next chord root;
/// - the guitar arpeggiates the voicing in sixteenths, its pattern rotating per
///   bar so a loop does not sound copy-pasted;
/// - drums use four kick patterns rotating by bar, a backbeat, ghost snares and
///   accented hats.
///
/// `next` may be null on the last bar; the approach then targets the dominant.
/// `key`, when supplied, keeps the bass approach inside the scale; pass nullptr
/// for callers that only have chord data.
[[nodiscard]] auto arrange_bar(const ChordEvent &current, const ChordEvent *next, int bar_index,
                               Groove groove, const Key *key = nullptr) noexcept -> BarArrangement;

/// High-level controls for the style-aware arranger. `energy` decides which
/// layers enter, `density` how many chord tones each layer uses, and
/// `syncopation_target` which comping/arpeggio bank is selected. A negative
/// target means "use the style profile's value".
struct ArrangementOptions {
    PlayStyle style{PlayStyle::straight};
    int energy{50};
    int density{50};
    int syncopation_target{-1};
    int phrase_bars{4};
    VoicingStyle pad_voicing{VoicingStyle::open};
    VoicingStyle strings_voicing{VoicingStyle::open};
    VoicingStyle keys_voicing{VoicingStyle::close};
    VoicingStyle guitar_voicing{VoicingStyle::close};
};

/// Builds options from a style's authored profile, including its density,
/// syncopation target and characteristic voicing families.
[[nodiscard]] auto arrangement_options(PlayStyle style) noexcept -> ArrangementOptions;

/// Style-aware counterpart to `arrange_bar`. It never allocates, so callers
/// that later move it onto the audio thread keep the existing render contract.
/// The legacy function stays untouched for current hosts and golden fixtures.
[[nodiscard]] auto arrange_bar_styled(const ChordEvent &current, const ChordEvent *next,
                                      int bar_index, const ArrangementOptions &options,
                                      const Key *key = nullptr) noexcept -> BarArrangement;

} // namespace selfsynth::music
