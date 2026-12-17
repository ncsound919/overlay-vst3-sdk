#include "selfsynth/engine/voice.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine {
namespace {

auto cents_to_ratio(double cents) noexcept -> double {
    return std::pow(2.0, cents / 1200.0);
}

/// Allpass coefficient for the stiffness filter (Jaffe-Smith 1983).
/// `c` controls inharmonicity: 0 = pure KS, 1 = maximum stiffness.
[[nodiscard]] constexpr auto stiffness_coeff(double c) noexcept -> double {
    // Keep denominator away from zero; c is clamped to [0, 0.5] by callers.
    return (1.0 - c) / (1.0 + c);
}

/// One-pole allpass in-place.
[[nodiscard]] inline auto allpass_tick(double x, double &state, double coeff) noexcept -> double {
    const auto y = coeff * x + state - coeff * state;
    state = x;
    return y;
}

} // namespace

void SynthVoice::prepare(double sample_rate, std::uint64_t seed) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    oscillator_l_.prepare(sample_rate_);
    oscillator_r_.prepare(sample_rate_);
    sub_.prepare(sample_rate_);
    modulator_.prepare(sample_rate_);
    for (auto &op : dx_ops_) {
        op.prepare(sample_rate_);
        op.set_waveform(Waveform::sine);
    }
    wavetable_a_.prepare(sample_rate_);
    wavetable_b_.prepare(sample_rate_);
    filter_l_.prepare(sample_rate_);
    filter_r_.prepare(sample_rate_);
    ladder_l_.prepare(sample_rate_);
    ladder_r_.prepare(sample_rate_);
    envelope_.prepare(sample_rate_);
    lfo_.prepare(sample_rate_);
    drift_.prepare(sample_rate_, seed);
    lfo_.set_rate(4.5);
    lfo_.set_seed(seed);
    sample_player_.prepare(sample_rate_);
    sample_player_.set_buffer(&default_oneshot_buffer());
    set_tone(tone_);
    kill();
}

void SynthVoice::set_tone(const PartTone &tone) noexcept {
    tone_ = tone;

    cutoff_hz_ = std::clamp(tone.cutoff_hz, 20.0, sample_rate_ * 0.45);
    filter_l_.set_cutoff(cutoff_hz_);
    filter_r_.set_cutoff(std::min(cutoff_hz_ * 1.011, sample_rate_ * 0.45));
    filter_l_.set_resonance(tone.resonance);
    filter_r_.set_resonance(tone.resonance);
    // Both filter models always track the tone, so swapping the model on a
    // sounding voice retunes in place instead of resetting the character.
    ladder_l_.set_cutoff(cutoff_hz_);
    ladder_r_.set_cutoff(std::min(cutoff_hz_ * 1.011, sample_rate_ * 0.45));
    ladder_l_.set_resonance(tone.resonance);
    ladder_r_.set_resonance(tone.resonance);
    ladder_l_.set_drive(tone.drive);
    ladder_r_.set_drive(tone.drive);

    oscillator_l_.set_waveform(tone.waveform);
    oscillator_r_.set_waveform(tone.waveform);
    oscillator_l_.set_pulse_width(tone.pulse_width);
    oscillator_r_.set_pulse_width(tone.pulse_width);
    sub_.set_waveform(Waveform::square);
    modulator_.set_waveform(Waveform::sine);

    wavetable_a_.set_table(wavetables().saw.data());
    wavetable_b_.set_table(wavetables().square.data());

    envelope_.set_attack(tone.attack);
    envelope_.set_decay(tone.decay);
    envelope_.set_sustain(tone.sustain);
    envelope_.set_release(tone.release);

    const auto spread = std::clamp(tone.unison_spread, 0.0, 1.0);
    // Equal-power split; at spread 0 both channels carry the same signal.
    spread_left_ = std::sqrt(0.5 * (1.0 + spread));
    spread_right_ = std::sqrt(0.5 * (1.0 - spread));
}

void SynthVoice::set_layer(int index, double gain, double pan, double detune_cents) noexcept {
    layer_index_ = index;
    layer_gain_ = std::clamp(gain, 0.0, 2.0);
    layer_detune_cents_ = std::clamp(detune_cents, -100.0, 100.0);

    const auto clamped = std::clamp(pan, -1.0, 1.0);
    if (clamped == 0.0) {
        // Exact neutrality: the single-layer render path must stay bit-identical.
        layer_left_ = 1.0;
        layer_right_ = 1.0;
        return;
    }
    constexpr double pi = 3.14159265358979323846;
    const auto angle = (clamped + 1.0) * 0.25 * pi;
    // Normalised equal-power law: centre is 1.0, hard edges are 2.0 / 0.0.
    const auto normalise = std::sqrt(2.0);
    layer_left_ = std::cos(angle) * normalise;
    layer_right_ = std::sin(angle) * normalise;
}

void SynthVoice::pluck_excite() noexcept {
    const auto frequency = std::clamp(base_frequency_, 20.0, sample_rate_ * 0.45);
    pluck_length_ = static_cast<std::size_t>(
        std::clamp(sample_rate_ / frequency, 2.0, static_cast<double>(pluck_buffer_size - 2)));

    // Feedback per period for the requested ring time; clamped so a very short
    // decay cannot become an unstable loop.
    const auto ring = std::max(0.05, tone_.decay);
    pluck_damping_ = std::clamp(std::exp(-1.0 / (frequency * ring)), 0.50, 0.9995);

    const auto cutoff = std::clamp(tone_.cutoff_hz, 200.0, sample_rate_ * 0.45);
    pluck_brightness_ = std::clamp(cutoff / (cutoff + sample_rate_ * 0.5), 0.02, 0.6);

    // Deterministic excitation: the same note on the same voice stamp rings the
    // same way every render, so golden fixtures stay comparable.
    auto state = 0x9E3779B9U ^ static_cast<std::uint32_t>(midi_note_ * 64.0) ^
                 static_cast<std::uint32_t>(started_at_ * 2654435761U);
    double filtered = 0.0;
    double peak = 0.0;
    for (std::size_t index = 0; index < pluck_length_; ++index) {
        state = state * 1664525U + 1013904223U;
        const auto white = static_cast<double>(state & 0xFFFFU) / 32767.5 - 1.0;
        filtered += (white - filtered) * pluck_brightness_;
        pluck_buffer_[index] = filtered;
        peak = std::max(peak, std::abs(filtered));
    }
    if (peak > 0.0) {
        const auto scale = 0.9 / peak;
        for (std::size_t index = 0; index < pluck_length_; ++index) {
            pluck_buffer_[index] *= scale;
        }
    }
    pluck_index_ = 0;
    pluck_silence_ = 0;
}

auto SynthVoice::pluck_next() noexcept -> double {
    const auto index = pluck_index_ % pluck_length_;
    const auto next = (index + 1) % pluck_length_;
    const auto current = pluck_buffer_[index];
    pluck_buffer_[index] = 0.5 * (current + pluck_buffer_[next]) * pluck_damping_;
    pluck_index_ = next;
    return current;
}

auto SynthVoice::pluck_next_bowed(double bow_pressure, double envelope_level) noexcept -> double {
    const auto index = pluck_index_ % pluck_length_;
    const auto next = (index + 1) % pluck_length_;
    const auto current = pluck_buffer_[index];

    // Jaffe-Smith bowed KS string:
    // 1. Dispersion / averaging low-pass
    auto string_sample = 0.5 * (current + pluck_buffer_[next]);

    // 2. String stiffness allpass filter
    constexpr double stiffness = 0.15;
    string_sample = allpass_tick(string_sample, bow_allpass_state_, stiffness_coeff(stiffness));

    // 3. Bow friction excitation (stick-slip friction)
    if (envelope_level > 0.005 && bow_pressure > 0.0) {
        const auto bow_v = 0.25 * envelope_level * static_cast<double>(velocity_);
        const auto delta_v = bow_v - string_sample;
        const auto friction = std::tanh(delta_v * (2.0 + 3.0 * bow_pressure)) * 0.45 * bow_pressure;
        string_sample += friction;
    }

    // 4. Soft limiter in loop to prevent runaway during sustained bowing
    string_sample = std::tanh(string_sample * 1.08) * 0.92;

    const auto effective_damping =
        (envelope_level > 0.005 && bow_pressure > 0.0) ? 0.9998 : pluck_damping_;
    pluck_buffer_[index] = string_sample * effective_damping;
    pluck_index_ = next;

    // 5. Wood body cavity resonance color (~220 Hz low body shelf)
    body_bq_x1_ = 0.85 * body_bq_x1_ + 0.15 * string_sample;
    return 0.65 * string_sample + 0.35 * body_bq_x1_;
}

void SynthVoice::note_on(double midi, float velocity) noexcept {
    midi_note_ = midi;
    base_frequency_ = midi_to_frequency(midi);
    if (layer_detune_cents_ != 0.0) {
        base_frequency_ *= cents_to_ratio(layer_detune_cents_);
    }
    velocity_ = std::clamp(velocity, 0.0F, 1.0F);
    active_ = true;

    oscillator_l_.reset(0.0);
    oscillator_r_.reset(0.37);
    sub_.reset(0.5);
    modulator_.reset(0.0);
    for (std::size_t index = 0; index < dx_ops_.size(); ++index) {
        dx_ops_[index].reset(0.13 * static_cast<double>(index));
    }
    dx_feedback_ = 0.0;
    wavetable_a_.reset(0.0);
    wavetable_b_.reset(0.25);
    filter_l_.reset();
    filter_r_.reset();
    ladder_l_.reset();
    ladder_r_.reset();
    envelope_.note_on();
    drift_.reset();

    if (tone_.kind == VoiceKind::pluck) {
        pluck_excite();
    }
    if (tone_.kind == VoiceKind::bowed) {
        pluck_excite();
        bow_allpass_state_ = 0.0;
        body_bq_x1_ = body_bq_x2_ = body_bq_y1_ = body_bq_y2_ = 0.0;
    }
    if (tone_.kind == VoiceKind::oneshot) {
        sample_player_.note_on(midi, velocity);
    }

    const auto detune = cents_to_ratio(tone_.unison_cents * 0.5);
    oscillator_l_.set_frequency(base_frequency_ * detune);
    oscillator_r_.set_frequency(base_frequency_ / detune);
    sub_.set_frequency(base_frequency_ * 0.5);
    modulator_.set_frequency(base_frequency_ * tone_.fm_ratio);
}

void SynthVoice::note_off() noexcept {
    envelope_.note_off();
}

void SynthVoice::kill() noexcept {
    active_ = false;
    envelope_.reset();
    filter_l_.reset();
    filter_r_.reset();
    ladder_l_.reset();
    ladder_r_.reset();
    oscillator_l_.reset(0.0);
    oscillator_r_.reset(0.0);
    sub_.reset(0.0);
    modulator_.reset(0.0);
    for (auto &op : dx_ops_) {
        op.reset(0.0);
    }
    dx_feedback_ = 0.0;
    wavetable_a_.reset(0.0);
    wavetable_b_.reset(0.0);
    bow_allpass_state_ = 0.0;
    body_bq_x1_ = body_bq_x2_ = body_bq_y1_ = body_bq_y2_ = 0.0;
    sample_player_.kill();
}

auto SynthVoice::next_pair(double envelope_level) noexcept -> StereoPair {
    const auto drift = static_cast<double>(drift_.next());
    const auto vibrato = static_cast<double>(lfo_.next()) * 0.0015;
    const auto detune = cents_to_ratio(tone_.unison_cents * 0.5);

    oscillator_l_.set_frequency(base_frequency_ * (1.0 + vibrato + drift * 0.004) * detune);
    oscillator_r_.set_frequency(base_frequency_ * (1.0 - vibrato + drift * 0.004) / detune);
    sub_.set_frequency(base_frequency_ * 0.5 * (1.0 + drift * 0.002));
    modulator_.set_frequency(base_frequency_ * tone_.fm_ratio);

    const auto fm_vibrato = 1.0 + vibrato + drift * 0.002;
    // Carriers at 1/1/2, modulators at 1/2/3.5: a bright, bell-leaning stack
    // that still leaves the fundamental to the filter and envelope.
    constexpr std::array<double, 6> dx_ratios{1.0, 1.0, 2.0, 1.0, 3.5, 2.0};
    for (std::size_t index = 0; index < dx_ops_.size(); ++index) {
        dx_ops_[index].set_frequency(base_frequency_ * dx_ratios[index] * fm_vibrato);
    }
    wavetable_a_.set_frequency(base_frequency_ * detune * fm_vibrato);
    wavetable_b_.set_frequency(base_frequency_ / detune * (1.0 - vibrato));

    double source_left = 0.0;
    double source_right = 0.0;

    switch (tone_.kind) {
    case VoiceKind::analog: {
        const auto a = static_cast<double>(oscillator_l_.next());
        const auto b = static_cast<double>(oscillator_r_.next());
        const auto s = static_cast<double>(sub_.next()) * tone_.sub_level;
        source_left = 0.50 * a + 0.25 * b + s;
        source_right = 0.50 * b + 0.25 * a + s;
        break;
    }
    case VoiceKind::fm: {
        const auto modulator = static_cast<double>(modulator_.next());
        const auto index = 0.22 + 0.38 * envelope_level;
        source_left =
            0.80 * static_cast<double>(oscillator_l_.next(modulator * index + drift * 0.002));
        source_right =
            0.80 * static_cast<double>(oscillator_r_.next(-modulator * index - drift * 0.002));
        break;
    }
    case VoiceKind::chip: {
        if (tone_.pulse_width < 0.45) {
            const auto pwm =
                std::clamp(tone_.pulse_width + static_cast<double>(lfo_.next()) * 0.22, 0.05, 0.95);
            oscillator_l_.set_pulse_width(pwm);
            oscillator_r_.set_pulse_width(pwm);
        }
        const auto a = static_cast<double>(oscillator_l_.next());
        const auto b = static_cast<double>(oscillator_r_.next());
        const auto s = static_cast<double>(sub_.next()) * tone_.sub_level;
        source_left = 0.55 * a + 0.18 * b + s;
        source_right = 0.55 * b + 0.18 * a + s;
        break;
    }
    case VoiceKind::pluck: {
        // A plucked string is already a full spectrum: the filter would only
        // dull the attack, so the string feeds both channels directly.
        const auto string = pluck_next() * 1.6;
        source_left = string;
        source_right = string * (0.75 + 0.25 * static_cast<double>(tone_.unison_spread));
        break;
    }
    case VoiceKind::bowed: {
        const auto string = pluck_next_bowed(tone_.bow_pressure, envelope_level) * 1.5;
        source_left = string;
        source_right = string * (0.75 + 0.25 * static_cast<double>(tone_.unison_spread));
        break;
    }
    case VoiceKind::oneshot: {
        const auto s = static_cast<double>(sample_player_.next());
        source_left = s;
        source_right = s;
        break;
    }
    case VoiceKind::dx6: {
        const auto index =
            (0.35 + 2.6 * envelope_level) * (0.45 + 0.55 * static_cast<double>(velocity_));
        const auto m0 = dx_ops_[0].next(dx_feedback_) * index;
        const auto c0 = dx_ops_[1].next(m0);
        const auto m1 = dx_ops_[2].next(c0 * 0.35) * index;
        const auto c1 = dx_ops_[3].next(m1);
        const auto m2 = dx_ops_[4].next(c1 * 0.25) * index;
        const auto c2 = dx_ops_[5].next(m2);
        dx_feedback_ = c2 * 0.12;
        source_left = 0.52 * c0 + 0.30 * c1 + 0.20 * c2;
        source_right = 0.52 * c0 + 0.28 * c1 + 0.18 * c2;
        break;
    }
    case VoiceKind::wavetable: {
        const auto a = wavetable_a_.next();
        const auto b = wavetable_b_.next();
        const auto s = static_cast<double>(sub_.next()) * tone_.sub_level;
        source_left = 0.55 * a + 0.22 * b + s;
        source_right = 0.22 * a + 0.55 * b + s;
        break;
    }
    }

    // Velocity opens the filter: quiet notes stay behind, loud ones cut through.
    const auto target = cutoff_hz_ * (0.55 + 0.45 * static_cast<double>(velocity_)) +
                        tone_.env_amount_hz * envelope_level + drift * 220.0;
    filter_l_.set_cutoff_target(target);
    filter_r_.set_cutoff_target(target * 1.011);
    ladder_l_.set_cutoff_target(target);
    ladder_r_.set_cutoff_target(target * 1.011);

    if (tone_.filter_model == FilterModel::ladder) {
        return StereoPair{ladder_l_.process(static_cast<Sample>(source_left)),
                          ladder_r_.process(static_cast<Sample>(source_right))};
    }
    return StereoPair{filter_l_.process(static_cast<Sample>(source_left)),
                      filter_r_.process(static_cast<Sample>(source_right))};
}

void SynthVoice::render(Sample *left, Sample *right, int frames) noexcept {
    if (!active_ || left == nullptr || right == nullptr) {
        return;
    }

    const auto drive = static_cast<double>(tone_.drive);
    const auto amplitude = static_cast<double>(tone_.level) * 0.22;

    for (int frame = 0; frame < frames; ++frame) {
        if (!envelope_.active()) {
            active_ = false;
            break;
        }

        const auto envelope_level = static_cast<double>(envelope_.next());
        const auto pair = next_pair(envelope_level);
        // Square velocity for a musical ~24 dB range (32..127) while keeping
        // internal modulation sources linear.
        const auto velocity_gain = static_cast<double>(velocity_) * static_cast<double>(velocity_);
        const auto amp = envelope_level * velocity_gain * amplitude;

        // Soft saturation at voice level keeps the saw/pulse stack from
        // spitting when a part drives hard; it is also where analog warmth
        // enters the signal, before any bus processing.
        const auto out_left =
            std::tanh(static_cast<double>(pair.left) * drive) * amp * spread_left_;
        const auto out_right =
            std::tanh(static_cast<double>(pair.right) * drive) * amp * spread_right_;

        left[frame] += sanitise(static_cast<Sample>(out_left * layer_gain_ * layer_left_));
        right[frame] += sanitise(static_cast<Sample>(out_right * layer_gain_ * layer_right_));

        // A plucked string has no envelope close: it ends when the delay line has
        // decayed. Counting silence keeps a quiet string from holding a voice.
        if (tone_.kind == VoiceKind::pluck) {
            if (std::abs(out_left) + std::abs(out_right) < 1.0e-4) {
                ++pluck_silence_;
                if (pluck_silence_ > 2048) {
                    active_ = false;
                    break;
                }
            } else {
                pluck_silence_ = 0;
            }
        }

        if (tone_.kind == VoiceKind::oneshot) {
            if (!sample_player_.active()) {
                active_ = false;
                break;
            }
        }
    }
}

} // namespace selfsynth::engine
