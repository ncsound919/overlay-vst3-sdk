#pragma once

#include "selfsynth/engine/filter.hpp"
#include "selfsynth/engine/oscillator.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace selfsynth::engine {

/// Voice architecture a part renders with. Packs pick from these primitives;
/// they never supply samples or product models.
enum class VoiceKind : std::uint8_t {
    analog = 0,
    fm,
    chip,
    /// Karplus-Strong plucked string: a noise burst into a damped delay line.
    /// Used by guitar and pizzicato; no samples, no wavetables.
    pluck,
    /// Six-operator FM in a stacked DX7-style algorithm (Dexed lineage).
    /// Original DSP written against the engine's oscillator primitives.
    dx6,
    /// Two wavetable oscillators plus sub through the state-variable filter
    /// (Helm lineage). Tables are generated, never sampled.
    wavetable,
    /// Extended Karplus-Strong with Jaffe-Smith bowing excitation: a
    /// continuously-bowed delay line with stiffness allpass and body biquad.
    /// Sustains for as long as `bow_pressure` > 0 (env-controlled).
    bowed,
    /// One-shot PCM sample playback via SamplePlayer. The source audio is
    /// loaded off the audio thread; note-on starts playback from the top.
    oneshot,
};

/// Whole-instrument voice architecture. `native` uses each sound's own tone;
/// the two models re-voice every synth part. Drums keep their kit either way.
enum class SynthEngine : std::uint8_t {
    native = 0,
    dexed,
    helm,
};

[[nodiscard]] constexpr auto engine_name(SynthEngine engine) noexcept -> std::string_view {
    switch (engine) {
    case SynthEngine::native:
        return "native";
    case SynthEngine::dexed:
        return "dexed";
    case SynthEngine::helm:
        return "helm";
    }
    return "native";
}

[[nodiscard]] constexpr auto
parse_engine(std::string_view name) noexcept -> std::optional<SynthEngine> {
    if (name == "dexed") {
        return SynthEngine::dexed;
    }
    if (name == "helm") {
        return SynthEngine::helm;
    }
    if (name == "native") {
        return SynthEngine::native;
    }
    return std::nullopt;
}

/// The fixed musical parts of a generated arrangement. Each part owns one mixer
/// channel, so a single sound can be replaced without touching the others.
enum class PartId : std::uint8_t {
    pad = 0,
    keys,
    bass,
    lead,
    drums,
    guitar,
    strings,
};

inline constexpr int part_count = 7;
inline constexpr std::array<PartId, part_count> all_parts{
    PartId::pad,   PartId::keys,   PartId::bass,   PartId::lead,
    PartId::drums, PartId::guitar, PartId::strings};

[[nodiscard]] constexpr auto part_name(PartId part) noexcept -> std::string_view {
    switch (part) {
    case PartId::pad:
        return "pad";
    case PartId::keys:
        return "keys";
    case PartId::bass:
        return "bass";
    case PartId::lead:
        return "lead";
    case PartId::drums:
        return "drums";
    case PartId::guitar:
        return "guitar";
    case PartId::strings:
        return "strings";
    }
    return "pad";
}

[[nodiscard]] auto parse_part(std::string_view name) noexcept -> std::optional<PartId>;

/// Everything that gives a part its sound. Plain data: safe to hand across
/// threads, and applied to a voice without allocating.
struct PartTone {
    VoiceKind kind{VoiceKind::analog};
    Waveform waveform{Waveform::saw};
    int octave{0};
    double unison_cents{8.0};
    double unison_spread{0.6};
    double sub_level{0.22};
    double cutoff_hz{2400.0};
    double resonance{0.18};
    double env_amount_hz{1400.0};
    double attack{0.02};
    double decay{0.30};
    double sustain{0.80};
    double release{0.50};
    double pulse_width{0.5};
    double drive{1.2};
    double level{0.80};
    double reverb_send{0.30};
    double fm_ratio{2.0};
    /// Bowed-string sustain level: 0 = plucked, 1 = fully bowed. Only used
    /// by VoiceKind::bowed; ignored by all other kinds.
    double bow_pressure{0.0};
    /// Which resonant filter renders the tone. The state-variable filter is
    /// the factory sound; the ladder is the opt-in vintage low-pass with drive.
    FilterModel filter_model{FilterModel::state_variable};

    friend auto operator==(const PartTone &, const PartTone &) noexcept -> bool = default;
};

/// Hard ceiling on how many voices one part can stack per note. One primary
/// sound plus three overlays: enough for a pad bed, an octave shimmer and a
/// transient layer without turning every note into a voice-pool crisis.
inline constexpr int max_layers_per_part = 4;

/// One stacked voice on a part. `tone` is the resolved sound; the trim fields
/// are per-layer so a pad can sit wide and quiet under a bright, centred bell.
struct LayerSpec {
    PartTone tone{};
    double gain{1.0};
    double pan{0.0};
    /// Extra transposition in semitones on top of the tone's own octave.
    int transpose{0};
    /// Fine offset in cents; +12 is an octave, +0.1 is beating.
    double detune_cents{0.0};
    bool enabled{false};
    /// Catalogue id this layer was resolved from. Packs and the bridge use it
    /// to name the stack; a custom tone installed without an id leaves it empty.
    /// Always points at static catalogue storage, never at transient text.
    std::string_view sound_id{};

    friend auto operator==(const LayerSpec &, const LayerSpec &) noexcept -> bool = default;
};

/// The complete stack installed on a part. `count` is authoritative: layers
/// past it are ignored, so a half-written overlay can never sound.
struct PartLayerSet {
    std::array<LayerSpec, max_layers_per_part> layers{};
    int count{1};

    friend auto operator==(const PartLayerSet &, const PartLayerSet &) noexcept -> bool = default;
};

/// One replaceable sound: the id the bridge and the packs use, a human label for
/// the mixer, and the tone it installs on the part.
struct SoundDescriptor {
    std::string_view id;
    std::string_view label;
    PartTone tone;
};

inline constexpr int sounds_per_part = 3;

/// Three sounds per part. Emulations described by their character only — no
/// product names, no sampled material.
inline constexpr std::array<SoundDescriptor, part_count * sounds_per_part> sound_catalog{{
    {"pad_velvet",
     "Velvet Analog",
     {.kind = VoiceKind::analog,
      .waveform = Waveform::saw,
      .octave = 0,
      .unison_cents = 16.0,
      .unison_spread = 0.9,
      .sub_level = 0.20,
      .cutoff_hz = 2100.0,
      .resonance = 0.16,
      .env_amount_hz = 1500.0,
      .attack = 0.55,
      .decay = 0.70,
      .sustain = 0.86,
      .release = 1.10,
      .pulse_width = 0.5,
      .drive = 1.10,
      .level = 0.72,
      .reverb_send = 0.42,
      .fm_ratio = 2.0}},
    {"pad_air",
     "Air Choir",
     {.kind = VoiceKind::analog,
      .waveform = Waveform::triangle,
      .octave = 0,
      .unison_cents = 22.0,
      .unison_spread = 1.0,
      .sub_level = 0.12,
      .cutoff_hz = 1600.0,
      .resonance = 0.10,
      .env_amount_hz = 900.0,
      .attack = 0.90,
      .decay = 1.20,
      .sustain = 0.90,
      .release = 1.80,
      .pulse_width = 0.5,
      .drive = 0.90,
      .level = 0.66,
      .reverb_send = 0.60,
      .fm_ratio = 2.0}},
    {"pad_glass",
     "Glass Strings",
     {.kind = VoiceKind::analog,
      .waveform = Waveform::pulse,
      .octave = 0,
      .unison_cents = 12.0,
      .unison_spread = 0.7,
      .sub_level = 0.10,
      .cutoff_hz = 4200.0,
      .resonance = 0.22,
      .env_amount_hz = 2200.0,
      .attack = 0.30,
      .decay = 0.55,
      .sustain = 0.78,
      .release = 0.85,
      .pulse_width = 0.32,
      .drive = 1.00,
      .level = 0.62,
      .reverb_send = 0.38,
      .fm_ratio = 2.0}},
    {"keys_electric",
     "Electric Keys",
     {.kind = VoiceKind::fm,
      .waveform = Waveform::sine,
      .octave = 0,
      .unison_cents = 4.0,
      .unison_spread = 0.35,
      .sub_level = 0.08,
      .cutoff_hz = 5200.0,
      .resonance = 0.08,
      .env_amount_hz = 2600.0,
      .attack = 0.004,
      .decay = 1.10,
      .sustain = 0.42,
      .release = 0.45,
      .pulse_width = 0.5,
      .drive = 1.05,
      .level = 0.78,
      .reverb_send = 0.24,
      .fm_ratio = 2.0}},
    {"keys_bell",
     "Crystal Bell",
     {.kind = VoiceKind::fm,
      .waveform = Waveform::sine,
      .octave = 1,
      .unison_cents = 2.0,
      .unison_spread = 0.25,
      .sub_level = 0.0,
      .cutoff_hz = 9000.0,
      .resonance = 0.05,
      .env_amount_hz = 2000.0,
      .attack = 0.002,
      .decay = 0.90,
      .sustain = 0.10,
      .release = 0.60,
      .pulse_width = 0.5,
      .drive = 1.00,
      .level = 0.55,
      .reverb_send = 0.45,
      .fm_ratio = 3.5}},
    {"keys_clav",
     "Soft Clav",
     {.kind = VoiceKind::analog,
      .waveform = Waveform::pulse,
      .octave = 0,
      .unison_cents = 3.0,
      .unison_spread = 0.2,
      .sub_level = 0.10,
      .cutoff_hz = 3000.0,
      .resonance = 0.30,
      .env_amount_hz = 3400.0,
      .attack = 0.002,
      .decay = 0.30,
      .sustain = 0.22,
      .release = 0.18,
      .pulse_width = 0.28,
      .drive = 1.20,
      .level = 0.70,
      .reverb_send = 0.16,
      .fm_ratio = 2.0}},
    {"bass_round",
     "Round Mono",
     {.kind = VoiceKind::analog,
      .waveform = Waveform::square,
      .octave = -1,
      .unison_cents = 4.0,
      .unison_spread = 0.15,
      .sub_level = 0.55,
      .cutoff_hz = 900.0,
      .resonance = 0.22,
      .env_amount_hz = 1400.0,
      .attack = 0.006,
      .decay = 0.35,
      .sustain = 0.62,
      .release = 0.16,
      .pulse_width = 0.5,
      .drive = 1.60,
      .level = 0.90,
      .reverb_send = 0.04,
      .fm_ratio = 2.0}},
    {"bass_growl",
     "FM Growl",
     {.kind = VoiceKind::fm,
      .waveform = Waveform::sine,
      .octave = -1,
      .unison_cents = 6.0,
      .unison_spread = 0.1,
      .sub_level = 0.35,
      .cutoff_hz = 1400.0,
      .resonance = 0.26,
      .env_amount_hz = 1800.0,
      .attack = 0.004,
      .decay = 0.28,
      .sustain = 0.50,
      .release = 0.14,
      .pulse_width = 0.5,
      .drive = 1.80,
      .level = 0.86,
      .reverb_send = 0.03,
      .fm_ratio = 1.5}},
    {"bass_sub",
     "Pure Sub",
     {.kind = VoiceKind::analog,
      .waveform = Waveform::sine,
      .octave = -1,
      .unison_cents = 0.0,
      .unison_spread = 0.0,
      .sub_level = 0.25,
      .cutoff_hz = 420.0,
      .resonance = 0.05,
      .env_amount_hz = 300.0,
      .attack = 0.010,
      .decay = 0.40,
      .sustain = 0.80,
      .release = 0.20,
      .pulse_width = 0.5,
      .drive = 1.10,
      .level = 0.95,
      .reverb_send = 0.0,
      .fm_ratio = 2.0}},
    {"lead_chip",
     "Chip Lead",
     {.kind = VoiceKind::chip,
      .waveform = Waveform::pulse,
      .octave = 1,
      .unison_cents = 5.0,
      .unison_spread = 0.45,
      .sub_level = 0.18,
      .cutoff_hz = 7600.0,
      .resonance = 0.10,
      .env_amount_hz = 1800.0,
      .attack = 0.004,
      .decay = 0.22,
      .sustain = 0.55,
      .release = 0.20,
      .pulse_width = 0.25,
      .drive = 1.00,
      .level = 0.58,
      .reverb_send = 0.08,
      .fm_ratio = 2.0}},
    {"lead_brass",
     "Brass Solo",
     {.kind = VoiceKind::analog,
      .waveform = Waveform::saw,
      .octave = 0,
      .unison_cents = 9.0,
      .unison_spread = 0.5,
      .sub_level = 0.16,
      .cutoff_hz = 3400.0,
      .resonance = 0.24,
      .env_amount_hz = 2800.0,
      .attack = 0.045,
      .decay = 0.30,
      .sustain = 0.70,
      .release = 0.35,
      .pulse_width = 0.5,
      .drive = 1.45,
      .level = 0.64,
      .reverb_send = 0.30,
      .fm_ratio = 2.0}},
    {"lead_whistle",
     "Sine Whistle",
     {.kind = VoiceKind::chip,
      .waveform = Waveform::sine,
      .octave = 1,
      .unison_cents = 3.0,
      .unison_spread = 0.3,
      .sub_level = 0.10,
      .cutoff_hz = 9000.0,
      .resonance = 0.04,
      .env_amount_hz = 600.0,
      .attack = 0.030,
      .decay = 0.25,
      .sustain = 0.82,
      .release = 0.40,
      .pulse_width = 0.5,
      .drive = 0.95,
      .level = 0.50,
      .reverb_send = 0.48,
      .fm_ratio = 2.0}},
    {"drums_studio", "Studio Kit", {.kind = VoiceKind::analog, .level = 0.88, .reverb_send = 0.10}},
    {"drums_machine",
     "Machine Kit",
     {.kind = VoiceKind::analog, .level = 0.92, .reverb_send = 0.06}},
    {"drums_tape", "Tape Kit", {.kind = VoiceKind::analog, .level = 0.80, .reverb_send = 0.18}},
    {"guitar_nylon",
     "Nylon Guitar",
     {.kind = VoiceKind::pluck,
      .waveform = Waveform::sine,
      .octave = 0,
      .unison_cents = 3.0,
      .unison_spread = 0.30,
      .sub_level = 0.0,
      .cutoff_hz = 3200.0,
      .resonance = 0.04,
      .env_amount_hz = 0.0,
      .attack = 0.001,
      .decay = 1.60,
      .sustain = 1.0,
      .release = 0.20,
      .pulse_width = 0.5,
      .drive = 1.05,
      .level = 0.62,
      .reverb_send = 0.22,
      .fm_ratio = 2.0}},
    {"guitar_clean",
     "Clean Electric",
     {.kind = VoiceKind::pluck,
      .waveform = Waveform::sine,
      .octave = 0,
      .unison_cents = 6.0,
      .unison_spread = 0.45,
      .sub_level = 0.0,
      .cutoff_hz = 5600.0,
      .resonance = 0.06,
      .env_amount_hz = 0.0,
      .attack = 0.001,
      .decay = 2.60,
      .sustain = 1.0,
      .release = 0.30,
      .pulse_width = 0.5,
      .drive = 1.18,
      .level = 0.56,
      .reverb_send = 0.26,
      .fm_ratio = 2.0}},
    {"guitar_funk",
     "Muted Funk",
     {.kind = VoiceKind::pluck,
      .waveform = Waveform::sine,
      .octave = 0,
      .unison_cents = 2.0,
      .unison_spread = 0.2,
      .sub_level = 0.0,
      .cutoff_hz = 4200.0,
      .resonance = 0.08,
      .env_amount_hz = 0.0,
      .attack = 0.001,
      .decay = 0.42,
      .sustain = 1.0,
      .release = 0.10,
      .pulse_width = 0.5,
      .drive = 1.40,
      .level = 0.68,
      .reverb_send = 0.08,
      .fm_ratio = 2.0}},
    {"strings_ensemble",
     "String Ensemble",
     {.kind = VoiceKind::analog,
      .waveform = Waveform::saw,
      .octave = 0,
      .unison_cents = 26.0,
      .unison_spread = 1.0,
      .sub_level = 0.10,
      .cutoff_hz = 2500.0,
      .resonance = 0.10,
      .env_amount_hz = 1100.0,
      .attack = 0.42,
      .decay = 0.90,
      .sustain = 0.90,
      .release = 1.40,
      .pulse_width = 0.5,
      .drive = 1.05,
      .level = 0.50,
      .reverb_send = 0.52,
      .fm_ratio = 2.0}},
    {"strings_cello",
     "Cello Section",
     {.kind = VoiceKind::analog,
      .waveform = Waveform::saw,
      .octave = -1,
      .unison_cents = 14.0,
      .unison_spread = 0.7,
      .sub_level = 0.16,
      .cutoff_hz = 1500.0,
      .resonance = 0.12,
      .env_amount_hz = 800.0,
      .attack = 0.30,
      .decay = 0.80,
      .sustain = 0.86,
      .release = 1.10,
      .pulse_width = 0.5,
      .drive = 1.10,
      .level = 0.54,
      .reverb_send = 0.40,
      .fm_ratio = 2.0}},
    {"strings_pizz",
     "Pizzicato",
     {.kind = VoiceKind::pluck,
      .waveform = Waveform::sine,
      .octave = 0,
      .unison_cents = 4.0,
      .unison_spread = 0.5,
      .sub_level = 0.0,
      .cutoff_hz = 2800.0,
      .resonance = 0.05,
      .env_amount_hz = 0.0,
      .attack = 0.001,
      .decay = 0.38,
      .sustain = 1.0,
      .release = 0.12,
      .pulse_width = 0.5,
      .drive = 1.05,
      .level = 0.58,
      .reverb_send = 0.34,
      .fm_ratio = 2.0}},
}};

// ── Extended voices ──────────────────────────────────────────────────────
inline constexpr std::array<SoundDescriptor, 10> extended_sound_catalog{{
    // Pro chip leads
    {"lead_chip_nes",
     "NES Triangle",
     {.kind = VoiceKind::chip,
      .waveform = Waveform::triangle,
      .octave = 1,
      .unison_cents = 2.0,
      .unison_spread = 0.15,
      .sub_level = 0.08,
      .cutoff_hz = 10000.0,
      .resonance = 0.04,
      .env_amount_hz = 400.0,
      .attack = 0.002,
      .decay = 0.18,
      .sustain = 0.75,
      .release = 0.14,
      .pulse_width = 0.5,
      .drive = 0.90,
      .level = 0.56,
      .reverb_send = 0.22,
      .fm_ratio = 2.0,
      .bow_pressure = 0.0}},
    {"lead_chip_pwm",
     "PWM Chip Sweep",
     {.kind = VoiceKind::chip,
      .waveform = Waveform::pulse,
      .octave = 1,
      .unison_cents = 6.0,
      .unison_spread = 0.55,
      .sub_level = 0.12,
      .cutoff_hz = 8000.0,
      .resonance = 0.08,
      .env_amount_hz = 1200.0,
      .attack = 0.004,
      .decay = 0.26,
      .sustain = 0.60,
      .release = 0.22,
      .pulse_width = 0.18,
      .drive = 0.95,
      .level = 0.54,
      .reverb_send = 0.18,
      .fm_ratio = 2.0,
      .bow_pressure = 0.0}},
    {"bass_chip",
     "Chip Bass",
     {.kind = VoiceKind::chip,
      .waveform = Waveform::square,
      .octave = -1,
      .unison_cents = 3.0,
      .unison_spread = 0.10,
      .sub_level = 0.30,
      .cutoff_hz = 1600.0,
      .resonance = 0.14,
      .env_amount_hz = 1000.0,
      .attack = 0.003,
      .decay = 0.18,
      .sustain = 0.40,
      .release = 0.10,
      .pulse_width = 0.5,
      .drive = 1.20,
      .level = 0.80,
      .reverb_send = 0.04,
      .fm_ratio = 2.0,
      .bow_pressure = 0.0}},

    // Physical string modeling (Jaffe-Smith bowed Karplus-Strong)
    {"strings_bowed",
     "Bowed Strings",
     {.kind = VoiceKind::bowed,
      .waveform = Waveform::sine,
      .octave = 0,
      .unison_cents = 10.0,
      .unison_spread = 0.65,
      .sub_level = 0.08,
      .cutoff_hz = 3200.0,
      .resonance = 0.06,
      .env_amount_hz = 600.0,
      .attack = 0.28,
      .decay = 2.00,
      .sustain = 0.92,
      .release = 0.80,
      .pulse_width = 0.5,
      .drive = 1.08,
      .level = 0.52,
      .reverb_send = 0.46,
      .fm_ratio = 2.0,
      .bow_pressure = 0.82}},
    {"strings_cello_bowed",
     "Solo Cello",
     {.kind = VoiceKind::bowed,
      .waveform = Waveform::sine,
      .octave = -1,
      .unison_cents = 6.0,
      .unison_spread = 0.40,
      .sub_level = 0.14,
      .cutoff_hz = 2000.0,
      .resonance = 0.08,
      .env_amount_hz = 500.0,
      .attack = 0.22,
      .decay = 2.50,
      .sustain = 0.90,
      .release = 0.70,
      .pulse_width = 0.5,
      .drive = 1.12,
      .level = 0.56,
      .reverb_send = 0.38,
      .fm_ratio = 2.0,
      .bow_pressure = 0.76}},

    // Sub bass (enhanced — drives soft-clip for 2nd-harmonic body)
    {"bass_deep",
     "Deep Sub",
     {.kind = VoiceKind::analog,
      .waveform = Waveform::sine,
      .octave = -2,
      .unison_cents = 0.0,
      .unison_spread = 0.0,
      .sub_level = 0.18,
      .cutoff_hz = 300.0,
      .resonance = 0.03,
      .env_amount_hz = 180.0,
      .attack = 0.012,
      .decay = 0.55,
      .sustain = 0.78,
      .release = 0.25,
      .pulse_width = 0.5,
      .drive = 1.35,
      .level = 0.96,
      .reverb_send = 0.0,
      .fm_ratio = 2.0,
      .bow_pressure = 0.0}},

    // Motown P-Bass (foam-muted Karplus-Strong, flat response, strong fundamental)
    {"bass_pbass",
     "Motown P-Bass",
     {.kind = VoiceKind::pluck,
      .waveform = Waveform::sine,
      .octave = -1,
      .unison_cents = 2.0,
      .unison_spread = 0.12,
      .sub_level = 0.42,
      .cutoff_hz = 1050.0,
      .resonance = 0.07,
      .env_amount_hz = 0.0,
      .attack = 0.001,
      .decay = 0.72,
      .sustain = 1.0,
      .release = 0.08,
      .pulse_width = 0.5,
      .drive = 1.30,
      .level = 0.88,
      .reverb_send = 0.02,
      .fm_ratio = 2.0,
      .bow_pressure = 0.0}},

    // Six-operator FM stack as a playable sound, not just a global engine mode.
    // Layering it under an analog pad is the "tines in the fog" texture.
    {"keys_dx6",
     "Glass Tines",
     {.kind = VoiceKind::dx6,
      .waveform = Waveform::sine,
      .octave = 1,
      .unison_cents = 1.5,
      .unison_spread = 0.2,
      .sub_level = 0.0,
      .cutoff_hz = 8000.0,
      .resonance = 0.04,
      .env_amount_hz = 1200.0,
      .attack = 0.002,
      .decay = 1.40,
      .sustain = 0.18,
      .release = 1.30,
      .pulse_width = 0.5,
      .drive = 1.0,
      .level = 0.52,
      .reverb_send = 0.44,
      .fm_ratio = 2.0,
      .bow_pressure = 0.0}},

    // Dual-wavetable bed: the Helm lineage as a first-class layer.
    {"pad_wavetable",
     "Morph Pad",
     {.kind = VoiceKind::wavetable,
      .waveform = Waveform::saw,
      .octave = 0,
      .unison_cents = 18.0,
      .unison_spread = 0.95,
      .sub_level = 0.28,
      .cutoff_hz = 1900.0,
      .resonance = 0.14,
      .env_amount_hz = 1100.0,
      .attack = 0.70,
      .decay = 1.10,
      .sustain = 0.84,
      .release = 1.60,
      .pulse_width = 0.5,
      .drive = 1.08,
      .level = 0.60,
      .reverb_send = 0.52,
      .fm_ratio = 2.0,
      .bow_pressure = 0.0}},

    // One-shot bass slot (populated at runtime from imported samples)
    {"bass_oneshot",
     "Bass One-Shot",
     {.kind = VoiceKind::oneshot,
      .waveform = Waveform::sine,
      .octave = 0,
      .unison_cents = 0.0,
      .unison_spread = 0.0,
      .sub_level = 0.0,
      .cutoff_hz = 20000.0,
      .resonance = 0.0,
      .env_amount_hz = 0.0,
      .attack = 0.0,
      .decay = 1.0,
      .sustain = 1.0,
      .release = 0.1,
      .pulse_width = 0.5,
      .drive = 1.0,
      .level = 0.90,
      .reverb_send = 0.0,
      .fm_ratio = 2.0,
      .bow_pressure = 0.0}},
}};

/// Sounds available on a part, in catalogue order.
[[nodiscard]] auto part_sounds(PartId part) noexcept -> std::span<const SoundDescriptor>;

/// The sound a fresh session starts on.
[[nodiscard]] auto default_sound(PartId part) noexcept -> const SoundDescriptor &;

/// Lookup by bridge id, or `nullptr` when the id is not on that part.
[[nodiscard]] auto find_sound(PartId part, std::string_view id) noexcept -> const SoundDescriptor *;

/// Index of `id` within the part, or -1.
[[nodiscard]] auto sound_index(PartId part, std::string_view id) noexcept -> int;

} // namespace selfsynth::engine
