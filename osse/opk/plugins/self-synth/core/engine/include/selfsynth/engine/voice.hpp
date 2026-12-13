#pragma once

#include "selfsynth/engine/envelope.hpp"
#include "selfsynth/engine/filter.hpp"
#include "selfsynth/engine/ladder.hpp"
#include "selfsynth/engine/modulation.hpp"
#include "selfsynth/engine/oscillator.hpp"
#include "selfsynth/engine/part.hpp"
#include "selfsynth/engine/sample_player.hpp"
#include "selfsynth/engine/types.hpp"
#include "selfsynth/engine/wavetable.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace selfsynth::engine {

/// One polyphonic voice built only from engine primitives. Every part-specific
/// decision (waveform, unison, envelope, drive) arrives as a `PartTone`, so
/// replacing a sound never requires new DSP — only a different tone.
class SynthVoice {
  public:
    void prepare(double sample_rate, std::uint64_t seed) noexcept;

    /// Applies a tone immediately. Safe to call while the voice is sounding:
    /// timbre, filter and envelope times follow, phase does not restart.
    void set_tone(const PartTone &tone) noexcept;
    void set_part(PartId part) noexcept { part_ = part; }

    /// Per-layer trim. Neutral values (gain 1, pan 0, detune 0) render exactly
    /// as a single-layer voice, so the factory patch stays bit-identical.
    void set_layer(int index, double gain, double pan, double detune_cents) noexcept;

    /// The MIDI note as played, before the tone's octave or a layer's transpose.
    /// `note_off` matches on this so a transposed layer still releases.
    void set_source_note(int midi) noexcept { source_note_ = midi; }
    [[nodiscard]] auto source_note() const noexcept -> int { return source_note_; }
    [[nodiscard]] auto layer_index() const noexcept -> int { return layer_index_; }
    [[nodiscard]] auto layer_gain() const noexcept -> double { return layer_gain_; }

    void note_on(double midi, float velocity) noexcept;
    void note_off() noexcept;
    void kill() noexcept;

    [[nodiscard]] auto active() const noexcept -> bool { return active_; }
    [[nodiscard]] auto midi_note() const noexcept -> double { return midi_note_; }
    [[nodiscard]] auto part() const noexcept -> PartId { return part_; }
    [[nodiscard]] auto envelope_level() const noexcept -> double { return envelope_.level(); }

    /// Monotonic allocation stamp used for deterministic voice stealing.
    void set_started_at(std::uint64_t stamp) noexcept { started_at_ = stamp; }
    [[nodiscard]] auto started_at() const noexcept -> std::uint64_t { return started_at_; }

    /// Adds this voice into a stereo part bus.
    void render(Sample *left, Sample *right, int frames) noexcept;

    /// Provides access to the internal SamplePlayer for off-thread loading.
    [[nodiscard]] auto sample_player() noexcept -> SamplePlayer & { return sample_player_; }

  private:
    struct StereoPair {
        Sample left{0.0F};
        Sample right{0.0F};
    };

    [[nodiscard]] auto next_pair(double envelope_level) noexcept -> StereoPair;
    void pluck_excite() noexcept;
    [[nodiscard]] auto pluck_next() noexcept -> double;
    [[nodiscard]] auto pluck_next_bowed(double bow_pressure,
                                        double envelope_level) noexcept -> double;

    double sample_rate_{default_sample_rate};
    double midi_note_{60.0};
    double base_frequency_{261.625565};
    float velocity_{1.0F};
    PartId part_{PartId::pad};
    PartTone tone_{};
    bool active_{false};
    std::uint64_t started_at_{0};

    /// Layer trim. Defaults are exactly neutral; the render path multiplies by
    /// these, so 1.0 / 1.0 leaves the single-layer signal untouched.
    int layer_index_{0};
    int source_note_{60};
    double layer_gain_{1.0};
    double layer_left_{1.0};
    double layer_right_{1.0};
    double layer_detune_cents_{0.0};

    Oscillator oscillator_l_;
    Oscillator oscillator_r_;
    Oscillator sub_;
    Oscillator modulator_;
    /// DX7-style stack: 0→1, 2→3, 4→5, feedback into operator 0.
    std::array<Oscillator, 6> dx_ops_{};
    WavetableOscillator wavetable_a_;
    WavetableOscillator wavetable_b_;
    double dx_feedback_{0.0};
    Lfo lfo_;
    Drift drift_;
    StateVariableFilter filter_l_;
    StateVariableFilter filter_r_;
    LadderFilter ladder_l_;
    LadderFilter ladder_r_;
    AdsrEnvelope envelope_;

    double cutoff_hz_{2400.0};
    double spread_left_{0.75};
    double spread_right_{0.25};

    /// Karplus-Strong state. Fixed storage: no allocation on note-on.
    static constexpr std::size_t pluck_buffer_size = 2048;
    std::array<double, pluck_buffer_size> pluck_buffer_{};
    std::size_t pluck_index_{0};
    std::size_t pluck_length_{148};
    double pluck_damping_{0.996};
    double pluck_brightness_{0.5};
    int pluck_silence_{0};

    /// Extended Karplus-Strong: stiffness allpass (Jaffe-Smith bowed model).
    double bow_allpass_state_{0.0};
    /// Body resonance biquad state (low-shelf at ~200 Hz, notch at ~2 kHz).
    double body_bq_x1_{0.0};
    double body_bq_x2_{0.0};
    double body_bq_y1_{0.0};
    double body_bq_y2_{0.0};

    /// One-shot sample playback slot (populated off-thread via SamplePlayer::load).
    SamplePlayer sample_player_;
};

} // namespace selfsynth::engine
