#pragma once
// PCM ROM players for the SuperSynth port: Triton, M1, Proteus, Kurzweil,
// JD-990 and the generic sound-ROM player. They share one region/voice player;
// each subclass only sets its source rate, envelope behaviour and status.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "../Engine.h"
#include "../Keymap.h"

namespace ss {

class PcmRomEngine : public Engine {
  public:
    const char* getName() const override { return "PCM ROM"; }
    void prepare(const EngineContext& ctx) override {
        Engine::prepare(ctx);
        for (auto& v : voices) v = {};
    }
    void handleMidi(const MidiMessage& msg) override {
        if (msg.isNoteOn()) {
            trigger(msg.getNoteNumber(), msg.getFloatVelocity());
        } else if (msg.isNoteOff()) {
            for (auto& v : voices)
                if (v.active && v.note == msg.getNoteNumber()) {
                    if (useEnvelope) v.releasing = true;
                    else v.active = false;
                }
        } else if (msg.isAllNotesOff() || msg.isAllSoundOff()) {
            for (auto& v : voices) v.active = false;
        }
    }
    void process(AudioBuffer& buffer, MidiBuffer& midi) override {
        for (const auto& meta : midi) handleMidi(meta.getMessage());
        const int numSamples = buffer.getNumSamples();
        if (numSamples <= 0 || buffer.getNumChannels() <= 0) return;
        auto* outL = buffer.getWritePointer(0);
        auto* outR = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;
        const double sr = std::max(8000.0, context.sampleRate);
        const float attackStep = static_cast<float>(1.0 / (0.002 * sr));
        const float releaseStep = static_cast<float>(1.0 / (0.08 * sr));

        for (int s = 0; s < numSamples; ++s) {
            float mix = 0.0f;
            for (auto& v : voices) {
                if (!v.active) continue;
                if (useEnvelope) {
                    if (v.releasing) {
                        v.env -= releaseStep;
                        if (v.env <= 0.0f) {
                            v.active = false;
                            continue;
                        }
                    } else if (v.env < 1.0f) {
                        v.env = std::min(1.0f, v.env + attackStep);
                    }
                }
                if (v.regionIndex < 0 || v.regionIndex >= static_cast<int>(regions.size())) {
                    v.active = false;
                    continue;
                }
                const auto& reg = regions[static_cast<std::size_t>(v.regionIndex)];
                const int regEnd = reg.start + reg.length;
                const int loopStart = (loopPlayback && reg.loopStart >= 0) ? (reg.start + reg.loopStart) : -1;
                const int loopEnd = (loopPlayback && reg.loopEnd > 0) ? (reg.start + reg.loopEnd) : regEnd;
                const int i0 = reg.start + static_cast<int>(v.pos);
                if (i0 >= regEnd || i0 >= static_cast<int>(sample.size())) {
                    if (loopStart >= 0 && loopEnd > loopStart) {
                        v.pos = static_cast<double>(loopStart - reg.start);
                    } else {
                        v.active = false;
                        continue;
                    }
                }
                const int idx0 = clampValue(0, static_cast<int>(sample.size()) - 1,
                                            reg.start + static_cast<int>(v.pos));
                float value = sample[static_cast<std::size_t>(idx0)];
                if (linearInterpolation) {
                    int idx1 = idx0 + 1;
                    if (idx1 >= regEnd || idx1 >= static_cast<int>(sample.size())) {
                        if (loopStart >= 0 && loopEnd > loopStart && loopStart < static_cast<int>(sample.size()))
                            idx1 = loopStart;
                        else
                            idx1 = idx0;
                    }
                    const float frac = static_cast<float>(v.pos - std::floor(v.pos));
                    const float s0 = sample[static_cast<std::size_t>(idx0)];
                    const float s1 = sample[static_cast<std::size_t>(idx1)];
                    value = s0 + (s1 - s0) * frac;
                }
                mix += value * v.gain * (useEnvelope ? v.env : 1.0f);
                v.pos += v.inc;
                if (loopPlayback && loopStart >= 0 && loopEnd > loopStart &&
                    (reg.start + static_cast<int>(v.pos)) >= loopEnd)
                    v.pos = static_cast<double>(loopStart - reg.start) +
                            std::fmod(v.pos - static_cast<double>(loopEnd - reg.start),
                                      static_cast<double>(loopEnd - loopStart));
            }
            outL[s] += mix * 0.5f;
            if (outR) outR[s] += mix * 0.5f;
        }
    }

    bool loadRaw16(const File& file) {
        std::vector<std::uint8_t> bytes;
        if (!file.existsAsFile() || !file.loadFileAsData(bytes) || bytes.size() < 2) {
            status = prefix + ": failed to load " + file.getFullPathName();
            return false;
        }
        const std::size_t n = bytes.size() / 2;
        sample.resize(n);
        std::memcpy(sample.data(), bytes.data(), n * 2);
        for (std::size_t i = 0; i < n; ++i) sample[i] = static_cast<float>(reinterpret_cast<const std::int16_t*>(bytes.data())[i]) / 32768.0f;
        if (!afterLoad(file)) return false;
        return true;
    }

    bool loadRaw8(const File& file) {
        std::vector<std::uint8_t> bytes;
        if (!file.existsAsFile() || !file.loadFileAsData(bytes) || bytes.empty()) {
            status = prefix + ": failed to load " + file.getFullPathName();
            return false;
        }
        sample.resize(bytes.size());
        for (std::size_t i = 0; i < bytes.size(); ++i)
            sample[i] = (static_cast<float>(bytes[i]) - 128.0f) / 128.0f;
        if (!afterLoad(file)) return false;
        return true;
    }

    bool loadKeymap(const File& file) {
        std::vector<KeymapRegion> keymap;
        if (!loadKeymapFile(file, keymap)) return false;
        regions.clear();
        for (const auto& r : keymap) regions.push_back(r);
        status += " + keymap";
        return true;
    }

    void buildFixedRegions(int chunkSamples, int startNote) {
        regions.clear();
        if (sample.empty() || chunkSamples <= 0) return;
        const int total = static_cast<int>(sample.size());
        for (int start = 0, note = startNote; start < total; start += chunkSamples, ++note) {
            const int len = std::min(chunkSamples, total - start);
            if (len <= 0) break;
            KeymapRegion region;
            region.start = start;
            region.length = len;
            region.rootNote = clampValue(0, 127, note);
            regions.push_back(std::move(region));
        }
    }

    void setProgram(int index) override { programRegion = index; }
    int getProgram() const override { return programRegion; }
    String getStatus() const override { return status; }

  protected:
    // Trim a silent lead-in and publish the loaded status.
    bool afterLoad(const File& file) {
        if (trimLeadIn) {
            std::size_t first = 0;
            while (first + 1 < sample.size() && std::abs(sample[first]) < 1e-4f) ++first;
            if (first > 0) sample.erase(sample.begin(), sample.begin() + static_cast<std::ptrdiff_t>(first));
        }
        if (sample.empty()) {
            status = prefix + ": empty sample " + file.getFullPathName();
            return false;
        }
        std::vector<KeymapRegion> uniform;
        buildFixedRegions(defaultChunk, defaultStartNote);
        uniform = regions;
        std::vector<KeymapRegion> mapped;
        if (loadSiblingKeymap(file, mapped, uniform)) {
            regions = std::move(mapped);
            status = prefix + ": " + String(static_cast<int>(sample.size())) + " samples, " +
                     String(static_cast<int>(regions.size())) + " keymap regions from " +
                     file.getFileName();
        } else {
            regions = std::move(uniform);
            status = prefix + ": " + String(static_cast<int>(sample.size())) + " samples, " +
                     String(static_cast<int>(regions.size())) + " regions from " +
                     file.getFileName();
        }
        return true;
    }

    int findRegionForNote(int note) const {
        if (regions.empty()) return -1;
        if (programRegion > 0 && programRegion <= static_cast<int>(regions.size()))
            return programRegion - 1;
        int best = 0;
        int bestDist = std::abs(regions[0].rootNote - note);
        for (std::size_t i = 1; i < regions.size(); ++i) {
            const int d = std::abs(regions[i].rootNote - note);
            if (d < bestDist) {
                bestDist = d;
                best = static_cast<int>(i);
            }
        }
        return best;
    }

    void trigger(int note, float vel) {
        if (sample.empty()) return;
        const int regionIndex = findRegionForNote(note);
        double inc = 1.0;
        double pos = 0.0;
        if (regionIndex >= 0) {
            const auto& region = regions[static_cast<std::size_t>(regionIndex)];
            inc = std::pow(2.0, (note - region.rootNote) / 12.0) * region.rate *
                  (sourceRate / std::max(8000.0, context.sampleRate));
            pos = static_cast<double>(region.start);
        } else {
            inc = std::pow(2.0, (note - 60) / 12.0) * (sourceRate / std::max(8000.0, context.sampleRate));
        }
        for (auto& v : voices) {
            if (!v.active) {
                v.active = true;
                v.note = note;
                v.regionIndex = regionIndex;
                v.pos = pos;
                v.inc = inc;
                v.gain = clampValue(0.0f, 1.0f, vel);
                v.env = 0.0f;
                v.releasing = false;
                return;
            }
        }
        voices[0] = {true, false, note, regionIndex, pos, inc, clampValue(0.0f, 1.0f, vel), 0.0f};
    }

    struct Voice {
        bool active = false;
        bool releasing = false;
        int note = 60;
        int regionIndex = -1;
        double pos = 0.0;
        double inc = 1.0;
        float gain = 1.0f;
        float env = 0.0f;
    };

    static constexpr int kVoices = 16;
    std::vector<float> sample;
    std::vector<KeymapRegion> regions;
    std::array<Voice, kVoices> voices{};
    int programRegion = 0;
    String status{"PCM: not loaded"};
    String prefix{"PCM"};
    double sourceRate = 32000.0;
    int defaultChunk = 8192;
    int defaultStartNote = 36;
    bool trimLeadIn = false;
    bool useEnvelope = false;
    bool loopPlayback = false;
    bool linearInterpolation = false;
};

class TritonPcmEngine final : public PcmRomEngine {
  public:
    TritonPcmEngine() {
        prefix = "Triton";
        status = "Triton: not loaded";
        sourceRate = 32000.0;
        defaultChunk = 65536;
        defaultStartNote = 36;
        linearInterpolation = true;
    }
    const char* getName() const override { return "Triton EXB-PCM01"; }

    bool loadRaw16(const File& file, bool deinterleaveHalves = false) {
        if (!deinterleaveHalves) return PcmRomEngine::loadRaw16(file);
        std::vector<std::uint8_t> bytes;
        if (!file.existsAsFile() || !file.loadFileAsData(bytes) || bytes.size() < 2) {
            status = "Triton: failed to load " + file.getFullPathName();
            return false;
        }
        const std::size_t total = bytes.size() & ~std::size_t(1);
        const std::size_t half = total / 2;
        sample.assign(total / 2, 0.0f);
        auto read16 = [&](std::size_t byteIndex) -> float {
            const auto lo = bytes[byteIndex];
            const auto hi = bytes[byteIndex + 1];
            const auto s = static_cast<std::int16_t>((hi << 8) | lo);
            return static_cast<float>(s) / 32768.0f;
        };
        std::size_t dst = 0;
        for (std::size_t i = 0; i < half && dst < sample.size(); i += 2) {
            sample[dst++] = read16(i);
            if (dst < sample.size()) sample[dst++] = read16(half + i);
        }
        if (sample.empty()) {
            status = "Triton: empty sample " + file.getFullPathName();
            return false;
        }
        buildFixedRegions(65536, 36);
        status = "Triton: " + String(static_cast<int>(sample.size())) + " samples, " +
                 String(static_cast<int>(regions.size())) + " regions from " +
                 file.getFileName() + " (deinterleaved)";
        return true;
    }
};

class M1PcmEngine final : public PcmRomEngine {
  public:
    M1PcmEngine() {
        prefix = "M1";
        status = "M1: not loaded";
        sourceRate = 31250.0;
        defaultChunk = 8192;
        defaultStartNote = 36;
    }
    const char* getName() const override { return "Korg M1 AI2"; }
};

class ProteusPcmEngine final : public PcmRomEngine {
  public:
    ProteusPcmEngine() {
        prefix = "Proteus";
        status = "Proteus: not loaded";
        sourceRate = 24000.0;
        defaultChunk = 8192;
        defaultStartNote = 36;
        trimLeadIn = true;
    }
    const char* getName() const override { return "E-MU Proteus 1 XR / VK+"; }
};

class KurzweilPcmEngine final : public PcmRomEngine {
  public:
    KurzweilPcmEngine() {
        prefix = "Kurzweil";
        status = "Kurzweil: not loaded";
        sourceRate = 32000.0;
        defaultChunk = 32768;
        defaultStartNote = 24;
    }
    const char* getName() const override { return "Kurzweil K1000 GX"; }
};

class Jd990PcmEngine final : public PcmRomEngine {
  public:
    Jd990PcmEngine() {
        prefix = "JD-990";
        status = "JD-990: not loaded";
        sourceRate = 32000.0;
        defaultChunk = 16384;
        defaultStartNote = 36;
        trimLeadIn = true;
    }
    const char* getName() const override { return "Roland JD-990 SAS"; }
};

/** Generic native PCM/wave-ROM player used by the downloaded sound-ROM engines.
    Loads an 8- or 16-bit dump plus a sibling/`<id>.keymap.json`, then plays it
    with nearest-region pitch mapping (16 voices, denormal-safe float math). */
class GenericRomEngine final : public PcmRomEngine {
  public:
    GenericRomEngine(String name, int bitsPerSample) : engineName(std::move(name)), bits(bitsPerSample) {
        prefix = String(engineName);
        status = prefix;
        sourceRate = 32000.0;
        defaultChunk = 4096;
        defaultStartNote = 36;
        useEnvelope = true;
        loopPlayback = true;
        linearInterpolation = true;
    }
    const char* getName() const override { return engineName.toRawUTF8(); }
    void setSourceRate(double rate) { sourceRate = rate; }

    bool loadRom(const File& file) {
        if (bits == 16) return loadRaw16(file);
        return loadRaw8(file);
    }

  private:
    String engineName;
    int bits = 16;
};

} // namespace ss
