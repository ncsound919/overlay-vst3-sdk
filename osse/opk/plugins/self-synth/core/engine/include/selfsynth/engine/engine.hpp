#pragma once

#include "selfsynth/engine/analysis.hpp"
#include "selfsynth/engine/AnalogCore.hpp"
#include "synth_foundation/SynthFoundation.h"
#include "selfsynth/engine/SelfSynthTools.h"
#include "selfsynth/engine/character.hpp"
#include "selfsynth/engine/chorus.hpp"
#include "selfsynth/engine/drums.hpp"
#include "selfsynth/engine/fx/dc_blocker.hpp"
#include "selfsynth/engine/fx/delay.hpp"
#include "selfsynth/engine/fx/flanger.hpp"
#include "selfsynth/engine/fx/phaser.hpp"
#include "selfsynth/engine/fx/stereo_width.hpp"
#include "selfsynth/engine/master_strip.hpp"
#include "selfsynth/engine/mixer.hpp"
#include "selfsynth/engine/part.hpp"
#include "selfsynth/engine/reverb.hpp"
#include "selfsynth/engine/types.hpp"
#include "selfsynth/engine/voice.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <string_view>
#include <vector>

namespace selfsynth::engine {

struct EngineConfig {
    /// Explicit constructors rather than member initialisers alone: MSVC /W4
    /// reports a spurious C4700 (uninitialised aggregate) when a default-arg
    /// `EngineConfig` is inlined into another translation unit.
    constexpr EngineConfig() noexcept
        : sample_rate(default_sample_rate), max_voices(selfsynth::engine::max_voices), seed(1) {}

    constexpr EngineConfig(double sample_rate_in, int max_voices_in, std::uint64_t seed_in) noexcept
        : sample_rate(sample_rate_in), max_voices(max_voices_in), seed(seed_in) {}

    double sample_rate{default_sample_rate};
    int max_voices{max_voices};
    std::uint64_t seed{1};
};

/// Tone and space controls the generator's style prior biases. They change how
/// the engine sounds, never what it plays: harmony stays a core/harness concern.
struct StyleTilt {
    double brightness{0.5}; ///< 0 dark, 1 bright (voice cutoff).
    double width{0.5};      ///< 0 narrow, 1 wide (chorus/ensemble).
    double character{0.5};  ///< 0 clean, 1 saturated tape character.

    friend auto operator==(const StyleTilt &, const StyleTilt &) noexcept -> bool = default;
};

/// The engine's global effect rack, as a patch sees it. `enabled == false` is
/// the factory state: loading such a patch leaves whatever the UI has dialled
/// in alone, which is what keeps the default patch a no-op.
///
/// Explicit values win over `StyleTilt`, which also writes a chorus and tape
/// suggestion. A patch that wants its own rack sets `enabled` and every field.
struct EngineFx {
    bool enabled{false};

    double chorus_mix{0.25};
    double chorus_rate{0.35};

    double tape_mix{0.20};
    double tape_drive{1.40};

    bool crusher{false};
    int crusher_bits{10};
    int crusher_hold{2};

    double hiss{0.0005};
    double hum{0.0};

    double reverb_mix{0.10};
    double reverb_size{0.62};
    double reverb_damping{0.35};

    /// Flanger and phaser are hard bypasses at `mix == 0`, so the factory rack
    /// still renders exactly the audio it did before the modules existed.
    double flanger_mix{0.0};
    double flanger_rate{0.25};
    double flanger_depth{0.6};
    double flanger_feedback{0.35};

    double phaser_mix{0.0};
    double phaser_rate{0.30};
    double phaser_depth{0.5};
    double phaser_feedback{0.20};

    /// Mid/side width, 0 mono → 2 double, with the engine's mono-bass guard.
    /// Exactly 1.0 bypasses the stage.
    double width{1.0};

    friend auto operator==(const EngineFx &, const EngineFx &) noexcept -> bool = default;
};

/// P3: simple user mod matrix / LFO override with generator-default/user-lock separation.
/// User overrides take precedence when locked; generator may fill defaults when unlocked.
struct ModSlotOverride {
    int source{0};      // 0 off, 1 lfo1, 2 lfo2, 3 env, 4 macro
    int destination{0}; // engine-defined destination id
    double amount{0.0}; // -1..1
    bool enabled{false};
    bool locked{false}; // user lock: generator must not overwrite
};

struct LfoOverride {
    double rate_hz{1.0};
    int shape{0}; // LfoShape
    double depth{0.0};
    bool enabled{false};
    bool locked{false};
};

struct ModOverrideState {
    static constexpr int kSlots = 8;
    static constexpr int kLfos = 2;
    std::array<LfoOverride, kLfos> lfos{};
    std::array<ModSlotOverride, kSlots> slots{};
};

/// Declared here and defined in `pack.hpp`: a patch is a complete mixer state.
struct Patch;

/// Everything the mixer panel needs to draw one track.
struct PartState {
    double gain{0.8};
    double pan{0.0};
    bool muted{false};
    bool solo{false};
    double delay_send{0.0};
    std::string_view sound_id{"pad_velvet"};
    std::string_view sound_label{"Velvet Analog"};
    /// 1 for a plain part, up to `max_layers_per_part` when overlays are stacked.
    int layer_count{1};
};

/// A post-master stage the host owns: the sandboxed component chain, an external
/// effect, anything that must hear the finished mix. It runs on the audio thread
/// inside `render`, so implementations must not allocate, lock, block or do I/O.
class IAudioChain {
  public:
    virtual ~IAudioChain() = default;
    virtual void process(Sample *left, Sample *right, int frames) noexcept = 0;
};

/// The audio-thread render target. Create and `prepare()` off the audio thread;
/// `render()` performs no allocation, locks, model calls or I/O.
///
/// Threading: every control setter writes an atomic; the audio thread reads them
/// once per block and pushes them into the DSP. Nothing on the audio path locks.
class Engine {
  public:
    /// Default-constructed engines use the default config. Kept as two
    /// overloads (rather than a `= {}` default argument) because MSVC reports a
    /// spurious C4700 uninitialised-local warning for the default-argument form
    /// under /W4 /WX.
    Engine();
    explicit Engine(EngineConfig config);

    void prepare(EngineConfig config);
    void reset() noexcept;

    /// Allocates a voice on `part`, so the mixer channel and the sound are
    /// decided at note level. The default part keeps the one-shot API working.
    void note_on(int midi, float velocity = 0.8F, PartId part = PartId::pad) noexcept;
    void note_off(int midi) noexcept;
    void note_off(int midi, PartId part) noexcept;
    void all_notes_off() noexcept;
    void trigger(DrumType drum, float velocity = 0.9F) noexcept;

    /// Installs a decoded one-shot for one drum. Call from a non-audio thread:
    /// the kit double-buffers and publishes, so the audio thread only ever reads
    /// a complete sample.
    void load_drum_sample(DrumType drum, std::span<const float> samples,
                          double source_rate) noexcept;
    [[nodiscard]] auto drum_sample_frames(DrumType drum) const noexcept -> int;

    /// Installs a decoded one-shot for the bass part. Call from a non-audio thread:
    /// the sample is published atomically into the shared one-shot buffer.
    void load_bass_sample(std::span<const float> samples, double root_midi = 36.0) noexcept;
    [[nodiscard]] auto bass_sample_frames() const noexcept -> int;

    // ---- master character ---------------------------------------------------
    void set_master_gain(float gain) noexcept;
    void set_chorus_mix(double mix) noexcept;
    void set_chorus_rate(double hz) noexcept;
    void set_tape_mix(double mix) noexcept;
    void set_tape_drive(double drive) noexcept;
    void set_bitcrusher(bool enabled, int bits = 10, int hold = 2) noexcept;
    void set_noise(double hiss, double hum) noexcept;
    void set_reverb_mix(double mix) noexcept;
    void set_reverb_size(double size) noexcept;
    void set_reverb_damping(double damping) noexcept;
    [[nodiscard]] auto master_gain() const noexcept -> float;

    // ---- master strip -------------------------------------------------------
    /// EQ, glue compressor and safety limiter on the summed mix. Every stage is
    /// off or exactly transparent at its default, so a strip nobody touches
    /// renders bit-identical audio.
    void set_master_strip(const fx::MasterStripParams &params) noexcept;
    [[nodiscard]] auto master_strip() const noexcept -> fx::MasterStripParams;
    /// Gain reduction the glue compressor is applying right now, dB.
    [[nodiscard]] auto master_strip_reduction() const noexcept -> float;
    /// Gain reduction the safety limiter is applying right now, dB.
    [[nodiscard]] auto limiter_reduction() const noexcept -> float;

    /// One shared delay return, fed by each part's mixer send.
    void set_delay_strip(const fx::DelayParams &params) noexcept;
    [[nodiscard]] auto delay_strip() const noexcept -> fx::DelayParams;

    /// Applies a style tilt to every part's tone and the effect chain. Values are
    /// clamped to [0, 1]; explicit setters called afterwards still win.
    void set_style_tilt(StyleTilt tilt) noexcept;
    [[nodiscard]] auto style_tilt() const noexcept -> StyleTilt;

    /// Applies the whole global rack. Fields are clamped to the engine's own
    /// ranges. Call after `set_style_tilt` when both are used: explicit wins.
    void set_fx(const EngineFx &fx) noexcept;
    [[nodiscard]] auto fx() const noexcept -> EngineFx;

    /// Special feature: deterministically evolve style/FX by a bounded amount.
    /// `amount` is 0..1; same seed + same current state => same result.
    void evolve_style(uint32_t seed, float amount = 0.35f) noexcept;

    // ---- P3 modulation overrides --------------------------------------------
    void set_mod_override(const ModOverrideState &state) noexcept;
    [[nodiscard]] auto mod_override() const noexcept -> ModOverrideState;
    void set_mod_slot(int index, const ModSlotOverride &slot) noexcept;
    void set_lfo_override(int index, const LfoOverride &lfo) noexcept;
    /// Merge generator defaults without overwriting user-locked slots/LFOs.
    void merge_generator_mod_defaults(const ModOverrideState &defaults) noexcept;

    // ---- mixer --------------------------------------------------------------
    void set_part_gain(PartId part, float gain) noexcept;
    void set_part_pan(PartId part, float pan) noexcept;
    void set_part_muted(PartId part, bool muted) noexcept;
    void set_part_solo(PartId part, bool solo) noexcept;
    void set_part_delay_send(PartId part, float send) noexcept;
    [[nodiscard]] auto part_state(PartId part) const noexcept -> PartState;
    [[nodiscard]] auto any_solo() const noexcept -> bool;

    // ---- layers --------------------------------------------------------------
    /// Installs a whole stack on a part. The primary sound is `layers[0]`; the
    /// engine allocates one voice per enabled layer on note-on, so a layered
    /// note is simply several ordinary voices with independent trims.
    void set_part_layers(PartId part, const PartLayerSet &layers) noexcept;
    [[nodiscard]] auto part_layers(PartId part) const noexcept -> PartLayerSet;

    // ---- sound replacement ---------------------------------------------------
    /// Swaps a single part's sound. Sounds take effect on the next block; notes
    /// already sounding follow the new timbre without restarting.
    void set_part_sound(PartId part, std::string_view sound_id) noexcept;
    /// Installs a custom tone (packs, dev mode). `sound_index` is only used for
    /// reporting, so -1 leaves the current label alone.
    void set_part_tone(PartId part, const PartTone &tone, int sound_index = -1,
                       std::string_view sound_id = {}) noexcept;

    /// Whole-instrument voice architecture. `native` keeps each sound's own
    /// tone; `dexed` re-voices the synth parts with the 6-operator FM model and
    /// `helm` with the dual-wavetable model. Drums are unaffected.
    void set_engine(SynthEngine engine) noexcept;
    [[nodiscard]] auto engine_mode() const noexcept -> SynthEngine;
    [[nodiscard]] auto part_sound_id(PartId part) const noexcept -> std::string_view;
    /// The kit the drum part is currently playing, as a catalogue id. Changes
    /// requested from another thread are applied on the next trigger or block.
    [[nodiscard]] auto drum_kit_id() const noexcept -> std::string_view;

    // ---- patches -------------------------------------------------------------
    /// Installs a complete patch: every part's sound, level, pan and delay send,
    /// the style tilt, the master level, and the master strip plus delay voicing.
    /// Mute and solo are cleared, so loading a patch always sounds exactly as
    /// authored rather than inheriting board state.
    void apply_patch(const Patch &patch) noexcept;

    /// Id of the last catalogue patch applied, or an empty view for a tone
    /// installed through `set_part_tone`/`set_part_sound` alone.
    [[nodiscard]] auto active_patch_id() const noexcept -> std::string_view;

    // ---- telemetry -----------------------------------------------------------
    [[nodiscard]] auto active_voices() const noexcept -> int;
    [[nodiscard]] auto sample_rate() const noexcept -> double { return config_.sample_rate; }
    [[nodiscard]] auto part_peak(PartId part) const noexcept -> float;
    [[nodiscard]] auto master_peak() const noexcept -> float;
    /// Post-fader block RMS for the meter's second ballistics: the peak tells a
    /// player whether they are clipping, the RMS tells them how loud it reads.
    [[nodiscard]] auto part_rms(PartId part) const noexcept -> float;
    [[nodiscard]] auto master_rms() const noexcept -> float;

    /// Copies the latest analysis window and its spectrum. Best-effort
    /// telemetry for the visualiser: call from a UI/worker thread, never from
    /// audio. Returns false until a full window has been rendered.
    [[nodiscard]] auto analyse(SpectrumFrame &frame) const noexcept -> bool;

    /// Installs the post-master chain, or detaches it with `nullptr`. The chain
    /// runs on every rendered block after the master strip; the master peak is
    /// recomputed afterwards so meters show what is actually heard. The analyser
    /// ring still carries the engine's own mix, before the chain.
    void set_audio_chain(IAudioChain *chain) noexcept;

    void render(Sample *left, Sample *right, int frames) noexcept;

  private:
    void render_block(Sample *left, Sample *right, int frames) noexcept;
    [[nodiscard]] auto allocate_voice(PartId part) noexcept -> SynthVoice *;
    void apply_pending(PartId part) noexcept;
    /// Applies a kit requested from a non-audio thread. Must run on the audio
    /// thread: `DrumKit::load_kit` rewrites voice filters, which the renderer
    /// reads, so it can never happen while a block is being rendered.
    void apply_pending_kit() noexcept;
    [[nodiscard]] auto effective_tone(const PartTone &tone, StyleTilt tilt,
                                      SynthEngine engine) const noexcept -> PartTone;

    static constexpr std::size_t ring_size = 4096;

    EngineConfig config_{};
    std::vector<SynthVoice> voices_;
    DrumKit drums_;
    Chorus chorus_;
    fx::Flanger flanger_;
    fx::Phaser phaser_;
    fx::StereoWidth width_stage_;
    TapeSaturation tape_;
    BitCrusher crusher_;
    NoiseFloor noise_;
    Reverb reverb_;
    fx::MasterStrip master_strip_;
    fx::DcBlocker dc_blocker_;
    analog::PowerSupply psu_;
    analog::OutputStage output_l_;
    analog::OutputStage output_r_;
    fx::Delay delay_;
    Mixer mixer_;
    SmoothedValue master_;
    std::array<SmoothedValue, part_count> part_gain_{};
    std::array<SmoothedValue, part_count> part_pan_l_{};
    std::array<SmoothedValue, part_count> part_pan_r_{};
    std::array<std::vector<Sample>, part_count> part_l_{};
    std::array<std::vector<Sample>, part_count> part_r_{};

    std::array<std::atomic<PartTone>, part_count> tone_slots_{};
    std::array<std::atomic<PartLayerSet>, part_count> layer_slots_{};
    std::array<std::atomic<bool>, part_count> layers_dirty_{};
    std::atomic<SynthEngine> engine_request_{SynthEngine::native};
    SynthEngine engine_mode_{SynthEngine::native};
    std::array<std::atomic<int>, part_count> sound_slots_{};
    std::array<std::atomic<bool>, part_count> tone_dirty_{};
    std::atomic<int> patch_slot_{0};
    std::atomic<StyleTilt> tilt_slot_{};
    std::atomic<bool> tilt_dirty_{false};
    /// Drum kit requested by a non-audio thread; -1 means no pending request.
    std::atomic<int> kit_request_{-1};
    std::atomic<bool> kit_dirty_{false};

    std::atomic<double> master_gain_request_{0.8};
    std::atomic<double> chorus_mix_request_{0.25};
    std::atomic<double> chorus_rate_request_{0.35};
    std::atomic<double> tape_mix_request_{0.20};
    std::atomic<double> tape_drive_request_{1.40};
    std::atomic<double> hiss_request_{0.0005};
    std::atomic<double> hum_request_{0.0};
    std::atomic<double> reverb_mix_request_{0.10};
    std::atomic<double> reverb_size_request_{0.62};
    std::atomic<double> reverb_damping_request_{0.35};
    std::atomic<double> flanger_mix_request_{0.0};
    std::atomic<double> flanger_rate_request_{0.25};
    std::atomic<double> flanger_depth_request_{0.6};
    std::atomic<double> flanger_feedback_request_{0.35};
    std::atomic<double> phaser_mix_request_{0.0};
    std::atomic<double> phaser_rate_request_{0.30};
    std::atomic<double> phaser_depth_request_{0.5};
    std::atomic<double> phaser_feedback_request_{0.20};
    std::atomic<double> width_request_{1.0};
    std::atomic<fx::MasterStripParams> strip_request_{};
    std::atomic<bool> strip_dirty_{false};
    std::atomic<fx::DelayParams> delay_request_{};
    std::atomic<bool> delay_dirty_{false};
    // P3 mod override: seqlock (message thread writes, audio thread reads, no locks/allocs)
    mutable std::atomic<uint32_t> mod_seq_{0};
    ModOverrideState mod_write_{};
    ModOverrideState mod_read_{};
    std::array<double, ModOverrideState::kLfos> mod_lfo_phase_{};
    std::atomic<float> strip_reduction_{0.0F};
    std::atomic<float> limiter_reduction_{0.0F};
    std::atomic<bool> crusher_request_{false};
    std::atomic<int> crusher_bits_request_{10};
    std::atomic<int> crusher_hold_request_{2};

    // Audio-thread only.
    std::array<PartTone, part_count> effective_{};
    std::array<PartLayerSet, part_count> effective_layers_{};
    std::array<double, part_count> send_amount_{};
    std::array<double, part_count> delay_sends_{};
    std::uint64_t notes_started_{0};
    int kit_index_{0};
    int dc_silence_frames_{0};

    std::atomic<IAudioChain *> audio_chain_{nullptr};
    std::array<Sample, ring_size> ring_{};
    std::atomic<std::uint64_t> ring_written_{0};
    std::atomic<std::uint64_t> analysis_frame_{0};
};

} // namespace selfsynth::engine
