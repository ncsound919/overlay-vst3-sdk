#include "selfsynth/engine/engine.hpp"

#include "selfsynth/engine/pack.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine {
namespace {

constexpr double pi = 3.14159265358979323846;

auto part_index(PartId part) noexcept -> std::size_t {
    return static_cast<std::size_t>(static_cast<int>(part));
}

} // namespace

Engine::Engine() {
    prepare(EngineConfig{});
}

Engine::Engine(EngineConfig config) {
    prepare(config);
}

void Engine::prepare(EngineConfig config) {
    config_ = config;
    config_.sample_rate = std::max(1.0, config_.sample_rate);
    config_.max_voices = std::clamp(config_.max_voices, 1, 64);

    voices_.clear();
    voices_.resize(static_cast<std::size_t>(config_.max_voices));
    for (std::size_t index = 0; index < voices_.size(); ++index) {
        voices_[index].prepare(config_.sample_rate, config_.seed + index * 7919ULL);
    }

    drums_.prepare(config_.sample_rate, config_.seed ^ 0x9E3779B97F4A7C15ULL);
    kit_index_ = 0;
    kit_request_.store(0, std::memory_order_relaxed);
    kit_dirty_.store(false, std::memory_order_relaxed);
    chorus_.prepare(config_.sample_rate);
    flanger_.prepare(config_.sample_rate);
    phaser_.prepare(config_.sample_rate);
    width_stage_.prepare(config_.sample_rate);
    tape_.prepare(config_.sample_rate);
    crusher_.prepare(config_.sample_rate);
    noise_.prepare(config_.sample_rate, config_.seed ^ 0xA5A5A5A5ULL);
    reverb_.prepare(config_.sample_rate);
    master_strip_.prepare(config_.sample_rate);
    dc_blocker_.prepare(config_.sample_rate);
    psu_.prepare(static_cast<float>(config_.sample_rate));
    output_l_.prepare(static_cast<float>(config_.sample_rate), 5.0f, 21000.0f);
    output_r_.prepare(static_cast<float>(config_.sample_rate), 5.0f, 21000.0f);
    output_l_.setNoise(-132.0f, -145.0f);
    output_r_.setNoise(-132.0f, -145.0f);
    dc_silence_frames_ = 0;
    delay_.prepare(config_.sample_rate);

    master_.prepare(config_.sample_rate, 0.02);
    master_.reset(master_gain_request_.load(std::memory_order_relaxed));

    for (const auto part : all_parts) {
        const auto index = part_index(part);
        part_gain_[index].prepare(config_.sample_rate, 0.03);
        part_gain_[index].reset(0.0);
        part_pan_l_[index].prepare(config_.sample_rate, 0.03);
        part_pan_r_[index].prepare(config_.sample_rate, 0.03);
        part_pan_l_[index].reset(std::sqrt(0.5));
        part_pan_r_[index].reset(std::sqrt(0.5));

        part_l_[index].assign(static_cast<std::size_t>(max_block_size), 0.0F);
        part_r_[index].assign(static_cast<std::size_t>(max_block_size), 0.0F);

        tone_slots_[index].store(default_sound(part).tone, std::memory_order_relaxed);
        sound_slots_[index].store(0, std::memory_order_relaxed);
        tone_dirty_[index].store(false, std::memory_order_relaxed);
        effective_[index] = effective_tone(default_sound(part).tone, StyleTilt{}, engine_mode_);
        send_amount_[index] = effective_[index].reverb_send;

        PartLayerSet default_stack{};
        default_stack.layers[0].tone = default_sound(part).tone;
        default_stack.layers[0].gain = 1.0;
        default_stack.layers[0].pan = 0.0;
        default_stack.layers[0].enabled = true;
        default_stack.layers[0].sound_id = default_sound(part).id;
        default_stack.count = 1;
        layer_slots_[index].store(default_stack, std::memory_order_relaxed);
        layers_dirty_[index].store(false, std::memory_order_relaxed);
        effective_layers_[index] = default_stack;
        effective_layers_[index].layers[0].tone = effective_[index];
    }

    mixer_.reset();
    patch_slot_.store(0, std::memory_order_relaxed);

    master_strip_.set_params(strip_request_.load(std::memory_order_relaxed));
    delay_.set_params(delay_request_.load(std::memory_order_relaxed));
    strip_reduction_.store(0.0F, std::memory_order_relaxed);
    limiter_reduction_.store(0.0F, std::memory_order_relaxed);

    ring_.fill(0.0F);
    ring_written_.store(0, std::memory_order_relaxed);
    analysis_frame_.store(0, std::memory_order_relaxed);
    notes_started_ = 0;
}

void Engine::reset() noexcept {
    for (auto &voice : voices_) {
        voice.kill();
    }
    drums_.reset();
    chorus_.reset();
    flanger_.reset();
    phaser_.reset();
    width_stage_.reset();
    tape_.reset();
    crusher_.reset();
    noise_.reset();
    reverb_.reset();
    master_strip_.reset();
    dc_blocker_.reset();
    psu_.reset();
    output_l_ = analog::OutputStage{};
    output_r_ = analog::OutputStage{};
    output_l_.prepare(static_cast<float>(config_.sample_rate), 5.0f, 21000.0f);
    output_r_.prepare(static_cast<float>(config_.sample_rate), 5.0f, 21000.0f);
    output_l_.setNoise(-132.0f, -145.0f);
    output_r_.setNoise(-132.0f, -145.0f);
    dc_silence_frames_ = 0;
    delay_.reset();
    strip_reduction_.store(0.0F, std::memory_order_relaxed);
    limiter_reduction_.store(0.0F, std::memory_order_relaxed);
    for (const auto part : all_parts) {
        const auto index = part_index(part);
        part_gain_[index].reset(0.0);
        mixer_.store_peak(part, 0.0F);
        mixer_.store_rms(part, 0.0F);
    }
    mixer_.store_master_peak(0.0F);
    mixer_.store_master_rms(0.0F);
    ring_.fill(0.0F);
    ring_written_.store(0, std::memory_order_relaxed);
    analysis_frame_.store(0, std::memory_order_relaxed);
}

auto Engine::allocate_voice(PartId part) noexcept -> SynthVoice * {
    SynthVoice *oldest_same_part = nullptr;
    for (auto &voice : voices_) {
        if (!voice.active()) {
            return &voice;
        }
        if (voice.part() == part &&
            (oldest_same_part == nullptr || voice.started_at() < oldest_same_part->started_at())) {
            oldest_same_part = &voice;
        }
    }
    // Deterministic voice stealing: the oldest note of this part yields; if the
    // pool is entirely foreign, the first voice does.
    return oldest_same_part != nullptr ? oldest_same_part : &voices_.front();
}

void Engine::note_on(int midi, float velocity, PartId part) noexcept {
    if (midi < 0 || midi > 127) {
        return;
    }

    if (part == PartId::drums) {
        // Percussion is pitched by convention so a voicing can drive the kit.
        DrumType drum = DrumType::kick;
        if (midi >= 42) {
            drum = DrumType::hat;
        } else if (midi >= 38) {
            drum = DrumType::clap;
        } else if (midi >= 36) {
            drum = DrumType::snare;
        }
        drums_.trigger(drum, velocity);
        return;
    }

    auto *voice = allocate_voice(part);
    if (voice == nullptr) {
        return;
    }

    const auto index = part_index(part);
    if (tone_dirty_[index].exchange(false, std::memory_order_acq_rel) ||
        layers_dirty_[index].exchange(false, std::memory_order_acq_rel)) {
        apply_pending(part);
    }

    // One voice per enabled layer. A plain part has exactly one, so the path is
    // identical to the pre-layer engine.
    const auto &stack = effective_layers_[index];
    const auto layer_total = std::clamp(stack.count, 1, max_layers_per_part);
    for (int layer = 0; layer < layer_total; ++layer) {
        auto *target = layer == 0 ? voice : allocate_voice(part);
        if (target == nullptr) {
            return;
        }
        const auto &spec = stack.layers[static_cast<std::size_t>(layer)];
        target->set_part(part);
        target->set_tone(spec.tone);
        target->set_layer(layer, spec.gain, spec.pan, spec.detune_cents);
        target->set_source_note(midi);
        target->set_started_at(++notes_started_);
        target->note_on(static_cast<double>(midi + spec.transpose) +
                            12.0 * static_cast<double>(spec.tone.octave),
                        velocity);
    }
}

void Engine::note_off(int midi) noexcept {
    for (auto &voice : voices_) {
        if (voice.active() && voice.source_note() == midi) {
            voice.note_off();
        }
    }
}

void Engine::note_off(int midi, PartId part) noexcept {
    for (auto &voice : voices_) {
        if (voice.active() && voice.part() == part && voice.source_note() == midi) {
            voice.note_off();
        }
    }
}

void Engine::all_notes_off() noexcept {
    for (auto &voice : voices_) {
        voice.note_off();
    }
}

void Engine::trigger(DrumType drum, float velocity) noexcept {
    apply_pending_kit();
    drums_.trigger(drum, velocity);
}

void Engine::apply_pending_kit() noexcept {
    if (!kit_dirty_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    const auto request = kit_request_.load(std::memory_order_relaxed);
    const auto kits = drum_kit_catalog();
    if (request < 0 || static_cast<std::size_t>(request) >= kits.size() || request == kit_index_) {
        return;
    }
    drums_.load_kit(kits[static_cast<std::size_t>(request)]);
    kit_index_ = request;
}

void Engine::load_drum_sample(DrumType drum, std::span<const float> samples,
                              double source_rate) noexcept {
    drums_.load_user_sample(drum, samples, source_rate);
}

auto Engine::drum_sample_frames(DrumType drum) const noexcept -> int {
    return drums_.user_sample_frames(drum);
}

void Engine::load_bass_sample(std::span<const float> samples, double root_midi) noexcept {
    auto &buf = default_oneshot_buffer();
    buf.root_midi = root_midi;
    const auto frames = std::min(samples.size(), OneShotBuffer::max_samples);
    for (std::size_t i = 0; i < frames; ++i) {
        buf.samples[i] = samples[i];
    }
    buf.count.store(frames, std::memory_order_release);
}

auto Engine::bass_sample_frames() const noexcept -> int {
    return static_cast<int>(default_oneshot_buffer().count.load(std::memory_order_acquire));
}

// ─── Master character ───────────────────────────────────────────────────────

void Engine::set_master_gain(float gain) noexcept {
    master_gain_request_.store(std::clamp(static_cast<double>(gain), 0.0, 2.0),
                               std::memory_order_relaxed);
}

void Engine::set_chorus_mix(double mix) noexcept {
    chorus_mix_request_.store(std::clamp(mix, 0.0, 1.0), std::memory_order_relaxed);
}

void Engine::set_chorus_rate(double hz) noexcept {
    chorus_rate_request_.store(std::clamp(hz, 0.01, 8.0), std::memory_order_relaxed);
}

void Engine::set_tape_mix(double mix) noexcept {
    tape_mix_request_.store(std::clamp(mix, 0.0, 1.0), std::memory_order_relaxed);
}

void Engine::set_tape_drive(double drive) noexcept {
    tape_drive_request_.store(std::clamp(drive, 0.1, 20.0), std::memory_order_relaxed);
}

void Engine::set_bitcrusher(bool enabled, int bits, int hold) noexcept {
    crusher_request_.store(enabled, std::memory_order_relaxed);
    crusher_bits_request_.store(std::clamp(bits, 2, 16), std::memory_order_relaxed);
    crusher_hold_request_.store(std::clamp(hold, 1, 512), std::memory_order_relaxed);
}

void Engine::set_noise(double hiss, double hum) noexcept {
    hiss_request_.store(std::clamp(hiss, 0.0, 0.1), std::memory_order_relaxed);
    hum_request_.store(std::clamp(hum, 0.0, 0.1), std::memory_order_relaxed);
}

void Engine::set_reverb_mix(double mix) noexcept {
    reverb_mix_request_.store(std::clamp(mix, 0.0, 1.0), std::memory_order_relaxed);
}

void Engine::set_reverb_size(double size) noexcept {
    reverb_size_request_.store(std::clamp(size, 0.0, 1.0), std::memory_order_relaxed);
}

void Engine::set_reverb_damping(double damping) noexcept {
    reverb_damping_request_.store(std::clamp(damping, 0.0, 1.0), std::memory_order_relaxed);
}

auto Engine::master_gain() const noexcept -> float {
    return static_cast<float>(master_gain_request_.load(std::memory_order_relaxed));
}

void Engine::set_master_strip(const fx::MasterStripParams &params) noexcept {
    strip_request_.store(params, std::memory_order_relaxed);
    strip_dirty_.store(true, std::memory_order_release);
}

auto Engine::master_strip() const noexcept -> fx::MasterStripParams {
    return strip_request_.load(std::memory_order_relaxed);
}

auto Engine::master_strip_reduction() const noexcept -> float {
    return strip_reduction_.load(std::memory_order_relaxed);
}

auto Engine::limiter_reduction() const noexcept -> float {
    return limiter_reduction_.load(std::memory_order_relaxed);
}

void Engine::set_delay_strip(const fx::DelayParams &params) noexcept {
    delay_request_.store(params, std::memory_order_relaxed);
    delay_dirty_.store(true, std::memory_order_release);
}

auto Engine::delay_strip() const noexcept -> fx::DelayParams {
    return delay_request_.load(std::memory_order_relaxed);
}

void Engine::set_style_tilt(StyleTilt tilt) noexcept {
    StyleTilt clamped{std::clamp(tilt.brightness, 0.0, 1.0), std::clamp(tilt.width, 0.0, 1.0),
                      std::clamp(tilt.character, 0.0, 1.0)};
    tilt_slot_.store(clamped, std::memory_order_relaxed);
    tilt_dirty_.store(true, std::memory_order_release);

    chorus_mix_request_.store(0.05 + 0.5 * clamped.width, std::memory_order_relaxed);
    tape_mix_request_.store(0.05 + 0.3 * clamped.character, std::memory_order_relaxed);
    tape_drive_request_.store(1.0 + 1.5 * clamped.character, std::memory_order_relaxed);
}

auto Engine::style_tilt() const noexcept -> StyleTilt {
    return tilt_slot_.load(std::memory_order_relaxed);
}

void Engine::set_fx(const EngineFx &fx_params) noexcept {
    if (!fx_params.enabled) {
        // Factory-state patch: preserve whatever the board has dialled in.
        return;
    }
    set_chorus_mix(fx_params.chorus_mix);
    set_chorus_rate(fx_params.chorus_rate);
    set_tape_mix(fx_params.tape_mix);
    set_tape_drive(fx_params.tape_drive);
    set_bitcrusher(fx_params.crusher, fx_params.crusher_bits, fx_params.crusher_hold);
    set_noise(fx_params.hiss, fx_params.hum);
    set_reverb_mix(fx_params.reverb_mix);
    set_reverb_size(fx_params.reverb_size);
    set_reverb_damping(fx_params.reverb_damping);

    flanger_mix_request_.store(std::clamp(fx_params.flanger_mix, 0.0, 1.0),
                               std::memory_order_relaxed);
    flanger_rate_request_.store(std::clamp(fx_params.flanger_rate, 0.01, 8.0),
                                std::memory_order_relaxed);
    flanger_depth_request_.store(std::clamp(fx_params.flanger_depth, 0.0, 1.0),
                                 std::memory_order_relaxed);
    flanger_feedback_request_.store(std::clamp(fx_params.flanger_feedback, -0.9, 0.9),
                                    std::memory_order_relaxed);
    phaser_mix_request_.store(std::clamp(fx_params.phaser_mix, 0.0, 1.0),
                              std::memory_order_relaxed);
    phaser_rate_request_.store(std::clamp(fx_params.phaser_rate, 0.01, 8.0),
                               std::memory_order_relaxed);
    phaser_depth_request_.store(std::clamp(fx_params.phaser_depth, 0.0, 1.0),
                                std::memory_order_relaxed);
    phaser_feedback_request_.store(std::clamp(fx_params.phaser_feedback, 0.0, 0.9),
                                   std::memory_order_relaxed);
    width_request_.store(std::clamp(fx_params.width, 0.0, 2.0), std::memory_order_relaxed);
}

auto Engine::fx() const noexcept -> EngineFx {
    EngineFx out{};
    out.enabled = true;
    out.chorus_mix = chorus_mix_request_.load(std::memory_order_relaxed);
    out.chorus_rate = chorus_rate_request_.load(std::memory_order_relaxed);
    out.tape_mix = tape_mix_request_.load(std::memory_order_relaxed);
    out.tape_drive = tape_drive_request_.load(std::memory_order_relaxed);
    out.crusher = crusher_request_.load(std::memory_order_relaxed);
    out.crusher_bits = crusher_bits_request_.load(std::memory_order_relaxed);
    out.crusher_hold = crusher_hold_request_.load(std::memory_order_relaxed);
    out.hiss = hiss_request_.load(std::memory_order_relaxed);
    out.hum = hum_request_.load(std::memory_order_relaxed);
    out.reverb_mix = reverb_mix_request_.load(std::memory_order_relaxed);
    out.reverb_size = reverb_size_request_.load(std::memory_order_relaxed);
    out.reverb_damping = reverb_damping_request_.load(std::memory_order_relaxed);
    out.flanger_mix = flanger_mix_request_.load(std::memory_order_relaxed);
    out.flanger_rate = flanger_rate_request_.load(std::memory_order_relaxed);
    out.flanger_depth = flanger_depth_request_.load(std::memory_order_relaxed);
    out.flanger_feedback = flanger_feedback_request_.load(std::memory_order_relaxed);
    out.phaser_mix = phaser_mix_request_.load(std::memory_order_relaxed);
    out.phaser_rate = phaser_rate_request_.load(std::memory_order_relaxed);
    out.phaser_depth = phaser_depth_request_.load(std::memory_order_relaxed);
    out.phaser_feedback = phaser_feedback_request_.load(std::memory_order_relaxed);
    out.width = width_request_.load(std::memory_order_relaxed);
    return out;
}

void Engine::evolve_style(uint32_t seed, float amount) noexcept {
    amount = std::clamp(amount, 0.0f, 1.0f);
    auto rnd = [&seed]() mutable {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return static_cast<float>(seed & 0x00FFFFFFu) / static_cast<float>(0x007FFFFFu); // 0..1
    };
    auto jitter01 = [&](float v, float depth) {
        const float delta = (rnd() * 2.0f - 1.0f) * depth * amount;
        return std::clamp(v + delta, 0.0f, 1.0f);
    };

    StyleTilt tilt = style_tilt();
    tilt.brightness = jitter01(static_cast<float>(tilt.brightness), 0.45f);
    tilt.width = jitter01(static_cast<float>(tilt.width), 0.45f);
    tilt.character = jitter01(static_cast<float>(tilt.character), 0.45f);
    set_style_tilt(tilt);

    EngineFx f = fx();
    f.enabled = true;
    f.chorus_mix = jitter01(static_cast<float>(f.chorus_mix), 0.35f);
    f.chorus_rate = std::clamp(static_cast<float>(f.chorus_rate) + (rnd() * 2.0f - 1.0f) * 0.25f * amount, 0.05f, 2.0f);
    f.tape_mix = jitter01(static_cast<float>(f.tape_mix), 0.30f);
    f.tape_drive = std::clamp(static_cast<float>(f.tape_drive) + (rnd() * 2.0f - 1.0f) * 0.8f * amount, 1.0f, 4.0f);
    f.reverb_mix = jitter01(static_cast<float>(f.reverb_mix), 0.35f);
    f.reverb_size = jitter01(static_cast<float>(f.reverb_size), 0.25f);
    f.reverb_damping = jitter01(static_cast<float>(f.reverb_damping), 0.25f);
    f.flanger_mix = jitter01(static_cast<float>(f.flanger_mix), 0.20f);
    f.phaser_mix = jitter01(static_cast<float>(f.phaser_mix), 0.20f);
    f.width = std::clamp(static_cast<float>(f.width) + (rnd() * 2.0f - 1.0f) * 0.4f * amount, 0.0f, 2.0f);
    set_fx(f);
}

void Engine::set_mod_override(const ModOverrideState &state) noexcept {
    uint32_t s = mod_seq_.load(std::memory_order_relaxed);
    mod_seq_.store(s + 1u, std::memory_order_release);
    mod_write_ = state;
    mod_seq_.store(s + 2u, std::memory_order_release);
}

auto Engine::mod_override() const noexcept -> ModOverrideState {
    ModOverrideState out{};
    for (int i = 0; i < 4; ++i) {
        uint32_t s1 = mod_seq_.load(std::memory_order_acquire);
        if (s1 & 1u) continue;
        out = mod_write_;
        uint32_t s2 = mod_seq_.load(std::memory_order_acquire);
        if (s1 == s2) return out;
    }
    return mod_write_;
}

void Engine::set_mod_slot(int index, const ModSlotOverride &slot) noexcept {
    if (index < 0 || index >= ModOverrideState::kSlots) return;
    auto st = mod_override();
    st.slots[static_cast<std::size_t>(index)] = slot;
    set_mod_override(st);
}

void Engine::set_lfo_override(int index, const LfoOverride &lfo) noexcept {
    if (index < 0 || index >= ModOverrideState::kLfos) return;
    auto st = mod_override();
    st.lfos[static_cast<std::size_t>(index)] = lfo;
    set_mod_override(st);
}

void Engine::merge_generator_mod_defaults(const ModOverrideState &defaults) noexcept {
    auto st = mod_override();
    for (int i = 0; i < ModOverrideState::kLfos; ++i) {
        auto &d = st.lfos[static_cast<std::size_t>(i)];
        if (!d.locked) d = defaults.lfos[static_cast<std::size_t>(i)];
    }
    for (int i = 0; i < ModOverrideState::kSlots; ++i) {
        auto &d = st.slots[static_cast<std::size_t>(i)];
        if (!d.locked) d = defaults.slots[static_cast<std::size_t>(i)];
    }
    set_mod_override(st);
}

void Engine::set_part_gain(PartId part, float gain) noexcept {
    mixer_.set_gain(part, static_cast<double>(gain));
}

void Engine::set_part_pan(PartId part, float pan) noexcept {
    mixer_.set_pan(part, static_cast<double>(pan));
}

void Engine::set_part_muted(PartId part, bool muted) noexcept {
    mixer_.set_muted(part, muted);
}

void Engine::set_part_solo(PartId part, bool solo) noexcept {
    mixer_.set_solo(part, solo);
}

void Engine::set_part_delay_send(PartId part, float send) noexcept {
    mixer_.set_delay_send(part, static_cast<double>(send));
}

auto Engine::part_state(PartId part) const noexcept -> PartState {
    const auto channel = mixer_.channel(part);
    const auto sounds = part_sounds(part);
    const auto raw_index = sound_slots_[part_index(part)].load(std::memory_order_relaxed);
    const auto layer_total =
        std::clamp(layer_slots_[part_index(part)].load(std::memory_order_relaxed).count, 1,
                   max_layers_per_part);
    if (raw_index >= 0 && static_cast<std::size_t>(raw_index) < sounds.size()) {
        const auto &sound = sounds[static_cast<std::size_t>(raw_index)];
        return PartState{channel.gain,       channel.pan, channel.muted, channel.solo,
                         channel.delay_send, sound.id,    sound.label,   layer_total};
    }
    if (raw_index >= 0) {
        const auto ext_offset = static_cast<std::size_t>(raw_index) - sounds.size();
        if (ext_offset < extended_sound_catalog.size()) {
            const auto &sound = extended_sound_catalog[ext_offset];
            return PartState{channel.gain,       channel.pan, channel.muted, channel.solo,
                             channel.delay_send, sound.id,    sound.label,   layer_total};
        }
    }
    const auto &sound = sounds.front();
    return PartState{channel.gain,       channel.pan, channel.muted, channel.solo,
                     channel.delay_send, sound.id,    sound.label,   layer_total};
}

auto Engine::any_solo() const noexcept -> bool {
    return mixer_.any_solo();
}

// ─── Sound replacement ──────────────────────────────────────────────────────

void Engine::set_part_sound(PartId part, std::string_view sound_id) noexcept {
    const auto *sound = find_sound(part, sound_id);
    if (sound == nullptr) {
        return; // Unknown id: keep the current sound, never half-apply.
    }
    set_part_tone(part, sound->tone, sound_index(part, sound_id), sound->id);

    // The drum part's "sound" is a whole kit of one-shots, not a single tone.
    // The kit is requested here and installed by the audio thread: loading it
    // rewrites voice filters, which must never race with a render.
    if (part == PartId::drums) {
        if (const auto kit = drum_kit_index(sound_id); kit >= 0) {
            kit_request_.store(kit, std::memory_order_relaxed);
            kit_dirty_.store(true, std::memory_order_release);
        }
    }
}

void Engine::set_part_tone(PartId part, const PartTone &tone, int sound_index,
                           std::string_view sound_id) noexcept {
    const auto index = part_index(part);

    // A single tone replaces the whole stack: a caller that asks for one sound
    // must never inherit stale overlays from a patch.
    PartLayerSet stack{};
    stack.layers[0].tone = tone;
    stack.layers[0].gain = 1.0;
    stack.layers[0].pan = 0.0;
    stack.layers[0].enabled = true;
    stack.layers[0].sound_id = sound_id;
    stack.count = 1;
    layer_slots_[index].store(stack, std::memory_order_relaxed);
    layers_dirty_[index].store(true, std::memory_order_release);

    tone_slots_[index].store(tone, std::memory_order_relaxed);
    if (sound_index >= 0) {
        sound_slots_[index].store(sound_index, std::memory_order_relaxed);
    }
    tone_dirty_[index].store(true, std::memory_order_release);
}

void Engine::set_part_layers(PartId part, const PartLayerSet &layers) noexcept {
    const auto index = part_index(part);
    PartLayerSet sanitised{};
    sanitised.count = std::clamp(layers.count, 1, max_layers_per_part);
    if (!layers.layers[0].enabled && sanitised.count > 0) {
        // A stack without a primary would be silent: keep the currently
        // installed primary rather than publishing a hole.
        sanitised.count = 1;
        sanitised.layers[0] = layer_slots_[index].load(std::memory_order_relaxed).layers[0];
    } else {
        for (int layer = 0; layer < sanitised.count; ++layer) {
            auto spec = layers.layers[static_cast<std::size_t>(layer)];
            spec.gain = std::clamp(spec.gain, 0.0, 2.0);
            spec.pan = std::clamp(spec.pan, -1.0, 1.0);
            spec.transpose = std::clamp(spec.transpose, -48, 48);
            spec.detune_cents = std::clamp(spec.detune_cents, -100.0, 100.0);
            spec.enabled = true;
            sanitised.layers[static_cast<std::size_t>(layer)] = spec;
        }
    }

    tone_slots_[index].store(sanitised.layers[0].tone, std::memory_order_relaxed);
    layer_slots_[index].store(sanitised, std::memory_order_relaxed);
    layers_dirty_[index].store(true, std::memory_order_release);
    tone_dirty_[index].store(true, std::memory_order_release);
}

auto Engine::part_layers(PartId part) const noexcept -> PartLayerSet {
    return layer_slots_[part_index(part)].load(std::memory_order_relaxed);
}

auto Engine::part_sound_id(PartId part) const noexcept -> std::string_view {
    return part_state(part).sound_id;
}

auto Engine::drum_kit_id() const noexcept -> std::string_view {
    return drums_.kit_id();
}

// ─── Patches ────────────────────────────────────────────────────────────────

void Engine::apply_patch(const Patch &patch) noexcept {
    for (const auto part : all_parts) {
        const auto index = static_cast<std::size_t>(static_cast<int>(part));
        const auto &setup = patch.parts[index];

        // Build the whole stack first, then publish it once: a patch with a bad
        // overlay must not half-apply a part.
        PartLayerSet stack{};
        const auto *primary = find_sound(part, setup.sound_id);
        if (primary != nullptr) {
            stack.layers[0].tone = primary->tone;
            stack.layers[0].sound_id = primary->id;
        } else {
            stack.layers[0].tone =
                layer_slots_[index].load(std::memory_order_relaxed).layers[0].tone;
        }
        stack.layers[0].gain = 1.0;
        stack.layers[0].pan = 0.0;
        stack.layers[0].transpose = 0;
        stack.layers[0].detune_cents = 0.0;
        stack.layers[0].enabled = true;
        stack.count = 1;

        for (const auto &wanted : setup.layers) {
            if (wanted.sound_id.empty()) {
                continue;
            }
            if (stack.count >= max_layers_per_part) {
                break;
            }
            const auto *overlay = find_sound(part, wanted.sound_id);
            if (overlay == nullptr) {
                continue; // Skip a bad overlay; never half-apply the rest.
            }
            auto &slot = stack.layers[static_cast<std::size_t>(stack.count)];
            slot.tone = overlay->tone;
            slot.gain = wanted.gain;
            slot.pan = wanted.pan;
            slot.transpose = wanted.transpose;
            slot.detune_cents = wanted.detune_cents;
            slot.enabled = true;
            slot.sound_id = overlay->id;
            ++stack.count;
        }

        set_part_layers(part, stack);
        if (primary != nullptr) {
            sound_slots_[index].store(sound_index(part, primary->id), std::memory_order_relaxed);
        }
        if (part == PartId::drums) {
            if (const auto kit = drum_kit_index(setup.sound_id); kit >= 0) {
                kit_request_.store(kit, std::memory_order_relaxed);
                kit_dirty_.store(true, std::memory_order_release);
            }
        }
        mixer_.set_gain(part, setup.gain);
        mixer_.set_pan(part, setup.pan);
        mixer_.set_muted(part, false);
        mixer_.set_solo(part, false);
        mixer_.set_delay_send(part, setup.delay_send);
    }

    set_style_tilt(patch.tilt);
    set_fx(patch.fx);
    set_master_gain(static_cast<float>(patch.master_gain));
    set_master_strip(patch.strip);
    set_delay_strip(patch.delay);
    patch_slot_.store(patch_index(patch.id), std::memory_order_relaxed);
}

auto Engine::active_patch_id() const noexcept -> std::string_view {
    const auto slot = patch_slot_.load(std::memory_order_relaxed);
    if (slot < 0) {
        return {};
    }
    if (static_cast<std::size_t>(slot) >= patch_catalog.size()) {
        return {};
    }
    return patch_catalog[static_cast<std::size_t>(slot)].id;
}

void Engine::set_engine(SynthEngine engine) noexcept {
    engine_request_.store(engine, std::memory_order_relaxed);
}

auto Engine::engine_mode() const noexcept -> SynthEngine {
    return engine_request_.load(std::memory_order_relaxed);
}

auto Engine::effective_tone(const PartTone &tone, StyleTilt tilt,
                            SynthEngine engine) const noexcept -> PartTone {
    PartTone result = tone;
    const auto brightness = std::clamp(tilt.brightness, 0.0, 1.0);
    const auto width = std::clamp(tilt.width, 0.0, 1.0);
    const auto character = std::clamp(tilt.character, 0.0, 1.0);

    switch (engine) {
    case SynthEngine::dexed:
        result.kind = VoiceKind::dx6;
        result.waveform = Waveform::sine;
        result.sub_level = 0.0;
        break;
    case SynthEngine::helm:
        result.kind = VoiceKind::wavetable;
        result.waveform = Waveform::saw;
        result.sub_level = std::max(result.sub_level, 0.25);
        break;
    case SynthEngine::native:
        break;
    }

    result.cutoff_hz = std::clamp(tone.cutoff_hz * std::pow(8.0, brightness - 0.5), 120.0,
                                  config_.sample_rate * 0.45);
    result.unison_cents = std::clamp(tone.unison_cents * (0.4 + 1.6 * width), 0.0, 50.0);
    result.unison_spread = std::clamp(tone.unison_spread * (0.3 + 0.7 * width), 0.0, 1.0);
    result.drive = std::clamp(tone.drive * (0.8 + 0.6 * character), 0.1, 6.0);
    return result;
}

void Engine::apply_pending(PartId part) noexcept {
    const auto index = part_index(part);
    const auto requested = layer_slots_[index].load(std::memory_order_relaxed);
    const auto tilt = tilt_slot_.load(std::memory_order_relaxed);

    auto stack = effective_layers_[index];
    stack.count = std::clamp(requested.count, 1, max_layers_per_part);
    for (int layer = 0; layer < stack.count; ++layer) {
        auto spec = requested.layers[static_cast<std::size_t>(layer)];
        spec.tone = effective_tone(spec.tone, tilt, engine_mode_);
        stack.layers[static_cast<std::size_t>(layer)] = spec;
    }

    effective_layers_[index] = stack;
    effective_[index] = stack.layers[0].tone;
    send_amount_[index] = effective_[index].reverb_send;

    for (auto &voice : voices_) {
        if (voice.part() == part) {
            const auto layer = std::clamp(voice.layer_index(), 0, stack.count - 1);
            voice.set_tone(stack.layers[static_cast<std::size_t>(layer)].tone);
        }
    }
}

// ─── Telemetry ──────────────────────────────────────────────────────────────

auto Engine::active_voices() const noexcept -> int {
    int count = 0;
    for (const auto &voice : voices_) {
        if (voice.active()) {
            ++count;
        }
    }
    return count;
}

auto Engine::part_peak(PartId part) const noexcept -> float {
    return mixer_.peak(part);
}

auto Engine::master_peak() const noexcept -> float {
    return mixer_.master_peak();
}

auto Engine::part_rms(PartId part) const noexcept -> float {
    return mixer_.rms(part);
}

auto Engine::master_rms() const noexcept -> float {
    return mixer_.master_rms();
}

auto Engine::analyse(SpectrumFrame &frame) const noexcept -> bool {
    frame = SpectrumFrame{};
    const auto written = ring_written_.load(std::memory_order_acquire);
    if (written < static_cast<std::uint64_t>(analysis_window)) {
        return false;
    }

    // Best-effort snapshot of the most recent window. The audio thread only
    // overwrites the oldest samples of a 4096-sample ring, so a concurrent read
    // can at worst splice two blocks — acceptable for a visualiser, and never
    // touched by the audio path.
    const auto start = written - static_cast<std::uint64_t>(analysis_window);
    std::array<Sample, analysis_window> window{};
    for (std::size_t index = 0; index < window.size(); ++index) {
        const auto position = (start + static_cast<std::uint64_t>(index)) % ring_size;
        window[index] = ring_[static_cast<std::size_t>(position)];
    }

    analyse_spectrum(window, config_.sample_rate, frame);
    frame.frame = analysis_frame_.load(std::memory_order_relaxed);
    return true;
}

// ─── Rendering ──────────────────────────────────────────────────────────────

void Engine::set_audio_chain(IAudioChain *chain) noexcept {
    audio_chain_.store(chain, std::memory_order_release);
}

void Engine::render(Sample *left, Sample *right, int frames) noexcept {
    if (left == nullptr || right == nullptr || frames <= 0) {
        return;
    }

    // Long blocks are split so the part buses never need a bigger allocation
    // than max_block_size, and the audio thread stays allocation-free.
    int offset = 0;
    while (offset < frames) {
        const auto count = std::min(max_block_size, frames - offset);
        render_block(left + offset, right + offset, count);
        offset += count;
    }
}

void Engine::render_block(Sample *left, Sample *right, int frames) noexcept {
    if (left == nullptr || right == nullptr || frames <= 0) {
        return;
    }

    // ---- Pull every parameter across the thread boundary once per block ----
    apply_pending_kit();

    const auto requested_engine = engine_request_.load(std::memory_order_relaxed);
    if (requested_engine != engine_mode_) {
        engine_mode_ = requested_engine;
        for (const auto part : all_parts) {
            tone_dirty_[part_index(part)].store(true, std::memory_order_relaxed);
        }
    }

    const bool tilt_changed = tilt_dirty_.exchange(false, std::memory_order_acq_rel);
    for (const auto part : all_parts) {
        const auto index = part_index(part);
        if (tilt_changed || tone_dirty_[index].exchange(false, std::memory_order_acq_rel)) {
            apply_pending(part);
        }
    }

    // P3 mod overrides: seqlock read, advance LFOs per block, apply simple offsets
    ModOverrideState mod{};
    {
        for (int ri = 0; ri < 4; ++ri) {
            uint32_t s1 = mod_seq_.load(std::memory_order_acquire);
            if (s1 & 1u) continue;
            mod = mod_write_;
            uint32_t s2 = mod_seq_.load(std::memory_order_acquire);
            if (s1 == s2) break;
        }
    }
    double mod_lfo[ModOverrideState::kLfos]{};
    for (int li = 0; li < ModOverrideState::kLfos; ++li) {
        const auto &lfo = mod.lfos[static_cast<std::size_t>(li)];
        if (lfo.enabled) {
            mod_lfo_phase_[static_cast<std::size_t>(li)] += (lfo.rate_hz * static_cast<double>(frames)) / std::max(1.0, config_.sample_rate);
            mod_lfo_phase_[static_cast<std::size_t>(li)] -= std::floor(mod_lfo_phase_[static_cast<std::size_t>(li)]);
            const double ph = mod_lfo_phase_[static_cast<std::size_t>(li)];
            double w = std::sin(ph * 6.283185307179586);
            if (lfo.shape == 1) w = ph < 0.5 ? 1.0 : -1.0;
            else if (lfo.shape == 2) w = 2.0 * ph - 1.0;
            mod_lfo[li] = w * std::clamp(lfo.depth, 0.0, 1.0);
        } else {
            mod_lfo[li] = 0.0;
        }
    }
    double modDst[9]{}; // 1..8 mapped
    for (int si = 0; si < ModOverrideState::kSlots; ++si) {
        const auto &sl = mod.slots[static_cast<std::size_t>(si)];
        if (!sl.enabled || sl.source <= 0 || sl.destination <= 0 || sl.destination > 8) continue;
        double src = 0.0;
        if (sl.source == 1) src = mod_lfo[0];
        else if (sl.source == 2) src = mod_lfo[1];
        else if (sl.source == 3) src = 1.0; // env placeholder: static positive
        else if (sl.source == 4) src = 1.0; // macro placeholder
        modDst[sl.destination] += src * std::clamp(sl.amount, -1.0, 1.0);
    }
    auto mcl = [](double v, double lo, double hi) { return std::clamp(v, lo, hi); };

    const double modWidth = mcl(width_request_.load(std::memory_order_relaxed) + modDst[2] * 0.5, 0.0, 2.0);
    const double modSpace = mcl(reverb_mix_request_.load(std::memory_order_relaxed) + modDst[4] * 0.35, 0.0, 1.0);
    const double modMotion = modDst[5];
    const double modDrive = modDst[6];
    const double modDepth = modDst[7];
    const double modTone = modDst[8];
    const double modBright = modDst[1];
    const double modCharacter = modDst[3];

    chorus_.set_mix(mcl(chorus_mix_request_.load(std::memory_order_relaxed) + modMotion * 0.3, 0.0, 1.0));
    chorus_.set_rate(chorus_rate_request_.load(std::memory_order_relaxed));

    fx::FlangerParams flanger_params{};
    flanger_params.mix = flanger_mix_request_.load(std::memory_order_relaxed);
    flanger_params.rate_hz = flanger_rate_request_.load(std::memory_order_relaxed);
    flanger_params.depth = flanger_depth_request_.load(std::memory_order_relaxed);
    flanger_params.feedback = flanger_feedback_request_.load(std::memory_order_relaxed);
    flanger_.set_params(flanger_params);

    fx::PhaserParams phaser_params{};
    phaser_params.mix = phaser_mix_request_.load(std::memory_order_relaxed);
    phaser_params.rate_hz = phaser_rate_request_.load(std::memory_order_relaxed);
    phaser_params.depth = phaser_depth_request_.load(std::memory_order_relaxed);
    phaser_params.feedback = phaser_feedback_request_.load(std::memory_order_relaxed);
    phaser_.set_params(phaser_params);

    fx::StereoWidthParams width_params{};
    width_params.width = modWidth;
    width_stage_.set_params(width_params);

    tape_.set_mix(tape_mix_request_.load(std::memory_order_relaxed));
    tape_.set_drive(mcl(tape_drive_request_.load(std::memory_order_relaxed) + modDrive * 1.5, 0.1, 20.0));
    noise_.set_hiss(hiss_request_.load(std::memory_order_relaxed));
    noise_.set_hum(hum_request_.load(std::memory_order_relaxed));
    reverb_.set_size(reverb_size_request_.load(std::memory_order_relaxed));
    reverb_.set_damping(reverb_damping_request_.load(std::memory_order_relaxed));
    crusher_.set_bits(crusher_bits_request_.load(std::memory_order_relaxed));
    crusher_.set_hold(crusher_hold_request_.load(std::memory_order_relaxed));
    master_.set_target(master_gain_request_.load(std::memory_order_relaxed));

    float voice_load = 0.0f;
    for (const auto &voice : voices_) {
        if (voice.active()) {
            voice_load += static_cast<float>(voice.envelope_level() * voice.layer_gain());
        }
    }
    psu_.tick(analog::clampf(voice_load * 0.25f, 0.0f, 1.0f));
    const auto psu_gain = psu_.gainScale();

    // The strip recomputes coefficients only when a control actually moved, so
    // a strip nobody touches costs three biquads and nothing else.
    {
        auto sp = strip_request_.load(std::memory_order_relaxed);
        sp.low_db = mcl(sp.low_db + (-modTone) * 2.0 + modBright * 1.0, -12.0, 12.0);
        sp.high_db = mcl(sp.high_db + modTone * 3.0 + modBright * 2.0 - modCharacter * 1.0, -12.0, 12.0);
        master_strip_.set_params(sp);
        strip_dirty_.exchange(false, std::memory_order_acq_rel);
    }
    {
        auto dp = delay_request_.load(std::memory_order_relaxed);
        dp.enabled = dp.enabled || std::abs(modDepth) > 0.001;
        dp.mix = mcl(dp.mix + std::max(0.0, modDepth) * 0.35, 0.0, 1.0);
        delay_.set_params(dp);
        delay_dirty_.exchange(false, std::memory_order_acq_rel);
    }

    const auto crusher_on = crusher_request_.load(std::memory_order_relaxed);
    const auto reverb_mix = modSpace;
    const auto tape_mix = tape_mix_request_.load(std::memory_order_relaxed);

    // Mute/solo/pan resolve here, once per block, so a fader move is one atomic
    // store and the audio thread decides what "audible" means.
    const bool solo_active = mixer_.any_solo();
    for (const auto part : all_parts) {
        const auto index = part_index(part);
        const auto channel = mixer_.channel(part);
        const bool audible = !channel.muted && (!solo_active || channel.solo);
        part_gain_[index].set_target(audible ? channel.gain : 0.0);
        const auto angle = (channel.pan + 1.0) * 0.25 * pi;
        part_pan_l_[index].set_target(std::cos(angle));
        part_pan_r_[index].set_target(std::sin(angle));
        delay_sends_[index] = channel.delay_send;
    }

    // ---- Render every part into its own stereo bus -------------------------
    for (const auto part : all_parts) {
        const auto index = part_index(part);
        std::fill_n(part_l_[index].begin(), frames, 0.0F);
        std::fill_n(part_r_[index].begin(), frames, 0.0F);
    }

    for (auto &voice : voices_) {
        if (!voice.active()) {
            continue;
        }
        const auto index = part_index(voice.part());
        voice.render(part_l_[index].data(), part_r_[index].data(), frames);
    }
    const auto drum_index = part_index(PartId::drums);
    drums_.render(part_l_[drum_index].data(), part_r_[drum_index].data(), frames);

    // ---- Sum, drive, space -------------------------------------------------
    std::array<float, part_count> peaks{};
    std::array<double, part_count> energy{};
    float master_peak = 0.0F;
    double master_energy = 0.0;
    auto write_cursor = ring_written_.load(std::memory_order_relaxed);

    for (int frame = 0; frame < frames; ++frame) {
        double mix_left = 0.0;
        double mix_right = 0.0;
        double send_left = 0.0;
        double send_right = 0.0;
        double delay_left = 0.0;
        double delay_right = 0.0;

        for (std::size_t index = 0; index < static_cast<std::size_t>(part_count); ++index) {
            const auto gain = part_gain_[index].next();
            const auto gain_left = gain * part_pan_l_[index].next();
            const auto gain_right = gain * part_pan_r_[index].next();
            const auto value_left =
                static_cast<double>(part_l_[index][static_cast<std::size_t>(frame)]) * gain_left;
            const auto value_right =
                static_cast<double>(part_r_[index][static_cast<std::size_t>(frame)]) * gain_right;
            mix_left += value_left;
            mix_right += value_right;

            const auto magnitude =
                static_cast<float>(std::max(std::abs(value_left), std::abs(value_right)));
            peaks[index] = std::max(peaks[index], magnitude);
            energy[index] += value_left * value_left + value_right * value_right;

            const auto send = send_amount_[index];
            send_left += value_left * send;
            send_right += value_right * send;

            const auto delay_send = delay_sends_[index];
            delay_left += value_left * delay_send;
            delay_right += value_right * delay_send;
        }

        const auto mid = 0.5 * (mix_left + mix_right);
        if (tape_mix > 0.0) {
            // Character processing sits on the mid only: the side signal keeps
            // the stereo image the mixer just built.
            const auto processed = static_cast<double>(tape_.process(static_cast<Sample>(mid)));
            const auto delta = processed - mid;
            mix_left += delta;
            mix_right += delta;
        }
        if (crusher_on) {
            const auto processed = static_cast<double>(crusher_.process(static_cast<Sample>(mid)));
            const auto delta = processed - mid;
            mix_left += delta;
            mix_right += delta;
        }

        Sample out_left = 0.0F;
        Sample out_right = 0.0F;
        chorus_.process_stereo(static_cast<Sample>(mix_left), static_cast<Sample>(mix_right),
                               out_left, out_right);

        // The rack's stereo modules sit after the ensemble: flanger, phaser,
        // then the mid/side width stage with its mono-bass guard. Every one of
        // them is a hard bypass at its factory setting, so a rack nobody has
        // dialled in costs nothing and changes nothing.
        Sample rack_left = out_left;
        Sample rack_right = out_right;
        flanger_.process_stereo(out_left, out_right, rack_left, rack_right);
        phaser_.process_stereo(rack_left, rack_right, rack_left, rack_right);
        width_stage_.process_stereo(rack_left, rack_right);

        Sample wet_left = 0.0F;
        Sample wet_right = 0.0F;
        reverb_.process_send(static_cast<Sample>(send_left), static_cast<Sample>(send_right),
                             wet_left, wet_right);

        double delay_wet_left = 0.0;
        double delay_wet_right = 0.0;
        delay_.process_send(delay_left, delay_right, delay_wet_left, delay_wet_right);

        double strip_left = static_cast<double>(rack_left) +
                            static_cast<double>(wet_left) * reverb_mix + delay_wet_left;
        double strip_right = static_cast<double>(rack_right) +
                             static_cast<double>(wet_right) * reverb_mix + delay_wet_right;
        master_strip_.process(strip_left, strip_right);

        const auto gain = master_.next() * psu_gain;
        const auto noise_value = static_cast<double>(noise_.process());
        const auto stage_left = output_l_.process(
            static_cast<float>(strip_left * gain + noise_value), 0.32f,
            static_cast<float>(config_.sample_rate));
        const auto stage_right = output_r_.process(
            static_cast<float>(strip_right * gain + noise_value), 0.32f,
            static_cast<float>(config_.sample_rate));
        // The finished mix gets a 1 Hz DC servo: asymmetric drive and
        // oscillator shapes can leave a constant offset that eats headroom and
        // becomes a thump at transport boundaries. Sanitise first so a NaN can
        // never poison the filter state.
        double final_left = static_cast<double>(sanitise(stage_left));
        double final_right = static_cast<double>(sanitise(stage_right));
        if (final_left == 0.0 && final_right == 0.0) {
            // A stopped transport should not leave the servo's low-frequency
            // tail ringing into the next block.
            if (++dc_silence_frames_ >= 64) {
                dc_blocker_.reset();
                dc_silence_frames_ = 0;
            }
        } else {
            dc_silence_frames_ = 0;
        }
        dc_blocker_.process(final_left, final_right);
        out_left = sanitise(static_cast<Sample>(final_left));
        out_right = sanitise(static_cast<Sample>(final_right));

        left[frame] = out_left;
        right[frame] = out_right;
        master_peak = std::max(master_peak, std::max(std::abs(out_left), std::abs(out_right)));
        master_energy +=
            static_cast<double>(out_left) * out_left + static_cast<double>(out_right) * out_right;

        ring_[static_cast<std::size_t>(write_cursor % ring_size)] =
            sanitise(0.5F * (out_left + out_right));
        ++write_cursor;
    }

    // The host's post-master chain (sandboxed components) hears the finished
    // block. The master peak is recomputed over its output so the meter shows
    // what is actually audible, not what the engine produced before the chain.
    if (auto *chain = audio_chain_.load(std::memory_order_acquire); chain != nullptr) {
        chain->process(left, right, frames);
        master_peak = 0.0F;
        master_energy = 0.0;
        for (int frame = 0; frame < frames; ++frame) {
            master_peak =
                std::max(master_peak, std::max(std::abs(left[frame]), std::abs(right[frame])));
            master_energy += static_cast<double>(left[frame]) * left[frame] +
                             static_cast<double>(right[frame]) * right[frame];
        }
    }

    const auto frames_f = static_cast<double>(frames);
    for (const auto part : all_parts) {
        const auto index = part_index(part);
        mixer_.store_peak(part, peaks[index]);
        mixer_.store_rms(part, static_cast<float>(std::sqrt(energy[index] / (2.0 * frames_f))));
    }
    mixer_.store_master_peak(master_peak);
    mixer_.store_master_rms(static_cast<float>(std::sqrt(master_energy / (2.0 * frames_f))));
    strip_reduction_.store(static_cast<float>(master_strip_.gain_reduction_db()),
                           std::memory_order_relaxed);
    limiter_reduction_.store(static_cast<float>(master_strip_.limiter_gain_reduction_db()),
                             std::memory_order_relaxed);

    ring_written_.store(write_cursor, std::memory_order_release);
    analysis_frame_.fetch_add(1, std::memory_order_relaxed);
}

} // namespace selfsynth::engine
