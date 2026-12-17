#pragma once
// Linn 9000 ROM drum engine: ten 8-bit PCM slots with per-slot on/gain/tune/pan.

#include <array>
#include <cmath>
#include <vector>

#include "../Engine.h"

namespace ss {

class LinnRomEngine : public Engine {
  public:
    const char* getName() const override { return "Linn 9000 ROM"; }
    void prepare(const EngineContext& ctx) override {
        Engine::prepare(ctx);
        for (auto& v : voices) v = {};
    }
    void process(AudioBuffer& buffer, MidiBuffer& midi) override {
        for (const auto& meta : midi) handleMidi(meta.getMessage());
        const int n = buffer.getNumSamples();
        const int numCh = buffer.getNumChannels();
        for (int i = 0; i < n; ++i) {
            float l = 0.0f, r = 0.0f;
            for (auto& v : voices) {
                if (!v.active) continue;
                auto& s = samples[static_cast<std::size_t>(v.slot)];
                const auto idx = static_cast<std::size_t>(v.pos);
                if (idx >= s.data.size()) {
                    v.active = false;
                    continue;
                }
                const float samp = s.data[idx] * v.gain;
                const auto& sp = slotParams[static_cast<std::size_t>(v.slot)];
                const float pan = clampValue(-1.0f, 1.0f, sp.pan);
                const float lg = 0.5f * (1.0f - pan);
                const float rg = 0.5f * (1.0f + pan);
                l += samp * lg;
                r += samp * rg;
                v.pos += v.inc;
            }
            if (numCh >= 1) buffer.addSample(0, i, l);
            if (numCh >= 2) buffer.addSample(1, i, r);
            for (int ch = 2; ch < numCh; ++ch) buffer.addSample(ch, i, 0.5f * (l + r));
        }
    }

    struct SlotParams {
        bool on = true;
        float gain = 0.8f;
        float tuneSemitones = 0.0f;
        float pan = 0.0f; // -1..1
    };

    // Call off audio thread. Samples are 8-bit signed PCM, mono.
    void loadSample(int slot, const void* data, int numBytes, double sourceRate = 25000.0) {
        if (slot < 0 || slot >= kSlots || data == nullptr || numBytes <= 0) return;
        auto& s = samples[static_cast<std::size_t>(slot)];
        s.sourceRate = sourceRate;
        s.data.resize(static_cast<std::size_t>(numBytes));
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        float mean = 0.0f;
        for (int i = 0; i < numBytes; ++i) mean += static_cast<float>(bytes[i]);
        mean /= static_cast<float>(std::max(1, numBytes));
        for (int i = 0; i < numBytes; ++i)
            s.data[static_cast<std::size_t>(i)] = (static_cast<float>(bytes[i]) - mean) / 128.0f;
    }

    // Loads known Linn 9000 ROM files from a directory. Returns the count loaded.
    int loadFromDirectory(const File& dir) {
        struct Map {
            const char* file;
            int slot;
            double rate;
        };
        static constexpr Map kMap[] = {
            {"bass01.bin", 0, 40000.0},  {"snar01.bin", 1, 40000.0},
            {"clap0125.bin", 2, 40000.0}, {"hat0124.bin", 3, 40000.0},
            {"cnga01.bin", 4, 40000.0},  {"cowb0128.bin", 5, 40000.0},
            {"tamb0128.bin", 6, 40000.0}, {"tomm0125.bin", 7, 40000.0},
            {"sstk01.bin", 8, 40000.0},  {"caba0125.bin", 9, 40000.0},
        };
        int loaded = 0;
        for (const auto& m : kMap) {
            const File f = dir.getChildFile(m.file);
            if (!f.existsAsFile()) continue;
            std::vector<std::uint8_t> bytes;
            if (!f.loadFileAsData(bytes) || bytes.empty()) continue;
            loadSample(m.slot, bytes.data(), static_cast<int>(bytes.size()), m.rate);
            ++loaded;
        }
        status = "Linn: " + String(loaded) + "/" + String(kSlots) + " from " + dir.getFullPathName();
        return loaded;
    }

    void setSlotParams(int slot, const SlotParams& p) {
        if (slot < 0 || slot >= kSlots) return;
        slotParams[static_cast<std::size_t>(slot)] = p;
    }
    String getStatus() const override { return status; }
    void getState(MemoryBlock& dest) const override {
        MemoryOutputStream out(dest, false);
        out.writeInt(1); // version
        out.writeInt(getProgram());
    }
    void setState(const void* data, int size) override {
        if (data == nullptr || size < 8) return;
        MemoryInputStream in(data, static_cast<std::size_t>(size), false);
        const int ver = in.readInt();
        if (ver < 1) return;
        setProgram(in.readInt());
    }

  private:
    struct Voice {
        int slot = -1;
        double pos = 0.0;
        double inc = 1.0;
        float gain = 1.0f;
        bool active = false;
    };
    struct Sample {
        std::vector<float> data;
        double sourceRate = 25000.0;
    };

    static constexpr int kSlots = 10;
    static constexpr int kVoices = 16;
    std::array<Sample, kSlots> samples;
    std::array<SlotParams, kSlots> slotParams;
    std::array<Voice, kVoices> voices;
    String status{"Linn: not loaded"};

    int noteToSlot(int note) const {
        static constexpr std::array<int, kSlots> map = {36, 38, 39, 42, 63, 56, 54, 47, 37, 69};
        for (int i = 0; i < kSlots; ++i)
            if (map[static_cast<std::size_t>(i)] == note) return i;
        return -1;
    }

    void trigger(int slot, float vel) {
        if (slot < 0 || slot >= kSlots || samples[static_cast<std::size_t>(slot)].data.empty()) return;
        const auto& sp = slotParams[static_cast<std::size_t>(slot)];
        if (!sp.on) return;
        const double inc = (samples[static_cast<std::size_t>(slot)].sourceRate / context.sampleRate) *
                           std::pow(2.0, static_cast<double>(sp.tuneSemitones) / 12.0);
        const float gain = vel * sp.gain;
        for (auto& v : voices) {
            if (!v.active) {
                v.active = true;
                v.slot = slot;
                v.pos = 0.0;
                v.inc = inc;
                v.gain = gain;
                return;
            }
        }
        voices[0] = {slot, 0.0, inc, gain, true};
    }

    void handleMidi(const MidiMessage& msg) {
        if (!msg.isNoteOn()) return;
        const int slot = noteToSlot(msg.getNoteNumber());
        if (slot >= 0) trigger(slot, static_cast<float>(msg.getVelocity()) / 127.0f);
    }
};

} // namespace ss
