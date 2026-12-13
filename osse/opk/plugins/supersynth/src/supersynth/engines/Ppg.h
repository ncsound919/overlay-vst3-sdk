#pragma once
// PPG Wave 2.3 wavetable oscillator: 30 tables x 64 waves x 128 samples.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "../Engine.h"

namespace ss {

class PpgWavetableEngine : public Engine {
  public:
    const char* getName() const override { return "PPG Wave 2.3"; }
    void prepare(const EngineContext& ctx) override {
        Engine::prepare(ctx);
        for (auto& v : voices) v = {};
    }
    void process(AudioBuffer& buffer, MidiBuffer& midi) override {
        for (const auto& meta : midi) handleMidi(meta.getMessage());
        if (!loaded.load(std::memory_order_acquire)) return;

        const int numSamples = buffer.getNumSamples();
        if (numSamples <= 0 || buffer.getNumChannels() <= 0) return;
        auto* L = buffer.getWritePointer(0);
        auto* R = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;
        const int tbl = clampValue(0, kTables - 1, table.load(std::memory_order_relaxed));
        const double sr = std::max(8000.0, context.sampleRate);
        const float attackStep = static_cast<float>(1.0 / (0.005 * sr));
        const float releaseStep = static_cast<float>(1.0 / (0.03 * sr));

        for (int s = 0; s < numSamples; ++s) {
            float mix = 0.0f;
            for (auto& v : voices) {
                if (!v.active) continue;
                if (v.releasing) {
                    v.env -= releaseStep;
                    if (v.env <= 0.0f) {
                        v.active = false;
                        continue;
                    }
                } else if (v.env < 1.0f) {
                    v.env = std::min(1.0f, v.env + attackStep);
                }

                const double wp = std::fmod(std::max(0.0, v.wavePos), static_cast<double>(kWaves));
                const int w0 = static_cast<int>(wp) % kWaves;
                const int w1 = (w0 + 1) % kWaves;
                const float wf = static_cast<float>(wp - std::floor(wp));
                const double ph = std::fmod(v.phase, static_cast<double>(kSamples));
                const float s0 = sampleAt(tbl, w0, ph);
                const float s1 = sampleAt(tbl, w1, ph);
                mix += (s0 + (s1 - s0) * wf) * v.gain * v.env;
                v.phase += v.inc;
                if (v.phase >= kSamples) v.phase -= kSamples;
                v.wavePos += v.waveInc;
                if (v.wavePos >= kWaves - 1) v.wavePos = kWaves - 1.001;
            }
            L[s] += mix * 0.4f;
            if (R) R[s] += mix * 0.4f;
        }
    }

    bool loadWavetables(const File& file) {
        std::vector<std::uint8_t> bytes;
        if (!file.existsAsFile() || !file.loadFileAsData(bytes)) return false;
        const auto* src = reinterpret_cast<const std::int8_t*>(bytes.data());
        const std::size_t n =
            std::min<std::size_t>(bytes.size(), static_cast<std::size_t>(kTables * kWaves * kSamples));
        for (std::size_t i = 0; i < data.size(); ++i)
            data[i] = (i < n) ? static_cast<float>(src[i]) / 128.0f : 0.0f;
        loaded.store(n >= 1024, std::memory_order_release);
        return loaded.load(std::memory_order_acquire);
    }

    void setTable(int t) { table.store(clampValue(0, 29, t), std::memory_order_relaxed); }
    void setWavePosition(float v) override {
        setTable(static_cast<int>(std::floor(clampValue(0.0f, 0.999f, v) * kTables)));
    }

    void getState(MemoryBlock& dest) const override {
        MemoryOutputStream out(dest, false);
        out.writeInt(1);
        out.writeInt(table.load(std::memory_order_relaxed));
    }
    void setState(const void* bytes, int size) override {
        if (bytes == nullptr || size < 8) return;
        MemoryInputStream in(bytes, static_cast<std::size_t>(size), false);
        if (in.readInt() < 1) return;
        table.store(clampValue(0, kTables - 1, in.readInt()), std::memory_order_relaxed);
    }

  private:
    static constexpr int kTables = 30;
    static constexpr int kWaves = 64;
    static constexpr int kSamples = 128;
    static constexpr int kVoices = 8;
    struct Voice {
        bool active = false;
        bool releasing = false;
        int note = 60;
        double phase = 0.0;
        double inc = 0.0;
        float gain = 0.0f;
        float env = 0.0f;
        double wavePos = 0.0;
        double waveInc = 0.0;
    };
    std::array<float, kTables * kWaves * kSamples> data{};
    std::atomic<bool> loaded{false};
    std::atomic<int> table{0};
    std::array<Voice, kVoices> voices{};

    float sampleAt(int t, int w, double pos) const {
        const int base = ((t * kWaves + w) * kSamples);
        const int i0 = static_cast<int>(pos) & (kSamples - 1);
        const int i1 = (i0 + 1) & (kSamples - 1);
        const float frac = static_cast<float>(pos - std::floor(pos));
        const float a = data[static_cast<std::size_t>(base + i0)];
        const float b = data[static_cast<std::size_t>(base + i1)];
        return a + (b - a) * frac;
    }

    void trigger(int note, float vel) {
        int slot = -1;
        for (int i = 0; i < kVoices; ++i)
            if (!voices[static_cast<std::size_t>(i)].active) {
                slot = i;
                break;
            }
        if (slot < 0) slot = 0;
        auto& v = voices[static_cast<std::size_t>(slot)];
        v.active = true;
        v.releasing = false;
        v.note = note;
        v.phase = 0.0;
        v.gain = clampValue(0.0f, 1.0f, vel);
        v.env = 0.0f;
        const double freq = 440.0 * std::pow(2.0, (note - 69) / 12.0);
        v.inc = freq * static_cast<double>(kSamples) / std::max(8000.0, context.sampleRate);
        v.wavePos = 0.0;
        v.waveInc = 0.15 * static_cast<double>(kSamples) / std::max(8000.0, context.sampleRate);
    }

    void release(int note) {
        for (auto& v : voices)
            if (v.active && v.note == note) v.releasing = true;
    }

    void handleMidi(const MidiMessage& msg) {
        if (msg.isNoteOn()) {
            if (msg.getVelocity() == 0) release(msg.getNoteNumber());
            else trigger(msg.getNoteNumber(), msg.getFloatVelocity());
        } else if (msg.isNoteOff()) {
            release(msg.getNoteNumber());
        } else if (msg.isAllNotesOff() || msg.isAllSoundOff()) {
            for (auto& v : voices) v.active = false;
        }
    }
};

} // namespace ss
