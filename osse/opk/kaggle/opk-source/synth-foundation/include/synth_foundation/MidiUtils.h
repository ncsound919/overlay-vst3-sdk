#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace synth_foundation {

// MIDI note (69 = A4) to frequency in Hz. a4Hz allows alternate tunings.
inline float midiNoteToHz(float note, float a4Hz = 440.0f) noexcept {
    return a4Hz * std::exp2((note - 69.0f) / 12.0f);
}

inline double midiNoteToHz(double note, double a4Hz = 440.0) noexcept {
    return a4Hz * std::exp2((note - 69.0) / 12.0);
}

inline float hzToMidiNote(float hz, float a4Hz = 440.0f) noexcept {
    hz = std::max(hz, 1e-9f);
    return 69.0f + 12.0f * std::log2(hz / a4Hz);
}

// Cents to linear frequency ratio.
inline float centsToRatio(float cents) noexcept {
    return std::exp2(cents / 1200.0f);
}

// Semitones to linear frequency ratio.
inline float semitonesToRatio(float semitones) noexcept {
    return std::exp2(semitones / 12.0f);
}

// Decibels to linear gain.
inline float dbToGain(float db) noexcept {
    return std::exp2(db * (1.0f / 6.020599913279624f)); // 20*log10(x) = db -> x=2^(db/6.0206)
}

// Linear gain to decibels. Returns floorDb for non-positive gain.
inline float gainToDb(float gain, float floorDb = -144.0f) noexcept {
    if (gain <= 1e-12f) return floorDb;
    return 20.0f * std::log10(gain);
}

// MIDI velocity (1..127) to 0..1 with optional curve. curve=1 is linear.
inline float velocityToFloat(int velocity, float curve = 1.0f) noexcept {
    const float v = std::clamp(static_cast<float>(velocity) / 127.0f, 0.0f, 1.0f);
    return curve == 1.0f ? v : std::pow(v, curve);
}

// Clamp MIDI note to valid range.
inline int clampMidiNote(int note) noexcept {
    return std::clamp(note, 0, 127);
}

// 7-bit MIDI CC value to 0..1.
inline float cc7ToFloat(int cc) noexcept {
    return std::clamp(static_cast<float>(cc) / 127.0f, 0.0f, 1.0f);
}

// 14-bit MIDI value to 0..1.
inline float cc14ToFloat(int msb, int lsb) noexcept {
    const int value = (std::clamp(msb, 0, 127) << 7) | std::clamp(lsb, 0, 127);
    return std::clamp(static_cast<float>(value) / 16383.0f, 0.0f, 1.0f);
}

// Pitch bend 14-bit (0..16383, center 8192) to normalized -1..1.
inline float pitchBendToFloat(int msb, int lsb) noexcept {
    const int value = (std::clamp(msb, 0, 127) << 7) | std::clamp(lsb, 0, 127);
    return std::clamp((static_cast<float>(value) - 8192.0f) / 8192.0f, -1.0f, 1.0f);
}

} // namespace synth_foundation
