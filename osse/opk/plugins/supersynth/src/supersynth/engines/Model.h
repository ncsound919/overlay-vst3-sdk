#pragma once
// Native model engines for the firmware-only machines. Three DSP families
// share one voice framework:
//   - Analog   : 1-3 oscillators (saw/pulse/sub/noise/PD/supersaw) -> SVF -> VCA
//   - Fm4      : four-operator FM
//   - Wavetable: two scanning wavetable oscillators -> SVF -> VCA
// Ported framework-free; the per-sample DSP is unchanged from the original.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <random>
#include <vector>

#include "../Dsp.h"
#include "../Engine.h"
#include "../Json.h"
#include "CleanRoomFm.h"

namespace ss {

class ModelEngine : public Engine {
  public:
    enum class Kind {
        Dx11, MicroWave,
        Jupiter6, PolySix, CasioCZ101, ElkaSynthex,
        MemoryMoog, MoogSource, Matrix12, Ax80, Oscar, CrumarBit,
        Ax60, Vx600, Juno6, Jp8000
    };

    explicit ModelEngine(Kind kind);
    const char* getName() const override;

    void prepare(const EngineContext& ctx) override;
    void handleMidi(const MidiMessage& msg) override;
    void process(AudioBuffer& buffer, MidiBuffer& midi) override;
    String getStatus() const override { return status; }
    bool loadWavetableRom(const File& file);
    bool loadPatchData(const void* data, int size) override;
    bool loadFmVced(const File& file);
    void getState(MemoryBlock& dest) const override;
    void setState(const void* data, int size) override;
    bool handlesJsonState() const override { return true; }

    /** Per-engine voice state from the React panels, as JSON. */
    bool setStateFromJson(const String& json);

    /** The voice this engine is currently playing, for round-tripping state. */
    String getVoiceJson() const;

    /** Rebuilds the voice from the ten global macros the way the pre-fix build
        did. Used by the offline render harness to A/B the per-engine voice fix. */
    void applyLegacyGlobalMacros();

    void setCutoff(float v) override {
        cfg.cutoff = clampValue(20.0f, 20000.0f, baseCfg.cutoff * (v / kMacroCutoff));
    }
    void setResonance(float v) override {
        cfg.resonance = clampValue(0.1f, 12.0f, baseCfg.resonance * (v / kMacroResonance));
    }
    void setEnvAmount(float v) override {
        cfg.envAmount = clampValue(0.0f, 1.0f, baseCfg.envAmount * (v / kMacroEnvAmount));
    }
    void setAttack(float v) override {
        cfg.attack = clampValue(0.001f, 5.0f, baseCfg.attack * (v / kMacroAttack));
    }
    void setDecay(float v) override {
        cfg.decay = clampValue(0.01f, 8.0f, baseCfg.decay * (v / kMacroDecay));
    }
    void setSustain(float v) override {
        cfg.sustain = clampValue(0.0f, 1.0f, baseCfg.sustain * (v / kMacroSustain));
    }
    void setReleaseTime(float v) override {
        cfg.release = clampValue(0.01f, 10.0f, baseCfg.release * (v / kMacroRelease));
    }
    void setLfoRate(float v) override {
        cfg.lfoRate = clampValue(0.01f, 20.0f, baseCfg.lfoRate * (v / kMacroLfoRate));
    }
    void setLfoDepth(float v) override {
        cfg.lfoDepth = clampValue(0.0f, 1.0f, baseCfg.lfoDepth + (v - kMacroLfoDepth));
    }
    void setWavePosition(float v) override { wavePosNorm = clampValue(0.0f, 1.0f, v); }
    void setDrive(float v) override {
        const float mult = 1.0f + clampValue(0.0f, 1.0f, v) * 3.0f;
        cfg.drive = clampValue(0.1f, 10.0f, baseCfg.drive * mult);
    }
    void setKeytrack(float v) override { keytrackAmount = clampValue(0.0f, 1.0f, v); }
    void setGlide(float v) override { glideSeconds = clampValue(0.0f, 2.0f, v); }
    void setSpread(float v) override { spreadAmount = clampValue(0.0f, 1.0f, v); }

    // Absorbs the message-thread JSON voice state (used by tests and the UI).
    void applyJsonStateNow(const String& json);

  private:
    enum class Type { Analog, Fm4, Wavetable };

    static constexpr float kMacroCutoff = 8000.0f;
    static constexpr float kMacroResonance = 1.0f;
    static constexpr float kMacroEnvAmount = 0.5f;
    static constexpr float kMacroAttack = 0.01f;
    static constexpr float kMacroDecay = 0.4f;
    static constexpr float kMacroSustain = 0.7f;
    static constexpr float kMacroRelease = 0.4f;
    static constexpr float kMacroLfoRate = 1.0f;
    static constexpr float kMacroLfoDepth = 0.2f;

    struct Config {
        const char* name = "";
        Type type = Type::Analog;
        int oscs = 1;
        float detuneCents = 0.0f;
        bool pulse = false;
        bool sub = false;
        bool noise = false;
        bool chorus = false;
        int filterMode = 0; // 0 LP, 1 BP, 2 HP
        float cutoff = 8000.0f;
        float resonance = 0.2f;
        float envAmount = 0.5f;
        float attack = 0.01f;
        float decay = 0.4f;
        float sustain = 0.7f;
        float release = 0.4f;
        float lfoRate = 1.0f;
        float lfoDepth = 0.0f;
        float drive = 1.0f;
        float pdAmount = 0.0f;
        float superSaw = 0.0f;
        float fmIndex = 0.0f;
        int fmAlgo = 0;
        int chorusMode = 0;
        int filterPoles = 4;
        float pw = 0.5f;
        bool ringMod = false;
    };

    struct Voice {
        bool active = false;
        int note = 60;
        float vel = 0.0f;
        double currentNote = 60.0;
        double targetNote = 60.0;
        double ph[7]{};
        double lfoPh = 0.0;
        double wtPh[2]{};
        float ampEnv = 0.0f;
        int envStage = 0;
        float fmPh[4]{};
        float fmOpEnv[4]{0.f, 0.f, 0.f, 0.f};
        int fmOpStage[4]{0, 0, 0, 0};
        float fb = 0.0f;
        StateVariableTPTFilter filter;
    };

    static constexpr int kVoices = 16;
    static constexpr int kFrames = 64;
    static constexpr int kTable = 256;

    struct VoiceExtra {
        struct LadderZdf {
            double stage[4]{0, 0, 0, 0};
            double delay[4]{0, 0, 0, 0};
            double tune = 0.0;
            double res = 0.0;
            double drive = 1.0;
            void reset() {
                for (int i = 0; i < 4; ++i) {
                    stage[i] = 0;
                    delay[i] = 0;
                }
            }
            void setCoeffs(double cutoffHz, double resonance, double sr);
            double process(double x);
        } ladder;
        double driftHz = 0.0;
        double driftPhase = 0.0;
        double driftCurrent = 0.0;
        double driftTarget = 0.0;
        int driftSamplesLeft = 0;
        double dcX1 = 0.0;
        double dcY1 = 0.0;
    };

    Kind kind = Kind::Dx11;
    Config cfg{};
    Config factoryCfg{};
    Config baseCfg{};
    std::array<Voice, kVoices> voices{};
    std::vector<VoiceExtra> voiceExtra;
    String status;
    std::mt19937 rng{0x5eed};
    std::vector<float> tables;
    bool wtRomLoaded = false;
    float wavePosNorm = 0.5f;
    float keytrackAmount = 0.0f;
    float glideSeconds = 0.0f;
    float spreadAmount = 0.0f;
    double lastTriggeredNote = 60.0;
    std::vector<float> chorusBufL;
    std::vector<float> chorusBufR;
    int chorusPos = 0;
    double chorusPh1 = 0.0;
    double chorusPh2 = 0.0;
    float chorusLpL = 0.0f;
    float chorusLpR = 0.0f;
    double sampleRate = 44100.0;
    float bbdInL = 0.0f, bbdInR = 0.0f, bbdOutL = 0.0f, bbdOutR = 0.0f;
    CleanRoomFmEngine fm;

    void buildTables();
    void trigger(int note, float vel);
    void release(int note);
    float renderVoice(Voice& v);
    double oscValue(Voice& v, int osc, double freq, double sr);
    double wtValue(Voice& v, int osc, double freq, double sr);
    float fmSample(Voice& v, double freq);
    void advanceEnv(Voice& v, double sr);
};

// ------------------------------------------------------------------ helpers --
inline double modelWrapPhase(double p) {
    p -= std::floor(p);
    return p < 0.0 ? p + 1.0 : p;
}

inline double modelPolyBlep(double t, double dt) {
    if (dt <= 0.0) return 0.0;
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0;
    }
    if (t > 1.0 - dt) {
        t = (t - 1.0) / dt;
        return t * t + t + t + 1.0;
    }
    return 0.0;
}

inline double modelFastTanh(double x) {
    const double x2 = x * x;
    return x * (27.0 + x2) / (27.0 + 9.0 * x2);
}

inline double modelFmWave(double ph, int wave) {
    const double x = ph - std::floor(ph);
    const double s = std::sin(kTwoPiD * x);
    switch (wave & 3) {
        case 0: return s;
        case 1: return s >= 0.0 ? s : 0.0;
        case 2: return std::abs(s) * 2.0 - 1.0;
        default: return 2.0 * x - 1.0;
    }
}

inline void ModelEngine::VoiceExtra::LadderZdf::setCoeffs(double cutoffHz, double resonance,
                                                         double sr) {
    const double fc = clampValue(20.0, sr * 0.45, cutoffHz);
    const double x = fc / sr;
    tune = 1.0 - std::exp(-2.0 * kPiD * x);
    res = clampValue(0.0, 1.0, resonance * 0.24);
    const double g = tune;
    const double resComp = 1.0 + 0.5 * g - 0.35 * g * g;
    drive = 1.0 / std::max(0.5, resComp);
}

inline double ModelEngine::VoiceExtra::LadderZdf::process(double x) {
    const double thermal = 0.9;
    const double input = modelFastTanh(x * drive / thermal) * thermal;
    const double fbGain = res * 4.0;
    const double fb = modelFastTanh(delay[3] * fbGain / thermal) * thermal;
    double u = input - fb;

    for (int i = 0; i < 4; ++i) {
        const double stageIn = modelFastTanh(u / thermal) * thermal;
        stage[i] += tune * (stageIn - modelFastTanh(stage[i] / thermal) * thermal);
        if (!std::isfinite(stage[i])) stage[i] = 0.0;
        stage[i] = clampValue(-4.0, 4.0, stage[i]);
        delay[i] = stage[i];
        u = stage[i];
    }

    const double out = stage[3];
    return modelFastTanh((out + input * res * 0.25) * (1.0 + res * 0.15));
}

inline ModelEngine::ModelEngine(Kind k) : kind(k) {
    auto set = [this](const char* name, Type type, int oscs, float detune, bool pulse, bool sub,
                      bool noise, bool chorus, int filterMode, float cutoff, float resonance,
                      float envAmount, float a, float d, float s, float r, float lfoRate,
                      float lfoDepth, float drive, float pd, float superSaw, float fmIndex) {
        cfg = Config{name, type, oscs, detune, pulse, sub, noise, chorus, filterMode, cutoff,
                     resonance, envAmount, a, d, s, r, lfoRate, lfoDepth, drive, pd, superSaw,
                     fmIndex, 0, 0};
    };

    switch (kind) {
        case Kind::Dx11:
            set("Yamaha DX11", Type::Fm4, 4, 0, false, false, false, false, 0, 7000, 0.2f, 0.4f,
                0.01f, 0.45f, 0.7f, 0.35f, 4.0f, 0.0f, 1.0f, 0.0f, 0.0f, 2.8f);
            break;
        case Kind::MicroWave:
            set("Waldorf MicroWave", Type::Wavetable, 2, 9, false, false, false, false, 0, 7600,
                0.35f, 0.45f, 0.02f, 0.5f, 0.7f, 0.45f, 0.4f, 0.3f, 1.1f, 0.0f, 0.0f, 0.0f);
            break;
        case Kind::Jupiter6:
            set("Roland Jupiter-6", Type::Analog, 2, 9, true, false, false, false, 0, 5200, 0.45f,
                0.60f, 0.01f, 0.5f, 0.72f, 0.40f, 5.2f, 0.15f, 1.15f, 0.0f, 0.0f, 0.0f);
            break;
        case Kind::PolySix:
            set("Korg PolySix", Type::Analog, 2, 12, true, false, false, true, 0, 4300, 0.40f,
                0.55f, 0.012f, 0.55f, 0.75f, 0.45f, 4.6f, 0.18f, 1.05f, 0.0f, 0.0f, 0.0f);
            break;
        case Kind::CasioCZ101:
            set("Casio CZ-101", Type::Analog, 2, 6, false, false, false, false, 0, 8200, 0.2f,
                0.45f, 0.02f, 0.5f, 0.6f, 0.4f, 5.0f, 0.12f, 1.0f, 0.85f, 0.0f, 0.0f);
            break;
        case Kind::ElkaSynthex:
            set("Elka Synthex", Type::Analog, 2, 7, true, false, false, true, 0, 6000, 0.35f,
                0.55f, 0.012f, 0.5f, 0.74f, 0.45f, 4.8f, 0.16f, 1.08f, 0.0f, 0.0f, 0.0f);
            break;
        case Kind::MemoryMoog:
            set("Moog MemoryMoog", Type::Analog, 3, 11, true, true, false, false, 0, 3800, 0.55f,
                0.70f, 0.008f, 0.5f, 0.72f, 0.42f, 4.4f, 0.14f, 1.25f, 0.0f, 0.0f, 0.0f);
            break;
        case Kind::MoogSource:
            set("Moog Source", Type::Analog, 2, 5, false, true, false, false, 0, 3200, 0.52f,
                0.65f, 0.01f, 0.45f, 0.7f, 0.38f, 4.1f, 0.12f, 1.2f, 0.0f, 0.0f, 0.0f);
            break;
        case Kind::Matrix12:
            set("Oberheim Matrix-12", Type::Analog, 2, 10, true, false, false, false, 0, 5000,
                0.42f, 0.58f, 0.012f, 0.5f, 0.73f, 0.42f, 4.6f, 0.16f, 1.12f, 0.0f, 0.0f, 0.0f);
            break;
        case Kind::Ax80:
            set("Akai AX80", Type::Analog, 2, 8, true, false, false, false, 0, 4600, 0.45f,
                0.55f, 0.012f, 0.5f, 0.72f, 0.4f, 4.8f, 0.15f, 1.08f, 0.0f, 0.0f, 0.0f);
            break;
        case Kind::Oscar:
            set("Elka Oscar", Type::Analog, 2, 12, true, false, false, false, 0, 5400, 0.55f,
                0.62f, 0.01f, 0.48f, 0.7f, 0.4f, 5.0f, 0.18f, 1.15f, 0.0f, 0.0f, 0.0f);
            break;
        case Kind::CrumarBit:
            set("Crumar Bit One", Type::Analog, 2, 9, true, true, false, true, 0, 4400, 0.38f,
                0.55f, 0.012f, 0.52f, 0.73f, 0.42f, 4.7f, 0.16f, 1.08f, 0.0f, 0.0f, 0.0f);
            break;
        case Kind::Ax60:
            set("Akai AX60", Type::Analog, 1, 0, true, true, false, false, 0, 4800, 0.46f, 0.58f,
                0.01f, 0.5f, 0.72f, 0.4f, 4.9f, 0.15f, 1.12f, 0.0f, 0.0f, 0.0f);
            break;
        case Kind::Vx600:
            set("Akai VX600", Type::Analog, 2, 14, true, false, false, false, 0, 5600, 0.46f,
                0.60f, 0.01f, 0.5f, 0.72f, 0.4f, 5.1f, 0.16f, 1.12f, 0.0f, 0.0f, 0.0f);
            break;
        case Kind::Juno6:
            set("Roland Juno-6", Type::Analog, 1, 0, true, true, false, true, 0, 6200, 0.30f,
                0.55f, 0.012f, 0.52f, 0.74f, 0.45f, 4.5f, 0.14f, 1.05f, 0.0f, 0.0f, 0.0f);
            break;
        case Kind::Jp8000:
            set("Roland JP-8000", Type::Analog, 7, 18, false, false, false, false, 0, 8000, 0.38f,
                0.55f, 0.01f, 0.5f, 0.72f, 0.42f, 5.4f, 0.16f, 1.12f, 0.0f, 1.0f, 0.0f);
            break;
    }
    if (kind == Kind::Juno6) cfg.chorusMode = 3; // I+II default

    switch (kind) {
        case Kind::PolySix: cfg.filterPoles = 4; cfg.pw = 0.5f; break;
        case Kind::Jupiter6: cfg.filterPoles = 4; cfg.pw = 0.5f; break;
        case Kind::Juno6: cfg.filterPoles = 4; cfg.pw = 0.5f; break;
        case Kind::Jp8000: cfg.filterPoles = 4; cfg.pw = 0.5f; break;
        case Kind::MemoryMoog: cfg.filterPoles = 4; cfg.pw = 0.52f; break;
        case Kind::MoogSource: cfg.filterPoles = 4; cfg.pw = 0.52f; break;
        case Kind::Matrix12: cfg.filterPoles = 4; cfg.pw = 0.45f; cfg.ringMod = true; break;
        case Kind::Ax80: cfg.filterPoles = 2; cfg.pw = 0.45f; break;
        case Kind::Oscar: cfg.filterPoles = 2; cfg.pw = 0.35f; cfg.ringMod = true; break;
        case Kind::ElkaSynthex: cfg.filterPoles = 4; cfg.pw = 0.42f; cfg.ringMod = true; break;
        case Kind::CrumarBit: cfg.filterPoles = 4; cfg.pw = 0.5f; break;
        case Kind::Ax60: cfg.filterPoles = 4; cfg.pw = 0.25f; break;
        case Kind::Vx600: cfg.filterPoles = 4; cfg.pw = 0.5f; break;
        case Kind::CasioCZ101: cfg.filterPoles = 4; break;
        case Kind::Dx11:
        case Kind::MicroWave: break;
    }

    factoryCfg = cfg;
    baseCfg = cfg;
    status = String(cfg.name) + ": native DSP model (component-informed, firmware reference)";
}

inline const char* ModelEngine::getName() const { return cfg.name; }

inline void ModelEngine::buildTables() {
    tables.assign(static_cast<std::size_t>(kFrames * kTable), 0.0f);
    for (int f = 0; f < kFrames; ++f) {
        const float bright = 0.18f + 0.82f * static_cast<float>(f) / static_cast<float>(kFrames - 1);
        for (int h = 1; h <= 16; ++h) {
            float amp = std::pow(bright, static_cast<float>(h - 1)) / static_cast<float>(h);
            if ((f & 1) == 0 && (h & 1) == 0) amp *= 0.35f;
            for (int i = 0; i < kTable; ++i) {
                const float ph = static_cast<float>(i) / static_cast<float>(kTable);
                tables[static_cast<std::size_t>(f * kTable + i)] +=
                    amp * static_cast<float>(std::sin(kTwoPiD * ph * h));
            }
        }
        float peak = 0.0f;
        for (int i = 0; i < kTable; ++i)
            peak = std::max(peak, std::abs(tables[static_cast<std::size_t>(f * kTable + i)]));
        if (peak > 1e-6f) {
            const float norm = 0.9f / peak;
            for (int i = 0; i < kTable; ++i)
                tables[static_cast<std::size_t>(f * kTable + i)] *= norm;
        }
    }
}

inline void ModelEngine::prepare(const EngineContext& ctx) {
    Engine::prepare(ctx);
    sampleRate = std::max(8000.0, ctx.sampleRate);
    voiceExtra.assign(kVoices, VoiceExtra{});
    for (int i = 0; i < kVoices; ++i) {
        voices[static_cast<std::size_t>(i)] = Voice{};
        const ProcessSpec spec{sampleRate, static_cast<std::uint32_t>(std::max(32, ctx.maxBlockSize)), 1};
        auto& filter = voices[static_cast<std::size_t>(i)].filter;
        filter.prepare(spec);
        filter.setType(cfg.filterMode == 1 ? FilterType::bandPass
                                          : cfg.filterMode == 2 ? FilterType::highPass
                                                                : FilterType::lowPass);
        filter.setResonance(clampValue(0.1f, 10.0f, cfg.resonance * 4.0f));
        const double seed = static_cast<double>(i + 1);
        voiceExtra[static_cast<std::size_t>(i)].driftHz = 0.15 * std::sin(seed * 1.73);
        voiceExtra[static_cast<std::size_t>(i)].driftPhase = seed * 0.37;
        voiceExtra[static_cast<std::size_t>(i)].ladder.reset();
    }
    if (cfg.type == Type::Wavetable && !wtRomLoaded) buildTables();
    if (cfg.type == Type::Fm4) {
        fm.prepare(sampleRate);
        fm.setPatch(CleanRoomFmEngine::dx11DefaultPatch());
    }
    chorusBufL.assign(8192, 0.0f);
    chorusBufR.assign(8192, 0.0f);
    chorusPos = 0;
    chorusPh1 = 0.0;
    chorusPh2 = 0.0;
    chorusLpL = 0.0f;
    chorusLpR = 0.0f;
    if (wtRomLoaded && cfg.type == Type::Wavetable)
        status = String(cfg.name) + ": native wavetable DSP (ROM loaded)";
    else if (cfg.type == Type::Fm4)
        status = String(cfg.name) + ": native clean-room FM (OPM-style, no Nuked/ymfm code)";
    else
        status = String(cfg.name) + ": native " +
                 (cfg.type == Type::Wavetable
                      ? "wavetable DSP"
                      : "analog DSP model (component-informed ladder/chorus; firmware reference)");
}

inline void ModelEngine::trigger(int note, float vel) {
    if (cfg.type == Type::Fm4) {
        fm.noteOn(note, clampValue(0.0f, 1.0f, vel));
        return;
    }
    int slot = -1;
    for (int i = 0; i < kVoices; ++i)
        if (!voices[static_cast<std::size_t>(i)].active) {
            slot = i;
            break;
        }
    if (slot < 0) slot = 0;
    auto& v = voices[static_cast<std::size_t>(slot)];
    v.active = true;
    v.note = note;
    v.targetNote = static_cast<double>(note);
    v.currentNote = (glideSeconds > 0.0005) ? lastTriggeredNote : static_cast<double>(note);
    lastTriggeredNote = static_cast<double>(note);
    v.vel = clampValue(0.0f, 1.0f, vel);
    v.envStage = 0;
    v.ampEnv = 0.0f;
    v.lfoPh = 0.0;
    v.fb = 0.0f;
    for (double& p : v.ph) p = static_cast<double>(rng()) / static_cast<double>(std::mt19937::max());
    for (int i = 0; i < 4; ++i) {
        v.fmPh[i] = 0.0f;
        v.fmOpEnv[i] = 0.0f;
        v.fmOpStage[i] = 0;
    }
    v.wtPh[0] = 0.0;
    v.wtPh[1] = 2.5;
    v.filter.reset();
    voiceExtra[static_cast<std::size_t>(slot)].ladder.reset();
}

inline void ModelEngine::release(int note) {
    if (cfg.type == Type::Fm4) {
        fm.noteOff(note);
        return;
    }
    for (auto& v : voices)
        if (v.active && v.note == note) v.envStage = 3;
}

inline void ModelEngine::advanceEnv(Voice& v, double sr) {
    const double a = std::max(0.001, static_cast<double>(cfg.attack));
    const double d = std::max(0.01, static_cast<double>(cfg.decay));
    const double s = clampValue(0.0, 1.0, static_cast<double>(cfg.sustain));
    const double r = std::max(0.02, static_cast<double>(cfg.release));
    if (v.envStage == 0) {
        v.ampEnv += static_cast<float>(1.0 / (a * sr));
        if (v.ampEnv >= 1.0f) {
            v.ampEnv = 1.0f;
            v.envStage = 1;
        }
    } else if (v.envStage == 1) {
        const double coeff = 1.0 - std::exp(-4.0 / (d * sr));
        v.ampEnv += static_cast<float>((s - static_cast<double>(v.ampEnv)) * coeff);
        if (std::abs(static_cast<double>(v.ampEnv) - s) <= 0.0002) {
            v.ampEnv = static_cast<float>(s);
            v.envStage = 2;
        }
    } else if (v.envStage == 2) {
        v.ampEnv = static_cast<float>(s);
    } else {
        const double coeff = 1.0 - std::exp(-5.0 / (r * sr));
        v.ampEnv += static_cast<float>((0.0 - static_cast<double>(v.ampEnv)) * coeff);
        if (v.ampEnv <= 0.00005f) {
            v.ampEnv = 0.0f;
            v.active = false;
        }
    }
}

inline double ModelEngine::oscValue(Voice& v, int osc, double freq, double sr) {
    const double dt = freq / sr;
    v.ph[osc] = modelWrapPhase(v.ph[osc] + dt);
    const double ph = v.ph[osc];

    if (cfg.pdAmount > 0.0f) {
        // Casio CZ phase distortion: F(phi) piecewise, out = cos(2*pi*F(phi)).
        const double dcw = clampValue(0.0, 1.0, static_cast<double>(cfg.pdAmount));
        const double d = clampValue(0.002, 0.5, 0.5 * std::pow(0.02, dcw));
        const double f = ph < d ? ph / (2.0 * d) : 0.5 + (ph - d) / (2.0 * (1.0 - d));
        return std::cos(kTwoPiD * clampValue(0.0, 1.0, f));
    }

    double saw = 2.0 * ph - 1.0;
    saw -= modelPolyBlep(ph, dt);

    if (cfg.pulse && (osc > 0 || cfg.oscs == 1)) {
        const double pw = clampValue(0.05, 0.95,
                                     static_cast<double>(cfg.pw) +
                                         0.12 * static_cast<double>(cfg.lfoDepth) *
                                             std::sin(v.lfoPh * kTwoPiD));
        double pulse = ph < pw ? 1.0 : -1.0;
        pulse += modelPolyBlep(ph, dt);
        double ph2 = ph + (1.0 - pw);
        ph2 -= std::floor(ph2);
        pulse -= modelPolyBlep(ph2, dt);
        return pulse;
    }
    return saw;
}

inline double ModelEngine::wtValue(Voice& v, int osc, double freq, double sr) {
    v.ph[osc] = modelWrapPhase(v.ph[osc] + freq / sr);
    const double lfo = std::sin(kTwoPiD * v.lfoPh + (osc ? 1.7 : 0.0));
    const double base = static_cast<double>(wavePosNorm) * static_cast<double>(kFrames - 1);
    double frame = base + 2.0 * lfo * static_cast<double>(cfg.lfoDepth) + (osc ? 0.35 : -0.35);
    frame = clampValue(0.0, static_cast<double>(kFrames - 1), frame);
    const int f0 = static_cast<int>(std::floor(frame));
    const int f1 = std::min(kFrames - 1, f0 + 1);
    const double t = frame - f0;
    const double idx = v.ph[osc] * kTable;
    const int i1s = static_cast<int>(std::floor(idx)) & (kTable - 1);
    const int i0s = (i1s - 1 + kTable) & (kTable - 1);
    const int i2s = (i1s + 1) & (kTable - 1);
    const int i3s = (i1s + 2) & (kTable - 1);
    const double ft = idx - std::floor(idx);
    auto cubic = [](double a, double b, double c, double d, double x) {
        const double c0 = b;
        const double c1 = 0.5 * (c - a);
        const double c2 = a - 2.5 * b + 2.0 * c - 0.5 * d;
        const double c3 = 0.5 * (d - a) + 1.5 * (b - c);
        return ((c3 * x + c2) * x + c1) * x + c0;
    };
    auto readFrame = [&](int f) {
        const std::size_t baseIdx = static_cast<std::size_t>(f) * static_cast<std::size_t>(kTable);
        const double a = tables[baseIdx + static_cast<std::size_t>(i0s)];
        const double b = tables[baseIdx + static_cast<std::size_t>(i1s)];
        const double c = tables[baseIdx + static_cast<std::size_t>(i2s)];
        const double d = tables[baseIdx + static_cast<std::size_t>(i3s)];
        return cubic(a, b, c, d, ft);
    };
    return readFrame(f0) + (readFrame(f1) - readFrame(f0)) * t;
}

inline float ModelEngine::fmSample(Voice& v, double freq) {
    struct Alg {
        int fb;
        std::uint8_t mod[4];
        std::uint8_t car;
    };
    static constexpr Alg algs[8] = {
        {3, {0x2, 0x4, 0x8, 0x0}, 0x1}, // 1: 4>3>2>1
        {3, {0x2, 0xC, 0x0, 0x0}, 0x1}, // 2: 3>2>1, 4>2
        {3, {0xA, 0x0, 0x8, 0x0}, 0x1}, // 3: 4>3>1, 2>1
        {3, {0x6, 0x8, 0x8, 0x0}, 0x1}, // 4: 4>3>1, 4>2>1
        {3, {0xE, 0x0, 0x0, 0x0}, 0x1}, // 5: 2>1,3>1,4>1
        {3, {0x0, 0x4, 0x4, 0x4}, 0xF}, // 6
        {3, {0x2, 0x0, 0x8, 0x0}, 0x3}, // 7: 4>3,2>1
        {3, {0x0, 0x0, 0x0, 0x0}, 0xF}, // 8: all carriers
    };
    const int ai = clampValue(0, 7, cfg.fmAlgo);
    const Alg& a = algs[static_cast<std::size_t>(ai)];

    const double ratios[4] = {1.0, 2.0, 3.0, 1.0};
    const double levels[4] = {1.0, 0.85, 0.75, 0.7};
    const double ratesA[4] = {1.0 / 0.01, 1.0 / 0.02, 1.0 / 0.03, 1.0 / 0.04};
    const double ratesD[4] = {1.0 / 0.35, 1.0 / 0.45, 1.0 / 0.55, 1.0 / 0.65};
    const double sust[4] = {0.75, 0.60, 0.50, 0.45};
    const double ratesR[4] = {1.0 / 0.25, 1.0 / 0.30, 1.0 / 0.35, 1.0 / 0.40};

    for (int op = 0; op < 4; ++op) {
        float& e = v.fmOpEnv[op];
        int& st = v.fmOpStage[op];
        if (v.envStage == 3) st = 3;
        if (st == 0) {
            e += static_cast<float>(ratesA[op] / sampleRate);
            if (e >= 1.0f) {
                e = 1.0f;
                st = 1;
            }
        } else if (st == 1) {
            e -= static_cast<float>((1.0 - sust[op]) * ratesD[op] / sampleRate);
            if (e <= static_cast<float>(sust[op])) {
                e = static_cast<float>(sust[op]);
                st = 2;
            }
        } else if (st == 2) {
            e = static_cast<float>(sust[op]);
            if (v.envStage == 3) st = 3;
        } else {
            e -= static_cast<float>(std::max(0.001f, e) * ratesR[op] / sampleRate);
            if (e < 0.0001f) e = 0.0f;
        }
    }

    double out[4] = {};
    for (int op = 3; op >= 0; --op) {
        const double inc = freq * ratios[op] / sampleRate;
        v.fmPh[op] = static_cast<float>(modelWrapPhase(static_cast<double>(v.fmPh[op]) + inc));
        double mod = 0.0;
        for (int m = 0; m < 4; ++m)
            if (a.mod[op] & (1 << m)) mod += out[m];
        if (op == a.fb) mod += static_cast<double>(v.fb) * 0.18;
        const double w = modelFmWave(static_cast<double>(v.fmPh[op]) +
                                         clampValue(-8.0, 8.0, mod * static_cast<double>(cfg.fmIndex)),
                                     op);
        if (op == a.fb) v.fb = static_cast<float>(w * 0.5);
        out[op] = w * static_cast<double>(v.fmOpEnv[op]) * levels[op];
    }

    double mix = 0.0;
    int carriers = 0;
    for (int op = 0; op < 4; ++op) {
        if (a.car & (1 << op)) {
            mix += out[op];
            ++carriers;
        }
    }
    if (carriers > 0) mix /= static_cast<double>(carriers);
    return static_cast<float>(clampValue(-1.5, 1.5, mix));
}

inline float ModelEngine::renderVoice(Voice& v) {
    const int vi = static_cast<int>(&v - voices.data());
    advanceEnv(v, sampleRate);
    if (!v.active) return 0.0f;

    v.lfoPh = modelWrapPhase(v.lfoPh + static_cast<double>(cfg.lfoRate) / sampleRate);
    if (glideSeconds > 0.0005) {
        const double step = 1.0 / (glideSeconds * sampleRate);
        if (v.currentNote < v.targetNote)
            v.currentNote = std::min(v.targetNote, v.currentNote + step);
        else if (v.currentNote > v.targetNote)
            v.currentNote = std::max(v.targetNote, v.currentNote - step);
    } else {
        v.currentNote = v.targetNote;
    }
    auto& vx = voiceExtra[static_cast<std::size_t>(clampValue(0, kVoices - 1, vi))];
    if (vx.driftSamplesLeft <= 0) {
        const double r01 = static_cast<double>(rng()) / static_cast<double>(std::mt19937::max());
        vx.driftTarget = (r01 * 2.0 - 1.0) * vx.driftHz;
        vx.driftSamplesLeft = static_cast<int>(sampleRate * (0.6 + 0.8 * r01));
    }
    --vx.driftSamplesLeft;
    vx.driftCurrent += (vx.driftTarget - vx.driftCurrent) * (1.0 / (0.35 * sampleRate));
    const double drift = vx.driftCurrent;
    const double base = 440.0 * std::pow(2.0, (v.currentNote - 69.0 + drift / 120.0) / 12.0);
    double x = 0.0;

    if (cfg.type == Type::Fm4) {
        x = fmSample(v, base);
    } else if (cfg.type == Type::Wavetable) {
        x = wtValue(v, 0, base, sampleRate) * 0.6;
        x += wtValue(v, 1, base * std::pow(2.0, (static_cast<double>(cfg.detuneCents) +
                                               static_cast<double>(spreadAmount) * 14.0) /
                                                  1200.0),
                     sampleRate) * 0.6;
    } else if (cfg.superSaw > 0.0f) {
        static constexpr double ratio[7] = {0.88997686, 0.93711560, 0.98047643, 1.0,
                                           1.01990632, 1.06216526, 1.10744982};
        const double amt = clampValue(0.0, 1.0, static_cast<double>(cfg.superSaw));
        const double centreMix = clampValue(0.0, 1.0, -0.55366 * amt + 0.99785);
        const double sideMix = clampValue(0.0, 1.0, -0.73764 * amt * amt + 1.2841 * amt + 0.044372);
        const double spread = clampValue(
            0.0, 1.0,
            (static_cast<double>(cfg.detuneCents) / 100.0) * (0.35 + 0.65 * amt) +
                static_cast<double>(spreadAmount) * 0.18);

        double sum = 0.0, wsum = 0.0;
        for (int o = 0; o < 7; ++o) {
            const double freq = base * (1.0 + (ratio[o] - 1.0) * spread);
            const double w = (o == 3) ? centreMix : sideMix;
            sum += oscValue(v, o, freq, sampleRate) * w;
            wsum += w;
        }
        x = sum / std::max(0.001, wsum);
    } else {
        const int nOsc = std::max(1, cfg.oscs);
        double first = 0.0, second = 0.0;
        for (int o = 0; o < nOsc; ++o) {
            const double spreadCents = static_cast<double>(spreadAmount) * 14.0;
            const double cents = (static_cast<double>(o) - (nOsc - 1) * 0.5) *
                                 (static_cast<double>(cfg.detuneCents) + spreadCents);
            const double osc = oscValue(v, o, base * std::pow(2.0, cents / 1200.0), sampleRate);
            if (o == 0) first = osc;
            else if (o == 1) second = osc;
            x += osc;
        }
        x /= static_cast<double>(nOsc);
        if (cfg.ringMod && nOsc >= 2) x = 0.55 * x + 0.45 * (first * second);
        if (cfg.sub) {
            v.ph[6] = modelWrapPhase(v.ph[6] + base * 0.5 / sampleRate);
            x += 0.45 * (v.ph[6] < 0.5 ? 1.0 : -1.0);
            x -= 0.45 * modelPolyBlep(v.ph[6], base * 0.5 / sampleRate);
        }
        if (cfg.noise) {
            x += 0.12 * (static_cast<double>(rng()) / static_cast<double>(std::mt19937::max()) * 2.0 - 1.0);
        }
    }

    const double lfo = std::sin(kTwoPiD * v.lfoPh);
    const auto& vxCal = voiceExtra[static_cast<std::size_t>(clampValue(0, kVoices - 1, vi))];
    const double voiceCal = 1.0 + vxCal.driftHz * 0.002;
    const double keytrackMul =
        std::pow(2.0, (v.currentNote - 60.0) / 12.0 * static_cast<double>(keytrackAmount));
    double cut = static_cast<double>(cfg.cutoff) * voiceCal * keytrackMul *
                 (1.0 + static_cast<double>(cfg.envAmount) * static_cast<double>(v.ampEnv) * 4.5) *
                 (1.0 + static_cast<double>(cfg.lfoDepth) * lfo * 0.12);
    cut = clampValue(40.0, sampleRate * 0.45, cut);

    float y;
    if (cfg.type == Type::Analog && cfg.filterPoles >= 4) {
        auto& ladder = voiceExtra[static_cast<std::size_t>(clampValue(0, kVoices - 1, vi))].ladder;
        const double resCal = clampValue(0.1, 12.0, static_cast<double>(cfg.resonance) * (1.0 + vxCal.driftHz * 0.01));
        ladder.setCoeffs(cut, resCal, sampleRate);
        y = static_cast<float>(ladder.process(x));
    } else {
        v.filter.setCutoffFrequency(static_cast<float>(cut));
        if (cfg.type == Type::Analog)
            v.filter.setResonance(clampValue(0.1f, 10.0f, static_cast<float>(cfg.resonance) * 4.0f));
        y = v.filter.processSample(0, static_cast<float>(x));
    }

    y = static_cast<float>(modelFastTanh(static_cast<double>(y) * 1.1));
    const double dcR = 1.0 - (2.0 * kPiD * 5.0 / sampleRate);
    const double dcIn = static_cast<double>(y);
    const double dcOut = dcIn - vx.dcX1 + clampValue(0.9, 0.9999, dcR) * vx.dcY1;
    vx.dcX1 = dcIn;
    vx.dcY1 = dcOut;
    return static_cast<float>(dcOut) * v.ampEnv * v.vel;
}

inline void ModelEngine::handleMidi(const MidiMessage& msg) {
    if (msg.isNoteOn()) {
        trigger(msg.getNoteNumber(), msg.getFloatVelocity());
    } else if (msg.isNoteOff()) {
        release(msg.getNoteNumber());
    } else if (msg.isAllNotesOff() || msg.isAllSoundOff()) {
        if (cfg.type == Type::Fm4) fm.allNotesOff();
        for (auto& v : voices) v.active = false;
    }
}

inline void ModelEngine::process(AudioBuffer& buffer, MidiBuffer& midi) {
    for (const auto& meta : midi) handleMidi(meta.getMessage());

    const int numSamples = buffer.getNumSamples();
    auto* outL = buffer.getWritePointer(0);
    auto* outR = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;
    const int bufSize = static_cast<int>(chorusBufL.size());

    for (int s = 0; s < numSamples; ++s) {
        float mixL = 0.0f, mixR = 0.0f;
        if (cfg.type == Type::Fm4) {
            float mix = fm.renderSample();
            mix = static_cast<float>(modelFastTanh(static_cast<double>(mix) * 1.2));
            mixL = mixR = mix;
        } else {
            for (int vi = 0; vi < kVoices; ++vi) {
                auto& v = voices[static_cast<std::size_t>(vi)];
                if (!v.active) continue;
                const float sOut = renderVoice(v);
                if (spreadAmount > 0.0005f) {
                    const float pan = (static_cast<float>(vi) / static_cast<float>(kVoices - 1) * 2.0f - 1.0f) * spreadAmount;
                    const float angle = (pan + 1.0f) * 0.25f * kPi;
                    mixL += sOut * std::cos(angle);
                    mixR += sOut * std::sin(angle);
                } else {
                    mixL += sOut;
                    mixR += sOut;
                }
            }
            mixL *= 0.24f;
            mixR *= 0.24f;
            mixL = static_cast<float>(modelFastTanh(static_cast<double>(mixL) * static_cast<double>(cfg.drive)));
            mixR = static_cast<float>(modelFastTanh(static_cast<double>(mixR) * static_cast<double>(cfg.drive)));
        }

        float l = mixL;
        float r = mixR;
        if (cfg.chorus && bufSize > 0) {
            auto compandIn = [](float x) { return static_cast<float>(modelFastTanh(static_cast<double>(x) * 1.6)); };
            auto expandOut = [](float x) { return static_cast<float>(modelFastTanh(static_cast<double>(x) * 1.2)); };
            const float inL = compandIn(mixL);
            const float inR = compandIn(mixR);
            chorusBufL[static_cast<std::size_t>(chorusPos)] = inL;
            chorusBufR[static_cast<std::size_t>(chorusPos)] = inR;

            auto tri = [](double ph) { return 2.0 / kPiD * std::asin(std::sin(kTwoPiD * ph)); };
            const int mode = cfg.chorusMode > 0 ? cfg.chorusMode : 3;
            const bool useI = (mode == 1 || mode == 3);
            const bool useII = (mode == 2 || mode == 3);
            const double lfoI = tri(chorusPh1);
            const double lfoII = tri(chorusPh2);

            auto tapBuf = [&](const std::vector<float>& buf, double dSamp) {
                const double pos = static_cast<double>(chorusPos) - dSamp;
                int i0 = static_cast<int>(std::floor(pos));
                const double frac = pos - i0;
                i0 = (i0 % bufSize + bufSize) % bufSize;
                const int i1 = (i0 + 1) % bufSize;
                return buf[static_cast<std::size_t>(i0)] * static_cast<float>(1.0 - frac) +
                       buf[static_cast<std::size_t>(i1)] * static_cast<float>(frac);
            };

            const float lpCoef = 0.18f;
            float wetL = 0.0f, wetR = 0.0f;
            if (useI) {
                const double dL = (0.012 + 0.0035 * lfoI) * sampleRate;
                const double dR = (0.012 - 0.0035 * lfoI) * sampleRate;
                wetL += tapBuf(chorusBufL, dL);
                wetR += tapBuf(chorusBufR, dR);
            }
            if (useII) {
                const double dL = (0.017 + 0.0040 * lfoII) * sampleRate;
                const double dR = (0.017 - 0.0040 * lfoII) * sampleRate;
                wetL += tapBuf(chorusBufL, dL);
                wetR += tapBuf(chorusBufR, dR);
            }
            const float norm = (useI && useII) ? 0.5f : 1.0f;
            wetL = expandOut(wetL * norm);
            wetR = expandOut(wetR * norm);
            chorusLpL += lpCoef * (wetL - chorusLpL);
            chorusLpR += lpCoef * (wetR - chorusLpR);

            l = mixL * 0.72f + chorusLpL * 0.55f;
            r = mixR * 0.72f + chorusLpR * 0.55f;
            chorusPh1 += 0.513 / sampleRate;
            if (chorusPh1 >= 1.0) chorusPh1 -= 1.0;
            chorusPh2 += 0.863 / sampleRate;
            if (chorusPh2 >= 1.0) chorusPh2 -= 1.0;
            chorusPos = (chorusPos + 1) % bufSize;
        }
        outL[s] += l;
        if (outR) outR[s] += r;
    }
}

inline bool ModelEngine::loadFmVced(const File& file) {
    std::vector<std::uint8_t> bytes;
    if (!file.existsAsFile() || !file.loadFileAsData(bytes) || bytes.size() < 93) return false;
    if (!fm.loadVced(bytes.data(), bytes.size())) return false;
    status = String(cfg.name) + ": clean-room FM + VCED voice (" + file.getFileName() + ")";
    return true;
}

inline bool ModelEngine::loadWavetableRom(const File& file) {
    std::vector<std::uint8_t> bytes;
    if (!file.existsAsFile() || !file.loadFileAsData(bytes) || bytes.size() < 64) return false;

    const auto* src = reinterpret_cast<const std::int8_t*>(bytes.data());
    const std::size_t n = bytes.size();

    int waveLen = 128;
    int wavesPerTable = 64;
    int tableCount = 1;
    if (n == 30u * 64u * 128u) {
        waveLen = 128;
        wavesPerTable = 64;
        tableCount = 30;
    } else if (n % (64u * 64u * 256u) == 0) {
        waveLen = 256;
        wavesPerTable = 64;
        tableCount = static_cast<int>(n / (64u * 64u * 256u));
    } else if (n % (64u * 64u) == 0) {
        waveLen = 64;
        wavesPerTable = 64;
        tableCount = static_cast<int>(n / (64u * 64u));
    } else if (n % (64u * 128u) == 0) {
        waveLen = 128;
        wavesPerTable = 64;
        tableCount = static_cast<int>(n / (64u * 128u));
    } else if (n % (64u * 256u) == 0) {
        waveLen = 256;
        wavesPerTable = 64;
        tableCount = static_cast<int>(n / (64u * 256u));
    } else if (n % (256u * 64u) == 0) {
        waveLen = 64;
        wavesPerTable = 256;
        tableCount = static_cast<int>(n / (256u * 64u));
    } else if (n % (256u * 128u) == 0) {
        waveLen = 128;
        wavesPerTable = 256;
        tableCount = static_cast<int>(n / (256u * 128u));
    } else if (n % (256u * 256u) == 0) {
        waveLen = 256;
        wavesPerTable = 256;
        tableCount = static_cast<int>(n / (256u * 256u));
    } else {
        if (n % 256u == 0) waveLen = 256;
        else waveLen = (n % 128u == 0) ? 128 : 64;
        wavesPerTable = std::max(1, static_cast<int>(n / static_cast<std::size_t>(waveLen)));
        tableCount = 1;
    }

    const int totalWaves = std::max(1, tableCount * wavesPerTable);
    auto sampleAt = [&](int wave, int pos) -> float {
        const int wi = clampValue(0, totalWaves - 1, wave);
        const int pi = ((pos % waveLen) + waveLen) % waveLen;
        const std::size_t idx = static_cast<std::size_t>(wi) * static_cast<std::size_t>(waveLen) +
                                static_cast<std::size_t>(pi);
        if (idx >= n) return 0.0f;
        return static_cast<float>(src[idx]) / 128.0f;
    };

    tables.assign(static_cast<std::size_t>(kFrames * kTable), 0.0f);
    for (int f = 0; f < kFrames; ++f) {
        const double wavePos = static_cast<double>(f) * static_cast<double>(totalWaves - 1) /
                               static_cast<double>(std::max(1, kFrames - 1));
        const int w0 = clampValue(0, totalWaves - 1, static_cast<int>(std::floor(wavePos)));
        const int w1 = clampValue(0, totalWaves - 1, w0 + 1);
        const double wf = wavePos - std::floor(wavePos);
        for (int i = 0; i < kTable; ++i) {
            const double srcPos = static_cast<double>(i) * static_cast<double>(waveLen) /
                                  static_cast<double>(kTable);
            const int s0 = static_cast<int>(std::floor(srcPos)) % waveLen;
            const int s1 = (s0 + 1) % waveLen;
            const float sf = static_cast<float>(srcPos - std::floor(srcPos));
            auto readWave = [&](int w) {
                const float a = sampleAt(w, s0);
                const float b = sampleAt(w, s1);
                return a + (b - a) * sf;
            };
            const float v0 = readWave(w0);
            const float v1 = readWave(w1);
            tables[static_cast<std::size_t>(f * kTable + i)] = v0 + (v1 - v0) * static_cast<float>(wf);
        }
        float peak = 0.0f;
        for (int i = 0; i < kTable; ++i)
            peak = std::max(peak, std::abs(tables[static_cast<std::size_t>(f * kTable + i)]));
        if (peak > 1e-6f) {
            const float norm = 0.9f / peak;
            for (int i = 0; i < kTable; ++i)
                tables[static_cast<std::size_t>(f * kTable + i)] *= norm;
        }
    }

    wtRomLoaded = true;
    const bool cleanroom = file.getFileName().containsIgnoreCase("cleanroom");
    String geom = tableCount > 1 ? String(tableCount) + " tables x " + String(wavesPerTable) +
                                      " waves x " + String(waveLen)
                                : String(wavesPerTable) + " waves x " + String(waveLen);
    status = String(cfg.name) + ": loaded " +
             (cleanroom ? "clean-room wavetable " : "wavetable ROM ") + file.getFileName() + " (" +
             geom + ")" + (cleanroom ? " [not literal MW1 ROM]" : "");
    return true;
}

inline bool ModelEngine::loadPatchData(const void* data, int size) {
    if (cfg.type != Type::Fm4 || data == nullptr || size <= 0) return false;
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    if (fm.loadSysex(bytes, static_cast<std::size_t>(size)) ||
        fm.loadVced(bytes, static_cast<std::size_t>(size)) ||
        fm.loadVmemVoice(bytes, static_cast<std::size_t>(size))) {
        status = String(cfg.name) + ": loaded FM patch/sysex";
        return true;
    }
    return false;
}

inline void ModelEngine::getState(MemoryBlock& dest) const {
    MemoryOutputStream out(dest, false);
    out.writeInt(3); // version
    out.writeInt(static_cast<int>(kind));
    out.writeInt(static_cast<int>(cfg.type));
    out.writeInt(cfg.oscs);
    out.writeFloat(cfg.detuneCents);
    out.writeBool(cfg.pulse);
    out.writeBool(cfg.sub);
    out.writeBool(cfg.noise);
    out.writeBool(cfg.chorus);
    out.writeInt(cfg.filterMode);
    out.writeFloat(cfg.cutoff);
    out.writeFloat(cfg.resonance);
    out.writeFloat(cfg.envAmount);
    out.writeFloat(cfg.attack);
    out.writeFloat(cfg.decay);
    out.writeFloat(cfg.sustain);
    out.writeFloat(cfg.release);
    out.writeFloat(cfg.lfoRate);
    out.writeFloat(cfg.lfoDepth);
    out.writeFloat(cfg.drive);
    out.writeFloat(cfg.pdAmount);
    out.writeFloat(cfg.superSaw);
    out.writeFloat(cfg.fmIndex);
    out.writeInt(cfg.fmAlgo);
    out.writeInt(cfg.chorusMode);
    out.writeFloat(wavePosNorm);
    out.writeInt(cfg.filterPoles);
    out.writeFloat(cfg.pw);
    out.writeBool(cfg.ringMod);

    MemoryBlock fmState;
    fm.getPatchState(fmState);
    out.writeInt(static_cast<int>(fmState.getSize()));
    if (fmState.getSize() > 0) out.write(fmState.getData(), fmState.getSize());
}

inline void ModelEngine::setState(const void* data, int size) {
    if (data == nullptr || size < 16) return;
    if (static_cast<const char*>(data)[0] == '{') {
        setStateFromJson(String::fromUTF8(static_cast<const char*>(data), size));
        return;
    }
    MemoryInputStream in(data, static_cast<std::size_t>(size), false);
    const int ver = in.readInt();
    if (ver < 1) return;
    const int savedKind = in.readInt();
    (void)savedKind;
    cfg.type = static_cast<Type>(in.readInt());
    cfg.oscs = in.readInt();
    cfg.detuneCents = in.readFloat();
    cfg.pulse = in.readBool();
    cfg.sub = in.readBool();
    cfg.noise = in.readBool();
    cfg.chorus = in.readBool();
    cfg.filterMode = in.readInt();
    cfg.cutoff = in.readFloat();
    cfg.resonance = in.readFloat();
    cfg.envAmount = in.readFloat();
    cfg.attack = in.readFloat();
    cfg.decay = in.readFloat();
    cfg.sustain = in.readFloat();
    cfg.release = in.readFloat();
    cfg.lfoRate = in.readFloat();
    cfg.lfoDepth = in.readFloat();
    cfg.drive = in.readFloat();
    cfg.pdAmount = in.readFloat();
    cfg.superSaw = in.readFloat();
    cfg.fmIndex = in.readFloat();
    cfg.fmAlgo = in.readInt();
    cfg.chorusMode = in.readInt();
    wavePosNorm = clampValue(0.0f, 1.0f, in.readFloat());
    if (ver >= 3 && in.getNumBytesRemaining() >= 9) {
        const int fp = in.readInt();
        cfg.filterPoles = (fp == 4) ? 4 : 2;
        cfg.pw = clampValue(0.05f, 0.95f, in.readFloat());
        cfg.ringMod = in.readBool();
    }

    cfg.oscs = clampValue(1, 8, cfg.oscs);
    cfg.filterMode = clampValue(0, 4, cfg.filterMode);
    cfg.cutoff = clampValue(20.0f, 20000.0f, cfg.cutoff);
    cfg.resonance = clampValue(0.1f, 12.0f, cfg.resonance);
    cfg.envAmount = clampValue(0.0f, 1.0f, cfg.envAmount);
    cfg.attack = clampValue(0.001f, 5.0f, cfg.attack);
    cfg.decay = clampValue(0.01f, 8.0f, cfg.decay);
    cfg.sustain = clampValue(0.0f, 1.0f, cfg.sustain);
    cfg.release = clampValue(0.01f, 10.0f, cfg.release);
    cfg.lfoRate = clampValue(0.01f, 20.0f, cfg.lfoRate);
    cfg.lfoDepth = clampValue(0.0f, 1.0f, cfg.lfoDepth);
    cfg.drive = clampValue(0.1f, 10.0f, cfg.drive);
    cfg.pdAmount = clampValue(0.0f, 1.0f, cfg.pdAmount);
    cfg.superSaw = clampValue(0.0f, 1.0f, cfg.superSaw);
    cfg.fmIndex = clampValue(0.0f, 20.0f, cfg.fmIndex);
    cfg.fmAlgo = clampValue(0, 7, cfg.fmAlgo);
    cfg.chorusMode = clampValue(0, 3, cfg.chorusMode);
    cfg.filterPoles = (cfg.filterPoles == 4) ? 4 : 2;
    cfg.pw = clampValue(0.05f, 0.95f, cfg.pw);
    baseCfg = cfg;

    if (in.getNumBytesRemaining() >= 4) {
        const int fmSize = in.readInt();
        if (fmSize > 0 && in.getNumBytesRemaining() >= static_cast<std::size_t>(fmSize)) {
            std::vector<std::uint8_t> fmBytes(static_cast<std::size_t>(fmSize));
            in.read(fmBytes.data(), static_cast<std::size_t>(fmSize));
            fm.setPatchState(fmBytes.data(), fmSize);
        }
    }
}

// ------------------------------------------------------------ JSON state ----
namespace modeldetail {

struct Pick {
    bool found = false;
    const JsonValue* value = nullptr;
};

inline Pick pickValue(const JsonValue& obj, std::initializer_list<const char*> keys) {
    for (const char* key : keys) {
        if (!obj.has(key)) continue;
        const JsonValue& v = obj.get(key);
        if (!v.isNull()) return Pick{true, &v};
    }
    return {};
}

inline bool numeric(const Pick& p, float& out) {
    if (!p.found || p.value == nullptr) return false;
    const JsonValue& var = *p.value;
    if (var.isNumber() || var.isBool()) {
        out = var.toFloat();
        return std::isfinite(out);
    }
    if (var.isString()) {
        const String s = String(var.toString()).trim();
        if (s.isEmpty()) return false;
        if (s.equalsIgnoreCase("on") || s.equalsIgnoreCase("true")) {
            out = 1.0f;
            return true;
        }
        if (s.equalsIgnoreCase("off") || s.equalsIgnoreCase("false")) {
            out = 0.0f;
            return true;
        }
        if (s.containsOnly("0123456789.-+eE")) {
            out = s.getFloatValue();
            return std::isfinite(out);
        }
    }
    return false;
}

inline bool flag(const Pick& p, bool& out) {
    if (!p.found || p.value == nullptr) return false;
    const JsonValue& var = *p.value;
    if (var.isBool()) {
        out = var.toBool();
        return true;
    }
    float n = 0.0f;
    if (numeric(p, n)) {
        out = n > 0.05f;
        return true;
    }
    if (var.isString()) {
        const String s(var.toString());
        out = s.equalsIgnoreCase("on") || s.equalsIgnoreCase("true") ||
              s.equalsIgnoreCase("yes");
        return true;
    }
    return false;
}

inline float norm01(float v) {
    if (v <= 1.0f) return clampValue(0.0f, 1.0f, v);
    if (v <= 100.0f) return clampValue(0.0f, 1.0f, v / 100.0f);
    return clampValue(0.0f, 1.0f, v / 127.0f);
}

inline float toHz(float v) {
    if (v <= 1.0f && v >= 0.0f) return clampValue(20.0f, 20000.0f, 20.0f * std::pow(1000.0f, v));
    return clampValue(20.0f, 20000.0f, v);
}

inline float toResonance(float v) {
    return clampValue(0.1f, 12.0f, v <= 12.0f ? v : v * 12.0f / 32.0f);
}

inline float toSeconds(float v) {
    return clampValue(0.001f, 10.0f, v < 2.0f ? v : v / 1000.0f);
}

inline float toLfoRate(float v) {
    return clampValue(0.01f, 20.0f, v > 12.0f ? v / 10.0f : v);
}

inline float toLfoDepth(float v) {
    if (v <= 1.0f) return clampValue(0.0f, 1.0f, v);
    if (v <= 100.0f) return clampValue(0.0f, 1.0f, v / 100.0f);
    return clampValue(0.0f, 1.0f, v / 2000.0f);
}

inline int toFilterMode(const Pick& p, int fallback) {
    if (!p.found || p.value == nullptr) return fallback;
    const JsonValue& var = *p.value;
    if (var.isString()) {
        const String s(var.toString());
        if (s.startsWithIgnoreCase("bp") || s.containsIgnoreCase("band")) return 1;
        if (s.startsWithIgnoreCase("hp") || s.containsIgnoreCase("high")) return 2;
        return 0;
    }
    float n = 0.0f;
    if (numeric(p, n)) return clampValue(0, 2, static_cast<int>(std::lround(n)));
    return fallback;
}

} // namespace modeldetail

inline bool ModelEngine::setStateFromJson(const String& json) {
    using namespace modeldetail;
    const JsonValue parsed = JsonValue::parse(json.str());
    if (!parsed.isObject()) return false;

    Config next = factoryCfg;
    bool changed = false;
    float f = 0.0f;
    bool b = false;

    if (numeric(pickValue(parsed, {"cutoff", "filterCutoff", "vcfCutoff", "cutoffHz", "brightness"}), f)) {
        next.cutoff = toHz(f);
        changed = true;
    }
    if (numeric(pickValue(parsed, {"resonance", "filterResonance", "vcfResonance", "reso"}), f)) {
        next.resonance = toResonance(f);
        changed = true;
    }
    if (numeric(pickValue(parsed, {"envAmount", "filterEnv", "envToFilter", "envToVcf", "envAmt", "egF"}), f)) {
        next.envAmount = norm01(f);
        changed = true;
    }
    if (numeric(pickValue(parsed, {"attack", "ampAttack", "filterAttack", "egA"}), f)) {
        next.attack = toSeconds(f);
        changed = true;
    }
    if (numeric(pickValue(parsed, {"decay"}), f)) {
        next.decay = toSeconds(f);
        changed = true;
    }
    if (numeric(pickValue(parsed, {"sustain"}), f)) {
        next.sustain = norm01(f);
        changed = true;
    }
    if (numeric(pickValue(parsed, {"release"}), f)) {
        next.release = toSeconds(f);
        changed = true;
    }
    if (numeric(pickValue(parsed, {"lfoRate", "filterLfoRate", "rate"}), f)) {
        next.lfoRate = toLfoRate(f);
        changed = true;
    }
    if (numeric(pickValue(parsed, {"lfoDepth", "filterLfoDepth", "lfoAmount", "lfo", "lfoDco"}), f)) {
        next.lfoDepth = toLfoDepth(f);
        changed = true;
    }
    if (numeric(pickValue(parsed, {"detune", "detuneCents", "spread"}), f)) {
        next.detuneCents = clampValue(0.0f, 100.0f, f);
        changed = true;
    }
    if (numeric(pickValue(parsed, {"oscs", "oscCount", "osc"}), f)) {
        next.oscs = clampValue(1, 7, static_cast<int>(std::lround(f)));
        changed = true;
    }
    if (numeric(pickValue(parsed, {"vco2", "osc2Level"}), f)) {
        if (f <= 0.0f) next.oscs = std::min(next.oscs, 1);
        changed = true;
    }
    if (numeric(pickValue(parsed, {"vco3", "osc3Level"}), f)) {
        next.oscs = f > 0.0f ? std::max(next.oscs, 3) : std::min(next.oscs, 2);
        changed = true;
    }
    if (flag(pickValue(parsed, {"pulse", "pulseOn"}), b)) {
        next.pulse = b;
        changed = true;
    }
    if (numeric(pickValue(parsed, {"dcoPulse", "pulseLevel"}), f)) {
        next.pulse = f > 0.0f;
        changed = true;
    }
    if (flag(pickValue(parsed, {"sub", "subOn"}), b)) {
        next.sub = b;
        changed = true;
    }
    if (numeric(pickValue(parsed, {"subLevel"}), f)) {
        next.sub = f > 0.0f;
        changed = true;
    }
    if (flag(pickValue(parsed, {"noise", "noiseOn"}), b)) {
        next.noise = b;
        changed = true;
    }
    if (numeric(pickValue(parsed, {"noiseLevel"}), f)) {
        next.noise = f > 0.0f;
        changed = true;
    }
    if (flag(pickValue(parsed, {"chorus", "chorusOn"}), b)) {
        next.chorus = b;
        changed = true;
    }
    if (numeric(pickValue(parsed, {"ensemble"}), f)) {
        next.chorus = f > 0.0f;
        changed = true;
    }
    if (numeric(pickValue(parsed, {"chorusMode"}), f)) {
        next.chorusMode = clampValue(0, 3, static_cast<int>(std::lround(f)));
        changed = true;
    }
    {
        const auto fmMode = pickValue(parsed, {"filterMode", "filterType"});
        if (fmMode.found) {
            next.filterMode = toFilterMode(fmMode, next.filterMode);
            changed = true;
        }
    }
    if (numeric(pickValue(parsed, {"drive", "overdrive"}), f)) {
        next.drive = clampValue(0.1f, 10.0f, f);
        changed = true;
    }
    if (numeric(pickValue(parsed, {"pdAmount", "pdDepth", "pd"}), f)) {
        next.pdAmount = norm01(f);
        changed = true;
    }
    if (numeric(pickValue(parsed, {"superSaw", "sawStack", "supersaw"}), f)) {
        next.superSaw = norm01(f);
        changed = true;
    }
    if (numeric(pickValue(parsed, {"fmIndex", "modIndex", "fmAmount"}), f)) {
        next.fmIndex = clampValue(0.0f, 20.0f, f);
        changed = true;
    }
    if (numeric(pickValue(parsed, {"fmAlgo", "algo", "algorithm"}), f)) {
        next.fmAlgo = clampValue(0, 7, static_cast<int>(std::lround(f)));
        changed = true;
    }
    if (numeric(pickValue(parsed, {"pw", "pulseWidth", "pwm"}), f)) {
        next.pw = clampValue(0.05f, 0.95f, norm01(f));
        changed = true;
    }
    if (flag(pickValue(parsed, {"ringMod", "xmod", "crossMod", "cross", "ring"}), b)) {
        next.ringMod = b;
        changed = true;
    }
    if (numeric(pickValue(parsed, {"poles"}), f)) {
        next.filterPoles = static_cast<int>(std::lround(f)) >= 2 ? 2 : 4;
        changed = true;
    }
    if (numeric(pickValue(parsed, {"slope"}), f)) {
        next.filterPoles = f <= 12.0f ? 2 : 4;
        changed = true;
    }
    if (!changed) return false;

    baseCfg = next;
    cfg = next;

    if (numeric(pickValue(parsed, {"wavePos", "wavePosition", "wave", "position"}), f))
        wavePosNorm = norm01(f);

    status = String(cfg.name) + ": per-engine voice state from UI";
    return true;
}

inline String ModelEngine::getVoiceJson() const {
    JsonValue o = JsonValue::makeObject();
    o.set("kind", JsonValue(String(cfg.name)));
    o.set("cutoff", JsonValue(cfg.cutoff));
    o.set("resonance", JsonValue(cfg.resonance));
    o.set("envAmount", JsonValue(cfg.envAmount));
    o.set("attack", JsonValue(cfg.attack));
    o.set("decay", JsonValue(cfg.decay));
    o.set("sustain", JsonValue(cfg.sustain));
    o.set("release", JsonValue(cfg.release));
    o.set("lfoRate", JsonValue(cfg.lfoRate));
    o.set("lfoDepth", JsonValue(cfg.lfoDepth));
    o.set("detune", JsonValue(cfg.detuneCents));
    o.set("oscs", JsonValue(cfg.oscs));
    o.set("pulse", JsonValue(cfg.pulse));
    o.set("sub", JsonValue(cfg.sub));
    o.set("noise", JsonValue(cfg.noise));
    o.set("chorus", JsonValue(cfg.chorus));
    o.set("chorusMode", JsonValue(cfg.chorusMode));
    o.set("filterMode", JsonValue(cfg.filterMode));
    o.set("drive", JsonValue(cfg.drive));
    o.set("pdAmount", JsonValue(cfg.pdAmount));
    o.set("superSaw", JsonValue(cfg.superSaw));
    o.set("fmIndex", JsonValue(cfg.fmIndex));
    o.set("fmAlgo", JsonValue(cfg.fmAlgo));
    o.set("pw", JsonValue(cfg.pw));
    o.set("ringMod", JsonValue(cfg.ringMod));
    o.set("poles", JsonValue(cfg.filterPoles));
    o.set("wavePos", JsonValue(wavePosNorm));
    return String(o.serialize());
}

inline void ModelEngine::applyJsonStateNow(const String& json) {
    setStateFromJson(json);
}

inline void ModelEngine::applyLegacyGlobalMacros() {
    Config legacy = factoryCfg;
    legacy.filterPoles = 4;
    legacy.pw = 0.45f;
    legacy.ringMod = false;
    legacy.cutoff = kMacroCutoff;
    legacy.resonance = kMacroResonance;
    legacy.envAmount = kMacroEnvAmount;
    legacy.attack = kMacroAttack;
    legacy.decay = kMacroDecay;
    legacy.sustain = kMacroSustain;
    legacy.release = kMacroRelease;
    legacy.lfoRate = kMacroLfoRate;
    legacy.lfoDepth = kMacroLfoDepth;
    baseCfg = legacy;
    cfg = legacy;
    status = String(cfg.name) + ": legacy (macro-overwritten) voice";
}

} // namespace ss
