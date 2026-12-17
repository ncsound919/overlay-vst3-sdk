#pragma once
// Wavetable + granular hybrid engine. The grain source is a synthesized
// harmonic buffer; grains are spawned deterministically from a fixed-seed PRNG
// (OPK determinism rule) and mixed with the wavetable oscillator.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

#include "../Engine.h"
#include "../Json.h"

namespace ss {

class WavetableGranularEngine : public Engine {
  public:
    const char* getName() const override { return "WT+Granular Hybrid"; }

    void prepare(const EngineContext& ctx) override {
        Engine::prepare(ctx);
        sr = std::max(1.0, ctx.sampleRate);
        const int len = clampValue(2048, 48000, static_cast<int>(sr));
        grainBuf.assign(static_cast<std::size_t>(len), 0.0f);
        const double f0 = 110.0;
        for (int i = 0; i < len; ++i) {
            const double ph = 2.0 * kPiD * f0 * static_cast<double>(i) / sr;
            const double v = std::sin(ph) + 0.45 * std::sin(2.0 * ph) + 0.22 * std::sin(3.0 * ph) +
                             0.1 * std::sin(5.0 * ph);
            grainBuf[static_cast<std::size_t>(i)] = static_cast<float>(v * 0.55);
        }
        reset();
    }

    void reset() override {
        for (auto& v : voices) v = {};
        for (auto& g : grains) g.active = false;
        spawnAccum = 0.0f;
    }

    void noteOn(int note, float velocity) {
        for (auto& v : voices) {
            if (!v.active) {
                v = {};
                v.active = true;
                v.note = note;
                v.vel = clampValue(0.05f, 1.0f, velocity);
                v.env = 0.0f;
                v.release = false;
                return;
            }
        }
        voices[0] = {};
        voices[0].active = true;
        voices[0].note = note;
        voices[0].vel = clampValue(0.05f, 1.0f, velocity);
    }

    void noteOff(int note) {
        for (auto& v : voices)
            if (v.active && v.note == note) v.release = true;
    }

    void setParam(const String& id, float value) {
        if (id == "wtPos") wtPos.store(clampValue(0.0f, 1.0f, value));
        else if (id == "wtMorph") wtMorph.store(clampValue(0.0f, 1.0f, value));
        else if (id == "grainEnabled") grainEnabled.store(value > 0.5f);
        else if (id == "grainDensity") grainDensity.store(clampValue(1.0f, 60.0f, value));
        else if (id == "grainSizeMs") grainSizeMs.store(clampValue(5.0f, 500.0f, value));
        else if (id == "grainSpray") grainSpray.store(clampValue(0.0f, 1.0f, value));
        else if (id == "grainPitch") grainPitch.store(clampValue(-24.0f, 24.0f, value));
        else if (id == "grainMix") grainMix.store(clampValue(0.0f, 1.0f, value));
        else if (id == "attack") attackMs.store(clampValue(1.0f, 5000.0f, value));
        else if (id == "release") releaseMs.store(clampValue(5.0f, 8000.0f, value));
        else if (id == "master") master.store(clampValue(0.0f, 1.5f, value));
    }

    void getState(MemoryBlock& dest) const override {
        JsonValue o = JsonValue::makeObject();
        o.set("wtPos", JsonValue(wtPos.load()));
        o.set("wtMorph", JsonValue(wtMorph.load()));
        o.set("grainEnabled", JsonValue(grainEnabled.load()));
        o.set("grainDensity", JsonValue(grainDensity.load()));
        o.set("grainSizeMs", JsonValue(grainSizeMs.load()));
        o.set("grainSpray", JsonValue(grainSpray.load()));
        o.set("grainPitch", JsonValue(grainPitch.load()));
        o.set("grainMix", JsonValue(grainMix.load()));
        o.set("attack", JsonValue(attackMs.load()));
        o.set("release", JsonValue(releaseMs.load()));
        o.set("master", JsonValue(master.load()));
        const std::string text = o.serialize();
        dest.append(text.data(), text.size());
    }

    bool handlesJsonState() const override { return true; }

    void setState(const void* data, int size) override {
        if (data == nullptr || size <= 0) return;
        const JsonValue v = JsonValue::parse(std::string_view(static_cast<const char*>(data),
                                                             static_cast<std::size_t>(size)));
        if (!v.isObject()) return;
        auto f = [&](const char* k) { return v.get(k).toFloat(); };
        if (v.has("wtPos")) wtPos.store(clampValue(0.0f, 1.0f, f("wtPos")));
        if (v.has("wtMorph")) wtMorph.store(clampValue(0.0f, 1.0f, f("wtMorph")));
        if (v.has("grainEnabled")) grainEnabled.store(v.get("grainEnabled").toBool());
        if (v.has("grainDensity")) grainDensity.store(clampValue(1.0f, 60.0f, f("grainDensity")));
        if (v.has("grainSizeMs")) grainSizeMs.store(clampValue(5.0f, 500.0f, f("grainSizeMs")));
        if (v.has("grainSpray")) grainSpray.store(clampValue(0.0f, 1.0f, f("grainSpray")));
        if (v.has("grainPitch")) grainPitch.store(clampValue(-24.0f, 24.0f, f("grainPitch")));
        if (v.has("grainMix")) grainMix.store(clampValue(0.0f, 1.0f, f("grainMix")));
        if (v.has("attack")) attackMs.store(clampValue(1.0f, 5000.0f, f("attack")));
        if (v.has("release")) releaseMs.store(clampValue(5.0f, 8000.0f, f("release")));
        if (v.has("master")) master.store(clampValue(0.0f, 1.5f, f("master")));
    }

    void process(AudioBuffer& buffer, MidiBuffer& midi) override {
        for (const auto& meta : midi) {
            const auto m = meta.getMessage();
            if (m.isNoteOn()) noteOn(m.getNoteNumber(), m.getFloatVelocity());
            else if (m.isNoteOff()) noteOff(m.getNoteNumber());
            else if (m.isAllNotesOff() || m.isAllSoundOff()) reset();
        }
        const int n = buffer.getNumSamples();
        if (n <= 0 || buffer.getNumChannels() <= 0) return;
        auto* L = buffer.getWritePointer(0);
        auto* R = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;

        const float pWtPos = wtPos.load();
        const float pWtMorph = wtMorph.load();
        const bool pGrainOn = grainEnabled.load();
        const float pDensity = grainDensity.load();
        const float pMix = grainMix.load();
        const float atk = 1.0f / std::max(1.0f, attackMs.load() * 0.001f * static_cast<float>(sr));
        const float rel = 1.0f / std::max(1.0f, releaseMs.load() * 0.001f * static_cast<float>(sr));
        const float outMaster = master.load();
        if (grainBuf.empty()) return;

        for (int i = 0; i < n; ++i) {
            float s = 0.0f;
            for (auto& v : voices) {
                if (!v.active) continue;
                if (v.release) {
                    v.env -= rel;
                    if (v.env <= 0.0f) {
                        v.active = false;
                        continue;
                    }
                } else {
                    v.env = std::min(1.0f, v.env + atk);
                }
                const double freq = 440.0 * std::pow(2.0, (v.note - 69) / 12.0);
                const double inc = freq / sr;
                s += wtSample(v.phase, pWtPos, pWtMorph) * v.env * v.vel;
                v.phase += inc;
                if (v.phase >= 1.0) v.phase -= 1.0;
            }

            float gOut = 0.0f;
            if (pGrainOn) {
                spawnAccum += pDensity / static_cast<float>(sr);
                while (spawnAccum >= 1.0f) {
                    spawnAccum -= 1.0f;
                    spawnGrain();
                }
                for (auto& g : grains) {
                    if (!g.active) continue;
                    const float env = grainEnv(static_cast<float>(g.pos) / static_cast<float>(g.dur));
                    const int idx = static_cast<int>(g.posBuf) % static_cast<int>(grainBuf.size());
                    gOut += grainBuf[static_cast<std::size_t>(idx)] * env * g.amp;
                    g.posBuf += g.step;
                    if (g.posBuf >= static_cast<double>(grainBuf.size()))
                        g.posBuf -= static_cast<double>(grainBuf.size());
                    g.pos++;
                    if (g.pos >= g.dur) g.active = false;
                }
            }

            const float out = (s * (1.0f - pMix * 0.5f) + gOut * pMix) * outMaster * 0.25f;
            L[i] += out;
            if (R) R[i] += out;
        }
    }

    String getStatus() const override { return "WT+Granular Hybrid: wavetable morph + grain cloud"; }

  private:
    struct Voice {
        bool active = false, release = false;
        int note = 60;
        float vel = 0.8f;
        double phase = 0.0;
        float env = 0.0f;
    };
    struct Grain {
        bool active = false;
        int pos = 0, dur = 1024;
        double posBuf = 0.0, step = 1.0;
        float amp = 0.2f;
    };

    static float wtSample(double phase, float pos, float morph) {
        const float p = static_cast<float>(phase);
        const float sine = std::sin(kTwoPi * p);
        const float tri = 2.0f * std::abs(2.0f * p - 1.0f) - 1.0f;
        const float saw = 2.0f * p - 1.0f;
        const float sq = p < 0.5f ? 1.0f : -1.0f;
        float a = sine, b = tri, t = clampValue(0.0f, 1.0f, pos) * 3.0f;
        if (t <= 1.0f) {
            a = sine;
            b = tri;
        } else if (t <= 2.0f) {
            a = tri;
            b = saw;
            t -= 1.0f;
        } else {
            a = saw;
            b = sq;
            t -= 2.0f;
        }
        const float base = a + (b - a) * clampValue(0.0f, 1.0f, t);
        const float folded = std::tanh(base * (1.0f + morph * 2.0f));
        return base * (1.0f - morph * 0.3f) + folded * (morph * 0.3f);
    }

    static float grainEnv(float t) {
        t = clampValue(0.0f, 1.0f, t);
        return 0.5f - 0.5f * std::cos(kTwoPi * t);
    }

    void spawnGrain() {
        const float sizeMs = grainSizeMs.load();
        const float sprayAmt = grainSpray.load();
        const float pitch = grainPitch.load();
        for (auto& g : grains) {
            if (g.active) continue;
            g.active = true;
            g.pos = 0;
            g.dur = std::max(32, static_cast<int>(sizeMs * 0.001f * static_cast<float>(sr)));
            const float spray = (rng.nextFloat() * 2.0f - 1.0f) * sprayAmt;
            const double base = static_cast<double>(grainBuf.size()) * 0.5 * (1.0 + spray);
            g.posBuf = std::fmod(std::max(0.0, base), static_cast<double>(grainBuf.size()));
            const double pitchMul =
                std::pow(2.0, (pitch + (rng.nextFloat() * 2.0f - 1.0f) * sprayAmt * 2.0f) / 12.0);
            g.step = clampValue(0.25, 4.0, pitchMul);
            g.amp = 0.15f + rng.nextFloat() * 0.1f;
            return;
        }
    }

    std::array<Voice, 8> voices{};
    std::array<Grain, 48> grains{};
    std::vector<float> grainBuf;
    Random rng{0x5eedu};
    double sr = 44100.0;
    float spawnAccum = 0.0f;

    std::atomic<float> wtPos{0.3f}, wtMorph{0.2f};
    std::atomic<bool> grainEnabled{true};
    std::atomic<float> grainDensity{12.0f}, grainSizeMs{80.0f}, grainSpray{0.2f},
        grainPitch{0.0f}, grainMix{0.35f};
    std::atomic<float> attackMs{8.0f}, releaseMs{250.0f}, master{0.9f};
};

} // namespace ss
