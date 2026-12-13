#pragma once
// Korg DW-8000 DWGS oscillator: 32 waves of 8192 samples, eight octave zones
// per wave, sample-and-hold playback, two cascaded SVF low-passes per voice.

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "../Dsp.h"
#include "../Engine.h"

namespace ss {

class DwgsEngine : public Engine {
  public:
    static constexpr int kNumWaves = 32;
    static constexpr int kWaveSamples = 8192;
    static constexpr int kZoneCount = 8;
    static constexpr int kVoices = 16;

    const char* getName() const override { return "Korg DW-8000 DWGS"; }
    void prepare(const EngineContext& ctx) override {
        Engine::prepare(ctx);
        sampleRate = ctx.sampleRate > 0.0 ? ctx.sampleRate : 44100.0;
        for (auto& v : voices) {
            v = Voice{};
            const ProcessSpec spec{sampleRate, static_cast<std::uint32_t>(std::max(1, ctx.maxBlockSize)), 1};
            v.filter1.prepare(spec);
            v.filter2.prepare(spec);
            v.filter1.setType(FilterType::lowPass);
            v.filter2.setType(FilterType::lowPass);
            v.filter1.reset();
            v.filter2.reset();
        }
        if (waves.size() != static_cast<std::size_t>(kNumWaves) * kWaveSamples) buildFallbackWaves();
    }

    bool loadRom(const File& file) {
        std::vector<std::uint8_t> bytes;
        if (!file.existsAsFile() || !file.loadFileAsData(bytes) ||
            bytes.size() < static_cast<std::size_t>(kWaveSamples) * 2) {
            buildFallbackWaves();
            return false;
        }
        const auto size = bytes.size();
        const auto* raw = bytes.data();
        const std::size_t wave16 = static_cast<std::size_t>(kWaveSamples) * 2;
        const std::size_t wave8 = static_cast<std::size_t>(kWaveSamples);

        int bytesPerSample = 0;
        int wavesInFile = 0;
        if (size % wave16 == 0) {
            bytesPerSample = 2;
            wavesInFile = static_cast<int>(size / wave16);
        } else if (size % wave8 == 0) {
            bytesPerSample = 1;
            wavesInFile = static_cast<int>(size / wave8);
        }

        if (wavesInFile < 4) {
            buildFallbackWaves();
            status = "DW-8000: " + file.getFileName() + " is not DWGS wave data (" +
                     String(static_cast<int>(size)) + " bytes), using fallback";
            return false;
        }

        wavesInFile = std::min(wavesInFile, kNumWaves);
        waves.assign(static_cast<std::size_t>(kNumWaves) * kWaveSamples, 0.0f);
        for (int w = 0; w < kNumWaves; ++w) {
            const int srcWave = w % wavesInFile;
            for (int i = 0; i < kWaveSamples; ++i) {
                const std::size_t src = (static_cast<std::size_t>(srcWave) * static_cast<std::size_t>(kWaveSamples) +
                                         static_cast<std::size_t>(i)) * static_cast<std::size_t>(bytesPerSample);
                float s;
                if (bytesPerSample == 2)
                    s = static_cast<float>(static_cast<std::int16_t>(raw[src] | (static_cast<std::uint16_t>(raw[src + 1]) << 8))) / 32768.0f;
                else
                    s = (static_cast<float>(raw[src]) - 128.0f) / 128.0f;
                waves[static_cast<std::size_t>(w) * kWaveSamples + static_cast<std::size_t>(i)] = s;
            }
        }
        status = "DW-8000: loaded " + String(wavesInFile) + " DWGS waves (" +
                 String(bytesPerSample * 8) + "-bit) from " + file.getFileName();
        return true;
    }

    String getStatus() const override { return status; }
    const std::vector<float>& waveTable() const { return waves; }

    void getState(MemoryBlock& dest) const override {
        MemoryOutputStream out(dest, false);
        out.writeInt(2); // version
        out.writeInt(currentWave);
        out.writeFloat(cutoff);
        out.writeFloat(resonance);
        out.writeFloat(envAmount);
        out.writeFloat(attack);
        out.writeFloat(decay);
        out.writeFloat(sustain);
        out.writeFloat(releaseTime);
    }
    void setState(const void* data, int size) override {
        if (data == nullptr || size < 8) return;
        MemoryInputStream in(data, static_cast<std::size_t>(size), false);
        const int ver = in.readInt();
        if (ver < 1) return;
        setProgram(in.readInt());
        if (ver >= 2 && size >= 36) {
            cutoff = clampValue(0.0f, 1.0f, in.readFloat());
            resonance = clampValue(0.0f, 1.0f, in.readFloat());
            envAmount = clampValue(-1.0f, 1.0f, in.readFloat());
            attack = clampValue(0.0f, 1.0f, in.readFloat());
            decay = clampValue(0.0f, 1.0f, in.readFloat());
            sustain = clampValue(0.0f, 1.0f, in.readFloat());
            releaseTime = clampValue(0.0f, 1.0f, in.readFloat());
        }
    }

    void setProgram(int index) override {
        currentWave = ((index % kNumWaves) + kNumWaves) % kNumWaves;
    }
    int getProgram() const override { return currentWave; }

    void setCutoff(float v) override { cutoff = clampValue(0.0f, 1.0f, v); }
    void setResonance(float v) override { resonance = clampValue(0.0f, 1.0f, v); }
    void setEnvAmount(float v) override { envAmount = clampValue(-1.0f, 1.0f, v); }
    void setAttack(float v) override { attack = clampValue(0.0f, 1.0f, v); }
    void setDecay(float v) override { decay = clampValue(0.0f, 1.0f, v); }
    void setSustain(float v) override { sustain = clampValue(0.0f, 1.0f, v); }
    void setReleaseTime(float v) override { releaseTime = clampValue(0.0f, 1.0f, v); }

    void process(AudioBuffer& buffer, MidiBuffer& midi) override {
        for (const auto& meta : midi) handleMidi(meta.getMessage());
        const int numSamples = buffer.getNumSamples();
        if (numSamples <= 0 || buffer.getNumChannels() <= 0) return;
        buffer.clear();

        auto* outL = buffer.getWritePointer(0);
        auto* outR = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;
        const int waveOffset = currentWave * kWaveSamples;

        const float baseCutoff = clampValue(30.0f, static_cast<float>(sampleRate * 0.45),
                                           40.0f * std::pow(450.0f, cutoff));
        const float filterReso = clampValue(0.1f, 0.98f, 0.7f + 0.28f * resonance);

        for (auto& v : voices) {
            if (!v.active) continue;
            const int zoneOff = zoneOffset(v.zone);
            const int zoneLen = zoneLength(v.zone);
            const int zoneCeil = std::min(zoneLen, kWaveSamples - zoneOff);
            const float voiceCutoff = clampValue(30.0f, static_cast<float>(sampleRate * 0.45),
                                                baseCutoff * std::pow(2.0f, envAmount * v.env * 4.0f));
            v.filter1.setCutoffFrequency(voiceCutoff);
            v.filter2.setCutoffFrequency(voiceCutoff);
            v.filter1.setResonance(filterReso);
            v.filter2.setResonance(filterReso);

            for (int s = 0; s < numSamples; ++s) {
                if (!v.active) break;
                int idx = zoneOff + static_cast<int>(v.pos);
                if (idx >= zoneOff + zoneCeil) idx = zoneOff + (idx - zoneOff) % zoneCeil;
                if (idx < 0) idx = zoneOff;

                const float rawSample = waves[static_cast<std::size_t>(waveOffset) + static_cast<std::size_t>(idx)];
                float x = rawSample * v.vel * v.env;
                x = v.filter2.processSample(0, v.filter1.processSample(0, x));

                outL[s] += x * 0.32f;
                if (outR) outR[s] += x * 0.32f;

                v.pos += v.inc;
                while (v.pos >= static_cast<double>(zoneCeil)) v.pos -= static_cast<double>(zoneCeil);

                switch (v.stage) {
                    case 1:
                        v.env += v.envStep;
                        if (v.env >= 1.0f) {
                            v.env = 1.0f;
                            v.stage = 2;
                            updateEnvStep(v);
                        }
                        break;
                    case 2:
                        v.env -= v.envStep;
                        if (v.env <= sustain) {
                            v.env = sustain;
                            v.stage = 3;
                            updateEnvStep(v);
                        }
                        break;
                    case 4:
                        v.env -= v.envStep;
                        if (v.env <= 0.0f) {
                            v.env = 0.0f;
                            v.stage = 0;
                            v.active = false;
                        }
                        break;
                    default: break;
                }
            }
        }
    }

  private:
    struct Voice {
        bool active = false;
        bool released = false;
        int note = 60;
        int zone = 0;
        double pos = 0.0;
        double inc = 1.0;
        float vel = 1.0f;
        float env = 0.0f;
        float envTarget = 0.0f;
        float envStep = 0.0f;
        int stage = 0;
        StateVariableTPTFilter filter1;
        StateVariableTPTFilter filter2;
    };

    static constexpr int kZoneLengths[kZoneCount] = {2048, 2048, 1024, 1024, 512, 512, 512, 512};
    static constexpr int kZoneOffsets[kZoneCount] = {0, 2048, 4096, 5120, 6144, 6656, 7168, 7680};

    static int zoneOffset(int zone) { return kZoneOffsets[clampValue(0, kZoneCount - 1, zone)]; }
    static int zoneLength(int zone) { return kZoneLengths[clampValue(0, kZoneCount - 1, zone)]; }

    int zoneForFrequency(double hz) const {
        int best = 0;
        double bestError = 1.0e9;
        for (int z = 0; z < kZoneCount; ++z) {
            const double inc = hz * static_cast<double>(zoneLength(z)) / sampleRate;
            const double error = std::abs(std::log2(std::max(1.0e-9, inc)));
            if (error < bestError) {
                bestError = error;
                best = z;
            }
        }
        return best;
    }

    void trigger(int note, float vel) {
        int slot = -1;
        float quietest = 1.0e9f;
        for (int i = 0; i < kVoices; ++i) {
            if (!voices[static_cast<std::size_t>(i)].active) {
                slot = i;
                break;
            }
            if (voices[static_cast<std::size_t>(i)].env < quietest) {
                quietest = voices[static_cast<std::size_t>(i)].env;
                slot = i;
            }
        }
        if (slot < 0) slot = 0;

        auto& v = voices[static_cast<std::size_t>(slot)];
        const double freq = 440.0 * std::pow(2.0, (note - 69) / 12.0);
        v.active = true;
        v.released = false;
        v.note = note;
        v.vel = clampValue(0.0f, 1.0f, vel);
        v.zone = zoneForFrequency(freq);
        v.pos = 0.0;
        v.inc = freq * static_cast<double>(zoneLength(v.zone)) / sampleRate;
        v.env = 0.0f;
        v.stage = 1;
        v.filter1.reset();
        v.filter2.reset();
        updateEnvStep(v);
    }

    void handleMidi(const MidiMessage& msg) {
        if (msg.isNoteOn()) {
            trigger(msg.getNoteNumber(), msg.getFloatVelocity());
        } else if (msg.isNoteOff()) {
            for (auto& v : voices) {
                if (v.active && !v.released && v.note == msg.getNoteNumber()) {
                    v.released = true;
                    v.stage = 4;
                    updateEnvStep(v);
                }
            }
        } else if (msg.isAllNotesOff() || msg.isAllSoundOff()) {
            for (auto& v : voices) {
                if (v.active) {
                    v.released = true;
                    v.stage = 4;
                    updateEnvStep(v);
                }
            }
        }
    }

    void buildFallbackWaves() {
        waves.assign(static_cast<std::size_t>(kNumWaves) * kWaveSamples, 0.0f);
        for (int w = 0; w < kNumWaves; ++w) {
            for (int z = 0; z < kZoneCount; ++z) {
                const int off = zoneOffset(z);
                const int len = zoneLength(z);
                const int maxHarmonic = std::max(1, len / 8);
                const int harmonicStep = clampValue(1, 6, w - 3);
                float peak = 0.0f;
                for (int i = 0; i < len; ++i) {
                    const float ph = static_cast<float>(i) / static_cast<float>(len);
                    float s = 0.0f;
                    switch (w % 8) {
                        case 0: s = 2.0f * (ph - std::floor(ph + 0.5f)); break; // saw
                        case 1: s = ph < 0.5f ? 1.0f : -1.0f; break;            // square
                        case 2: s = 4.0f * std::abs(ph - 0.5f) - 1.0f; break;   // triangle
                        case 3: s = std::sin(kTwoPi * ph); break;               // sine
                        default:
                            for (int h = 1; h <= maxHarmonic; ++h)
                                if (h == 1 || h % harmonicStep == 0)
                                    s += std::sin(kTwoPi * ph * static_cast<float>(h)) / static_cast<float>(h);
                            break;
                    }
                    waves[static_cast<std::size_t>(w) * kWaveSamples + static_cast<std::size_t>(off) +
                          static_cast<std::size_t>(i)] = s;
                    peak = std::max(peak, std::abs(s));
                }
                if (peak > 0.0001f) {
                    const float g = 0.85f / peak;
                    for (int i = 0; i < len; ++i) {
                        const std::size_t idx = static_cast<std::size_t>(w) * kWaveSamples +
                                                static_cast<std::size_t>(off) + static_cast<std::size_t>(i);
                        waves[idx] *= g;
                    }
                }
            }
        }
        status = "DW-8000: generated 32 fallback DWGS waves (no wave ROM)";
    }

    void updateEnvStep(Voice& v) {
        const double sr = std::max(1.0, sampleRate);
        switch (v.stage) {
            case 1:
                v.envTarget = 1.0f;
                v.envStep = static_cast<float>(1.0 / (std::max(0.001, static_cast<double>(attackSeconds(attack))) * sr));
                break;
            case 2:
                v.envTarget = sustain;
                v.envStep = static_cast<float>(std::max(0.0001, 1.0 - static_cast<double>(sustain)) /
                                               (std::max(0.001, static_cast<double>(decaySeconds(decay))) * sr));
                break;
            case 4:
                v.envTarget = 0.0f;
                v.envStep = static_cast<float>(std::max(0.0001, static_cast<double>(v.env)) /
                                               (std::max(0.001, static_cast<double>(releaseSeconds(releaseTime))) * sr));
                break;
            default:
                v.envTarget = sustain;
                v.envStep = 0.0f;
                break;
        }
    }

    static float attackSeconds(float v) { return 0.002f * std::pow(1000.0f, clampValue(0.0f, 1.0f, v)); }
    static float decaySeconds(float v) { return 0.010f * std::pow(500.0f, clampValue(0.0f, 1.0f, v)); }
    static float releaseSeconds(float v) { return 0.010f * std::pow(500.0f, clampValue(0.0f, 1.0f, v)); }

    std::vector<float> waves;
    std::array<Voice, kVoices> voices{};
    int currentWave = 0;
    String status{"DW-8000: not loaded"};
    double sampleRate = 44100.0;
    float cutoff = 0.85f;
    float resonance = 0.1f;
    float envAmount = 0.3f;
    float attack = 0.02f;
    float decay = 0.45f;
    float sustain = 0.75f;
    float releaseTime = 0.3f;
};

} // namespace ss
