#pragma once
// Clean-room 4-op FM voice core, designed from public OPM/OPP behavior:
// - 4 operators, 8 algorithms, feedback on op4 slot (algorithm-dependent)
// - Per-op envelope: AR/D1R/D2R/RR/SL/TL (OPM-style semantics)
// - MUL/DET/coarse frequency ratio, simple LFO PM/AM
// Not copied from Nuked-OPM/ymfm; not cycle-accurate YM2164 silicon.
// Ported to OPK unchanged apart from the memory-block types.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "../Support.h"
#include "FmRateTable.h"

namespace ss {

class CleanRoomFmEngine {
  public:
    struct OpParams {
        int ar = 31;      // 0-31
        int d1r = 16;     // 0-31
        int d2r = 0;      // 0-31
        int rr = 7;       // 0-15
        int d1l = 0;      // 0-15 (0 loud .. 15 quiet)
        int ls = 0;       // 0-99 level scaling depth
        int rs = 0;       // 0-3 rate scaling
        int ebs = 0;      // 0-7 EG bias sensitivity (simplified)
        int amsEn = 0;    // 0/1
        int kvs = 0;      // 0-7 key velocity sensitivity
        int tl = 0;       // 0-99 output level (0 loud .. 99 quiet)
        int freq = 1;     // 0-63 coarse frequency ratio
        int det = 3;      // 0-6, center 3
        int fix = 0;      // 0/1 fixed frequency
        int fixRange = 0; // 0-7
        int fine = 0;     // 0-15
        int wave = 0;     // 0-7 waveform
        int egShift = 0;  // 0-3
    };

    struct Patch {
        int algorithm = 5;  // 0-7
        int feedback = 0;   // 0-7
        int lfoSpeed = 35;  // 0-99
        int lfoDelay = 0;   // 0-99
        int lfoPMD = 0;     // 0-99
        int lfoAMD = 0;     // 0-99
        int lfoSync = 0;    // 0/1
        int lfoWave = 0;    // 0-3
        int pms = 0;        // 0-7
        int ams = 0;        // 0-3
        int transpose = 24; // 0-48, center 24
        int pbr = 2;        // pitch bend range semitones
        int portaMode = 0;  // 0 off, 1 on
        int portaTime = 0;  // 0-99
        std::array<int, 3> pegRate{{99, 99, 99}};      // 0-99
        std::array<int, 4> pegLevel{{50, 50, 50, 50}}; // 0-99, center 50
        std::array<OpParams, 4> op{};                  // 0..3 = OP1..OP4
        char name[11]{};                              // 10 chars + null
    };

    struct Voice {
        bool active = false;
        int note = 60;
        float velocity = 0.0f;
        std::array<double, 4> phase{};
        std::array<double, 4> env{};      // 0..1 linear amplitude
        std::array<int, 4> envStage{};    // 0 atk,1 d1,2 d2,3 sus,4 rel,5 off
        double feedback = 0.0;
        double lfoPhase = 0.0;
        double currentNote = 60.0; // for portamento
        int pegStage = 0;         // 0..3
        double pegEnv = 0.0;      // -1..1 pitch offset in octaves scaled
        std::uint32_t noise = 0x9e3779b9u; // deterministic S&H LFO state
    };

    void prepare(double sampleRate);
    void reset();
    void setPatch(const Patch& p) { patch = p; }
    const Patch& getPatch() const { return patch; }
    void getPatchState(MemoryBlock& dest) const;
    void setPatchState(const void* data, int size);
    // Import TX81Z/DX11 VCED (93/94 bytes) and ACED (additional params).
    bool loadVced(const std::uint8_t* data, std::size_t size);
    bool loadAced(const std::uint8_t* data, std::size_t size);
    // Import TX81Z VMEM packed voice (128 bytes) or sysex bulk.
    bool loadVmemVoice(const std::uint8_t* data, std::size_t size);
    bool loadSysex(const std::uint8_t* data, std::size_t size);

    void noteOn(int note, float velocity);
    void noteOff(int note);
    void allNotesOff();
    float renderSample();

    static Patch dx11DefaultPatch();

  private:
    double sr = 44100.0;
    Patch patch = dx11DefaultPatch();
    std::array<Voice, 8> voices{};

    static double opFreqMul(int mul);
    double opFrequency(const OpParams& op, double baseHz, int note) const;
    double rateToInc(int rate, int stage, int note, int rs) const;
    double tlToAmp(int tl) const;
    double d1lToLevel(int d1l) const;
    double velocityScale(const OpParams& op, float velocity) const;
    float renderVoice(Voice& v);
    void advanceOpEnv(Voice& v, int opIndex);
    void advancePitchEg(Voice& v);
    double pitchEgSemitones(const Voice& v) const;
    double lfoValue(Voice& v) const;
    static double waveShape(double phase, int wave);
};

inline void CleanRoomFmEngine::prepare(double sampleRate) {
    sr = std::max(8000.0, sampleRate);
    reset();
}

inline void CleanRoomFmEngine::reset() {
    for (auto& v : voices) v = {};
}

inline CleanRoomFmEngine::Patch CleanRoomFmEngine::dx11DefaultPatch() {
    Patch p;
    p.algorithm = 5; // carriers 1-3, modulator 4
    p.feedback = 3;
    p.lfoSpeed = 35;
    p.lfoDelay = 0;
    p.lfoPMD = 8;
    p.lfoAMD = 0;
    p.lfoSync = 0;
    p.lfoWave = 0; // triangle
    p.pms = 2;
    p.ams = 0;
    p.transpose = 24;
    // OP1 carrier
    p.op[0] = {31, 14, 4, 7, 2, 0, 1, 0, 0, 2, 18, 1, 3, 0, 0, 0, 0, 0};
    // OP2 carrier
    p.op[1] = {28, 12, 5, 7, 3, 0, 1, 0, 0, 2, 24, 2, 3, 0, 0, 0, 0, 0};
    // OP3 carrier
    p.op[2] = {26, 10, 4, 6, 4, 0, 1, 0, 0, 2, 28, 1, 3, 0, 0, 0, 0, 0};
    // OP4 modulator/feedback
    p.op[3] = {31, 18, 8, 8, 1, 0, 1, 0, 0, 2, 12, 1, 3, 0, 0, 0, 0, 0};
    return p;
}

inline bool CleanRoomFmEngine::loadVced(const std::uint8_t* data, std::size_t size) {
    // TX81Z/DX11 VCED: 93 bytes. Operator order: OP4, OP2, OP3, OP1 (13 bytes each).
    if (!data || size < 93) return false;
    Patch p = dx11DefaultPatch();
    const int opMap[4] = {3, 1, 2, 0}; // VCED slot -> OP index (0=OP1..3=OP4)
    for (int slot = 0; slot < 4; ++slot) {
        const std::uint8_t* o = data + slot * 13;
        auto& d = p.op[static_cast<std::size_t>(opMap[slot])];
        d.ar = clampValue<int>(o[0], 0, 31);
        d.d1r = clampValue<int>(o[1], 0, 31);
        d.d2r = clampValue<int>(o[2], 0, 31);
        d.rr = clampValue<int>(o[3], 0, 15);
        d.d1l = clampValue<int>(o[4], 0, 15);
        d.ls = clampValue<int>(o[5], 0, 99);
        d.rs = clampValue<int>(o[6], 0, 3);
        d.ebs = clampValue<int>(o[7], 0, 7);
        d.amsEn = clampValue<int>(o[8], 0, 1);
        d.kvs = clampValue<int>(o[9], 0, 7);
        d.tl = clampValue<int>(o[10], 0, 99);
        d.freq = clampValue<int>(o[11], 0, 63);
        d.det = clampValue<int>(o[12], 0, 6);
    }
    p.algorithm = clampValue<int>(data[52], 0, 7);
    p.feedback = clampValue<int>(data[53], 0, 7);
    p.lfoSpeed = clampValue<int>(data[54], 0, 99);
    p.lfoDelay = clampValue<int>(data[55], 0, 99);
    p.lfoPMD = clampValue<int>(data[56], 0, 99);
    p.lfoAMD = clampValue<int>(data[57], 0, 99);
    p.lfoSync = clampValue<int>(data[58], 0, 1);
    p.lfoWave = clampValue<int>(data[59], 0, 3);
    p.pms = clampValue<int>(data[60], 0, 7);
    p.ams = clampValue<int>(data[61], 0, 3);
    p.transpose = clampValue<int>(data[62], 0, 48);
    if (size > 64) p.pbr = clampValue<int>(data[64], 0, 12);
    if (size > 66) {
        p.portaMode = clampValue<int>(data[65], 0, 1);
        p.portaTime = clampValue<int>(data[66], 0, 99);
    }
    for (int i = 0; i < 10 && (77 + i) < static_cast<int>(size); ++i) {
        const char c = static_cast<char>(data[77 + i]);
        p.name[i] = (c >= 32 && c < 127) ? c : ' ';
    }
    p.name[10] = 0;
    patch = p;
    return true;
}

inline bool CleanRoomFmEngine::loadAced(const std::uint8_t* data, std::size_t size) {
    // TX81Z ACED: 23 bytes. Per-op: FIX, FIX_RANGE, FINE, WAVE, EG_SHIFT (5 bytes each), OP4,OP2,OP3,OP1.
    if (!data || size < 23) return false;
    const int opMap[4] = {3, 1, 2, 0};
    for (int slot = 0; slot < 4; ++slot) {
        const std::uint8_t* o = data + slot * 5;
        auto& d = patch.op[static_cast<std::size_t>(opMap[slot])];
        d.fix = clampValue<int>(o[0], 0, 1);
        d.fixRange = clampValue<int>(o[1], 0, 7);
        d.fine = clampValue<int>(o[2], 0, 15);
        d.wave = clampValue<int>(o[3], 0, 7);
        d.egShift = clampValue<int>(o[4], 0, 3);
    }
    // bytes 20-22: reverb rate, FC pitch, FC amp - ignored for now
    return true;
}

inline bool CleanRoomFmEngine::loadVmemVoice(const std::uint8_t* data, std::size_t size) {
    if (!data || size < 93) return false;
    if (size >= 93 && size < 128) return loadVced(data, size);
    // TX81Z VMEM packed voice is 128 bytes; full unpack is format-specific.
    // Pragmatic fallback: try VCED-compatible read from first 93 bytes.
    if (loadVced(data, 93)) return true;
    return false;
}

inline bool CleanRoomFmEngine::loadSysex(const std::uint8_t* data, std::size_t size) {
    if (!data || size < 8) return false;
    // Scan for VCED/VMEM bulk dumps or single voice messages.
    for (std::size_t i = 0; i + 8 < size; ++i) {
        if (data[i] != 0xF0 || data[i + 1] != 0x43) continue;
        // Find end of sysex
        std::size_t end = i;
        while (end < size && data[end] != 0xF7) ++end;
        if (end >= size) break;
        const std::uint8_t* msg = data + i;
        const std::size_t mlen = end - i + 1;
        // TX81Z/DX11 VCED: F0 43 0n 03 00 5D <93 bytes> chk F7 (common)
        if (mlen >= 101 && msg[3] == 0x03 && msg[4] == 0x00 && msg[5] == 0x5D) {
            if (loadVced(msg + 6, 93)) return true;
        }
        // TX81Z ACED: F0 43 0n 03 00 5B <23 bytes> chk F7 (or similar)
        if (mlen >= 31 && msg[3] == 0x03 && msg[4] == 0x00 && msg[5] == 0x5B) {
            if (loadAced(msg + 6, 23)) return true;
        }
        // TX81Z VMEM bulk: F0 43 0n 04 20 00 <4096 bytes> chk F7
        if (mlen >= 4104 && (msg[3] & 0x7F) == 0x04) {
            if (loadVmemVoice(msg + 6, 128)) return true;
        }
        // Generic: if payload looks like VCED
        if (mlen >= 93) {
            const std::uint8_t* payload = msg + 6;
            const std::size_t plen = mlen - 7;
            if (plen == 23) {
                if (loadAced(payload, plen)) return true;
            }
            if (plen >= 93 && loadVced(payload, plen)) return true;
        }
        i = end;
    }
    // Raw VCED/VMEM fallback
    if (size == 93 || size == 94) return loadVced(data, 93);
    if (size == 128) return loadVmemVoice(data, 128);
    return false;
}

inline double CleanRoomFmEngine::opFreqMul(int mul) {
    if (mul <= 0) return 0.5;
    return static_cast<double>(mul);
}

inline double CleanRoomFmEngine::opFrequency(const OpParams& op, double baseHz, int note) const {
    (void)note;
    if (op.fix) {
        // Fixed frequency: coarse range + fine. TX81Z ranges approx 1Hz..9772Hz steps.
        static constexpr double baseFixed[8] = {1.0, 10.0, 100.0, 1000.0,
                                               1.0, 10.0, 100.0, 1000.0};
        const double f = baseFixed[static_cast<std::size_t>(clampValue<int>(op.fixRange, 0, 7))] *
                         static_cast<double>(1 + clampValue<int>(op.fine, 0, 15));
        return std::max(0.1, f);
    }
    const double ratio = opFreqMul(clampValue<int>(op.freq, 0, 63));
    const double detCents = static_cast<double>(clampValue<int>(op.det, 0, 6) - 3) * 2.0;
    const double fineCents = static_cast<double>(clampValue<int>(op.fine, 0, 15)) * 0.5;
    return baseHz * ratio * std::pow(2.0, (detCents + fineCents) / 1200.0);
}

inline double CleanRoomFmEngine::tlToAmp(int tl) const {
    // TX81Z OUT: 0 loud, 99 quiet. Approx 0.75 dB per step.
    const double db = -0.75 * static_cast<double>(clampValue<int>(tl, 0, 99));
    return std::pow(10.0, db / 20.0);
}

inline double CleanRoomFmEngine::d1lToLevel(int d1l) const {
    // D1L 0-15: 0 means sustain at full, 15 near silent.
    if (d1l >= 15) return 0.0;
    const double db = -3.0 * static_cast<double>(clampValue<int>(d1l, 0, 15));
    return std::pow(10.0, db / 20.0);
}

inline double CleanRoomFmEngine::velocityScale(const OpParams& op, float velocity) const {
    const double kvs = static_cast<double>(clampValue<int>(op.kvs, 0, 7)) / 7.0;
    return (1.0 - kvs) + kvs * static_cast<double>(std::clamp(velocity, 0.0f, 1.0f));
}

inline double CleanRoomFmEngine::rateToInc(int rate, int stage, int note, int rs) const {
    fmrate::Kind kind = fmrate::Kind::Attack;
    switch (stage) {
        case 0: kind = fmrate::Kind::Attack; break;
        case 1: kind = fmrate::Kind::D1; break;
        case 2: kind = fmrate::Kind::D2; break;
        default: kind = fmrate::Kind::Release; break;
    }
    if (rate <= 0 && kind != fmrate::Kind::Release) return 0.0;
    const int scaled = fmrate::scaleRate(rate, note, rs, kind);
    return fmrate::perSampleIncrement(scaled, kind, sr);
}

inline double CleanRoomFmEngine::waveShape(double phase, int wave) {
    const double p = phase - std::floor(phase);
    const double s = std::sin(kTwoPiD * p);
    switch (clampValue<int>(wave, 0, 7)) {
        case 0: return s;                                            // sine
        case 1: return s >= 0.0 ? s : 0.0;                            // half sine
        case 2: return std::abs(s);                                   // absolute sine
        case 3: return (p < 0.25 || (p >= 0.5 && p < 0.75)) ? std::abs(s) : 0.0; // quarter pulse
        case 4: return s >= 0.0 ? 1.0 : -1.0;                         // square-ish
        case 5: return s >= 0.0 ? s * s : -(s * s);                   // sine squared-ish
        case 6: return std::abs(s) * 2.0 - 1.0;                       // triangle-ish
        case 7: return 2.0 * p - 1.0;                                 // saw-ish
        default: return s;
    }
}

inline double CleanRoomFmEngine::lfoValue(Voice& v) const {
    const double p = v.lfoPhase;
    switch (clampValue<int>(patch.lfoWave, 0, 3)) {
        case 0: return 2.0 * std::abs(2.0 * (p - std::floor(p + 0.5))) - 1.0; // triangle
        case 1: return (p < 0.5) ? -1.0 : 1.0;
        case 2: return (p < 0.5) ? 1.0 : -1.0; // square
        case 3: {
            // Deterministic sample-and-hold (xorshift32).
            std::uint32_t x = v.noise;
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            v.noise = x;
            return (static_cast<double>(x & 0x00FFFFFFu) / static_cast<double>(0x00800000u)) - 1.0;
        }
        default: return std::sin(kTwoPiD * p);
    }
}

inline void CleanRoomFmEngine::advancePitchEg(Voice& v) {
    // TX81Z-style 3-rate/4-level pitch EG, simplified. Levels are 0-99, center 50.
    const int stage = clampValue<int>(v.pegStage, 0, 2);
    const double target =
        (static_cast<double>(clampValue<int>(patch.pegLevel[static_cast<std::size_t>(stage + 1)], 0, 99)) -
         50.0) /
        50.0;
    const double rate = static_cast<double>(clampValue<int>(patch.pegRate[static_cast<std::size_t>(stage)], 0, 99));
    const double t = std::max(0.01, 4.0 * std::pow(0.001, rate / 99.0)); // 4s..~4ms
    const double inc = 1.0 / (t * sr);
    if (v.pegEnv < target) {
        v.pegEnv = std::min(target, v.pegEnv + inc);
    } else if (v.pegEnv > target) {
        v.pegEnv = std::max(target, v.pegEnv - inc);
    }
    if (std::abs(v.pegEnv - target) < 0.0005 && v.pegStage < 2) v.pegStage++;
}

inline double CleanRoomFmEngine::pitchEgSemitones(const Voice& v) const {
    // Scale PEG envelope to +/- 4 octaves max, conservative.
    return v.pegEnv * 48.0;
}

inline void CleanRoomFmEngine::advanceOpEnv(Voice& v, int i) {
    const auto& op = patch.op[static_cast<std::size_t>(i)];
    double& e = v.env[static_cast<std::size_t>(i)];
    int& st = v.envStage[static_cast<std::size_t>(i)];
    const double slLevel = d1lToLevel(op.d1l);

    switch (st) {
        case 0: { // attack
            const double inc = rateToInc(op.ar, 0, v.note, op.rs);
            e += inc;
            if (e >= 1.0) {
                e = 1.0;
                st = 1;
            }
            break;
        }
        case 1: { // D1
            const double inc = rateToInc(op.d1r, 1, v.note, op.rs);
            e -= (inc <= 0.0 ? 0.0 : inc);
            if (e <= slLevel) {
                e = slLevel;
                st = (op.d2r > 0 ? 2 : 3);
            }
            break;
        }
        case 2: { // D2
            const double inc = rateToInc(op.d2r, 2, v.note, op.rs);
            e -= (inc <= 0.0 ? 0.0 : inc * 0.5);
            if (e <= 0.0001) {
                e = 0.0001;
                st = 3;
            }
            break;
        }
        case 3: break;
        case 4: { // release
            const double inc = rateToInc(std::clamp(op.rr, 0, 15), 4, v.note, op.rs);
            e -= (inc <= 0.0 ? 0.0005 : inc);
            if (e <= 0.0001) {
                e = 0.0;
                st = 5;
            }
            break;
        }
        default: e = 0.0; break;
    }
}

inline void CleanRoomFmEngine::noteOn(int note, float velocity) {
    int slot = -1;
    for (int i = 0; i < static_cast<int>(voices.size()); ++i)
        if (!voices[static_cast<std::size_t>(i)].active) {
            slot = i;
            break;
        }
    if (slot < 0) slot = 0;
    auto& v = voices[static_cast<std::size_t>(slot)];
    const double prevNote =
        v.active ? v.currentNote
                 : static_cast<double>(clampValue<int>(note + (patch.transpose - 24), 0, 127));
    v = {};
    v.active = true;
    v.note = clampValue<int>(note + (patch.transpose - 24), 0, 127);
    v.velocity = std::clamp(velocity, 0.0f, 1.0f);
    v.currentNote = (patch.portaMode && patch.portaTime > 0) ? prevNote : static_cast<double>(v.note);
    v.pegStage = 0;
    v.pegEnv = (static_cast<double>(clampValue<int>(patch.pegLevel[0], 0, 99)) - 50.0) / 50.0;
    for (int i = 0; i < 4; ++i) {
        v.envStage[static_cast<std::size_t>(i)] = 0;
        v.env[static_cast<std::size_t>(i)] = 0.0;
        v.phase[static_cast<std::size_t>(i)] = 0.0;
    }
    v.feedback = 0.0;
    v.noise = 0x9e3779b9u ^ static_cast<std::uint32_t>(slot * 747796405u) ^
              static_cast<std::uint32_t>(v.note * 2891336453u);
    if (v.noise == 0) v.noise = 0x9e3779b9u;
    if (patch.lfoSync) v.lfoPhase = 0.0;
}

inline void CleanRoomFmEngine::noteOff(int note) {
    const int n = clampValue<int>(note + (patch.transpose - 24), 0, 127);
    for (auto& v : voices) {
        if (v.active && v.note == n) {
            for (int i = 0; i < 4; ++i)
                if (v.envStage[static_cast<std::size_t>(i)] < 4) v.envStage[static_cast<std::size_t>(i)] = 4;
        }
    }
}

inline void CleanRoomFmEngine::allNotesOff() {
    for (auto& v : voices) v.active = false;
}

inline float CleanRoomFmEngine::renderVoice(Voice& v) {
    // LFO
    const double lfoHz = static_cast<double>(clampValue<int>(patch.lfoSpeed, 0, 99)) * 0.17;
    v.lfoPhase = v.lfoPhase + lfoHz / sr;
    v.lfoPhase -= std::floor(v.lfoPhase);
    const double lfo = lfoValue(v);
    const double pmsScale[8] = {0.0, 0.0067, 0.0134, 0.0268, 0.0536, 0.107, 0.214, 0.428};
    const double pm = 1.0 + pmsScale[static_cast<std::size_t>(clampValue<int>(patch.pms, 0, 7))] *
                                (static_cast<double>(clampValue<int>(patch.lfoPMD, 0, 99)) / 99.0) * lfo;
    const double amDepth = (static_cast<double>(clampValue<int>(patch.lfoAMD, 0, 99)) / 99.0) *
                           (static_cast<double>(clampValue<int>(patch.ams, 0, 3)) / 3.0);
    const double am = 1.0 - amDepth * (0.5 + 0.5 * lfo);

    // Portamento glide
    if (patch.portaMode && patch.portaTime > 0) {
        const double glideSec = std::max(0.005, static_cast<double>(clampValue<int>(patch.portaTime, 0, 99)) / 30.0);
        const double step = 1.0 / (glideSec * sr);
        if (v.currentNote < static_cast<double>(v.note))
            v.currentNote = std::min(static_cast<double>(v.note), v.currentNote + step * 12.0);
        else if (v.currentNote > static_cast<double>(v.note))
            v.currentNote = std::max(static_cast<double>(v.note), v.currentNote - step * 12.0);
    } else {
        v.currentNote = static_cast<double>(v.note);
    }
    advancePitchEg(v);
    const double pegSemi = pitchEgSemitones(v);
    const double base = 440.0 * std::pow(2.0, (v.currentNote + pegSemi - 69.0) / 12.0) * pm;
    std::array<double, 4> out{};
    std::array<double, 4> amp{};

    for (int i = 0; i < 4; ++i) {
        advanceOpEnv(v, i);
        const auto& op = patch.op[static_cast<std::size_t>(i)];
        const double tlAmp = tlToAmp(op.tl);
        const double velAmp = velocityScale(op, v.velocity);
        const double amAmp = op.amsEn ? am : 1.0;
        amp[static_cast<std::size_t>(i)] =
            v.env[static_cast<std::size_t>(i)] * tlAmp * velAmp * amAmp;
    }

    for (int i = 0; i < 4; ++i) {
        const auto& op = patch.op[static_cast<std::size_t>(i)];
        const double freq = opFrequency(op, base, v.note);
        v.phase[static_cast<std::size_t>(i)] += freq / sr;
        v.phase[static_cast<std::size_t>(i)] -= std::floor(v.phase[static_cast<std::size_t>(i)]);
    }

    const double fbAmt = static_cast<double>(clampValue<int>(patch.feedback, 0, 7)) / 7.0 * 0.6;
    const double op4Wave =
        waveShape(v.phase[3] + v.feedback * fbAmt, patch.op[3].wave);
    v.feedback = op4Wave;

    auto modIndex = [](double a) { return a * 2.2; };
    const int alg = clampValue<int>(patch.algorithm, 0, 7);
    double m1 = 0, m2 = 0, m3 = 0, m4 = 0;
    const auto ws = [&](int idx, double phMod) {
        return waveShape(v.phase[static_cast<std::size_t>(idx)] + phMod,
                         patch.op[static_cast<std::size_t>(idx)].wave);
    };

    switch (alg) {
        case 0: // 4->3->2->1
            m4 = ws(3, modIndex(op4Wave * amp[3]));
            m3 = ws(2, modIndex(m4 * amp[2]));
            m2 = ws(1, modIndex(m3 * amp[1]));
            m1 = ws(0, modIndex(m2 * amp[0]));
            out[0] = m1 * amp[0];
            break;
        case 1: // (3+4)->2->1
            m4 = ws(3, modIndex(op4Wave * amp[3]));
            m3 = ws(2, 0.0);
            m2 = ws(1, modIndex((m3 * amp[2] + m4 * amp[3]) * 0.7));
            m1 = ws(0, modIndex(m2 * amp[1]));
            out[0] = m1 * amp[0];
            break;
        case 2: // 3->2->1, 4->1
            m4 = ws(3, modIndex(op4Wave * amp[3]));
            m3 = ws(2, 0.0);
            m2 = ws(1, modIndex(m3 * amp[2]));
            m1 = ws(0, modIndex((m2 * amp[1] + m4 * amp[3]) * 0.7));
            out[0] = m1 * amp[0];
            break;
        case 3: // 4->3->1, 2->1
            m4 = ws(3, modIndex(op4Wave * amp[3]));
            m3 = ws(2, modIndex(m4 * amp[3]));
            m2 = ws(1, 0.0);
            m1 = ws(0, modIndex((m3 * amp[2] + m2 * amp[1]) * 0.7));
            out[0] = m1 * amp[0];
            break;
        case 4: // 4->3, 2->1, carriers 1,3
            m4 = ws(3, modIndex(op4Wave * amp[3]));
            m3 = ws(2, modIndex(m4 * amp[3]));
            m2 = ws(1, 0.0);
            m1 = ws(0, modIndex(m2 * amp[1]));
            out[0] = m1 * amp[0];
            out[2] = m3 * amp[2];
            break;
        case 5: // 4->(1,2,3), carriers 1,2,3
            m4 = ws(3, modIndex(op4Wave * amp[3]));
            m1 = ws(0, modIndex(m4 * amp[3]));
            m2 = ws(1, modIndex(m4 * amp[3]));
            m3 = ws(2, modIndex(m4 * amp[3]));
            out[0] = m1 * amp[0];
            out[1] = m2 * amp[1];
            out[2] = m3 * amp[2];
            break;
        case 6: // 4->3, carriers 1,2,3
            m4 = ws(3, modIndex(op4Wave * amp[3]));
            m3 = ws(2, modIndex(m4 * amp[3]));
            m2 = ws(1, 0.0);
            m1 = ws(0, 0.0);
            out[0] = m1 * amp[0];
            out[1] = m2 * amp[1];
            out[2] = m3 * amp[2];
            break;
        default: // 7: all carriers, 4 self-feedback
            m4 = ws(3, modIndex(op4Wave * amp[3]));
            m3 = ws(2, 0.0);
            m2 = ws(1, 0.0);
            m1 = ws(0, 0.0);
            out[0] = m1 * amp[0];
            out[1] = m2 * amp[1];
            out[2] = m3 * amp[2];
            out[3] = m4 * amp[3];
            break;
    }

    double mix = 0.0;
    for (double c : out) mix += c;
    mix *= 0.25 * static_cast<double>(v.velocity);

    bool anyOn = false;
    for (int i = 0; i < 4; ++i)
        if (v.envStage[static_cast<std::size_t>(i)] != 5) anyOn = true;
    if (!anyOn) v.active = false;
    return static_cast<float>(mix);
}

inline float CleanRoomFmEngine::renderSample() {
    float mix = 0.0f;
    for (auto& v : voices)
        if (v.active) mix += renderVoice(v);
    return mix;
}

inline void CleanRoomFmEngine::getPatchState(MemoryBlock& dest) const {
    MemoryOutputStream out(dest, false);
    out.writeInt(1); // version
    out.writeInt(patch.algorithm);
    out.writeInt(patch.feedback);
    out.writeInt(patch.lfoSpeed);
    out.writeInt(patch.lfoDelay);
    out.writeInt(patch.lfoPMD);
    out.writeInt(patch.lfoAMD);
    out.writeInt(patch.lfoSync);
    out.writeInt(patch.lfoWave);
    out.writeInt(patch.pms);
    out.writeInt(patch.ams);
    out.writeInt(patch.transpose);
    out.writeInt(patch.pbr);
    out.writeInt(patch.portaMode);
    out.writeInt(patch.portaTime);
    for (int i = 0; i < 3; ++i) out.writeInt(patch.pegRate[static_cast<std::size_t>(i)]);
    for (int i = 0; i < 4; ++i) out.writeInt(patch.pegLevel[static_cast<std::size_t>(i)]);
    for (int i = 0; i < 4; ++i) {
        const auto& op = patch.op[static_cast<std::size_t>(i)];
        out.writeInt(op.ar);
        out.writeInt(op.d1r);
        out.writeInt(op.d2r);
        out.writeInt(op.rr);
        out.writeInt(op.d1l);
        out.writeInt(op.ls);
        out.writeInt(op.rs);
        out.writeInt(op.ebs);
        out.writeInt(op.amsEn);
        out.writeInt(op.kvs);
        out.writeInt(op.tl);
        out.writeInt(op.freq);
        out.writeInt(op.det);
        out.writeInt(op.fix);
        out.writeInt(op.fixRange);
        out.writeInt(op.fine);
        out.writeInt(op.wave);
        out.writeInt(op.egShift);
    }
    out.write(patch.name, 11);
}

inline void CleanRoomFmEngine::setPatchState(const void* data, int size) {
    if (data == nullptr || size < 16) return;
    MemoryInputStream in(data, static_cast<std::size_t>(size), false);
    const int ver = in.readInt();
    if (ver < 1) return;
    patch.algorithm = in.readInt();
    patch.feedback = in.readInt();
    patch.lfoSpeed = in.readInt();
    patch.lfoDelay = in.readInt();
    patch.lfoPMD = in.readInt();
    patch.lfoAMD = in.readInt();
    patch.lfoSync = in.readInt();
    patch.lfoWave = in.readInt();
    patch.pms = in.readInt();
    patch.ams = in.readInt();
    patch.transpose = in.readInt();
    patch.pbr = in.readInt();
    patch.portaMode = in.readInt();
    patch.portaTime = in.readInt();
    for (int i = 0; i < 3; ++i) patch.pegRate[static_cast<std::size_t>(i)] = in.readInt();
    for (int i = 0; i < 4; ++i) patch.pegLevel[static_cast<std::size_t>(i)] = in.readInt();
    for (int i = 0; i < 4; ++i) {
        auto& op = patch.op[static_cast<std::size_t>(i)];
        op.ar = in.readInt();
        op.d1r = in.readInt();
        op.d2r = in.readInt();
        op.rr = in.readInt();
        op.d1l = in.readInt();
        op.ls = in.readInt();
        op.rs = in.readInt();
        op.ebs = in.readInt();
        op.amsEn = in.readInt();
        op.kvs = in.readInt();
        op.tl = in.readInt();
        op.freq = in.readInt();
        op.det = in.readInt();
        op.fix = in.readInt();
        op.fixRange = in.readInt();
        op.fine = in.readInt();
        op.wave = in.readInt();
        op.egShift = in.readInt();
    }
    if (in.getNumBytesRemaining() >= 11) in.read(patch.name, 11);
}

} // namespace ss
