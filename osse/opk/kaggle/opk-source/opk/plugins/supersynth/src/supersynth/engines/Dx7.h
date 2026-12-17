#pragma once
// Yamaha DX7 FM voice engine. Ported framework-free from the original
// Dx7Engine; the synthesis and measured DX7 envelope laws are unchanged.

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "../Engine.h"
#include "Dx7Algo.h"
#include "Dx7Voice.h"

namespace ss {

class Dx7Engine : public Engine {
  public:
    const char* getName() const override { return "DX7 Voice ROM2 (FM)"; }
    void prepare(const EngineContext& ctx) override;
    void process(AudioBuffer& buffer, MidiBuffer& midi) override;
    bool loadBank(const File& file);
    int getNumVoices() const { return static_cast<int>(bank.size()); }
    String getVoiceName(int index) const;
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

    void selectVoice(int index) {
        if (!bank.empty())
            currentVoice = clampValue(0, static_cast<int>(bank.size()) - 1, index);
    }
    void setProgram(int index) override { selectVoice(index); }
    int getProgram() const override { return currentVoice; }

  private:
    struct OpState {
        double phase = 0.0;           // radians
        double egDb = -57.9;          // measured DX7 attack floor, dB re full scale
        int egStage = 0;              // 0 attack, 1 L2, 2 L3, 3 sustain (L4)
        double rateDbPerSample = 0.0; // cached rate law for the current segment
        bool releasing = false;
        double lastOut = 0.0; // previous sample, for self / cross-op feedback
    };
    struct VoiceState {
        bool active = false;
        int note = 60;
        float velocity = 1.0f;
        double age = 0.0;
        std::array<OpState, 6> ops;
        std::array<double, 6> opHz{}; // note-locked operator frequencies
        int pegStage = 0;
        double pegLevel = 0.0;
        double pegTarget = 0.0;
        int pegSamples = 1;
        int pegCounter = 0;
        bool pegReleasing = false;
        double lfoPhase = 0.0;
        bool released = false;
        double releaseAge = 0.0;
    };

    std::vector<Dx7Voice> bank;
    int currentVoice = 0;
    String status{"DX7: not loaded"};

    static constexpr int kPoly = 16;
    std::array<VoiceState, kPoly> voices{};
    double sampleRate = 44100.0;

    // Output DC blocker (per channel).
    double dcX1L = 0.0, dcY1L = 0.0, dcX1R = 0.0, dcY1R = 0.0;

    const Dx7Voice& voice() const { return bank[static_cast<std::size_t>(currentVoice)]; }
    double opFreq(int opIndex, int note, const Dx7Voice& v) const;
    double rateToSamples(std::uint8_t rate, int note, const Dx7Voice& v, int opIndex) const;
    static double rateDbPerSecond(int rate, int note, int rateScale);
    static double levelToDb(int level);
    static double dbToAmp(double db);
    static void advanceOpEnvelope(OpState& os, const Dx7Operator& op, int note, bool released,
                                  double sr);
    void triggerVoice(VoiceState& vs, int note, float vel);
    void releaseVoice(VoiceState& vs);
    int findFreeVoice();
};

inline constexpr double kDx7TwoPi = 2.0 * kPiD;
inline constexpr double kDx7SilenceDb = -90.0;
inline constexpr double kDx7AttackStartDb = -57.9;
inline constexpr double kDx7LevelStepDb = 0.7526;
inline constexpr int kDx7RateSteps = 63;
inline constexpr double kDx7RateMax = 99.0;
inline constexpr double kDx7ModIndex = 6.283185307179586;

inline double dx7Clamp(double x, double lo, double hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

inline double dx7WrapPhase(double p) {
    p = std::fmod(p, kDx7TwoPi);
    return p < 0.0 ? p + kDx7TwoPi : p;
}

inline bool Dx7Engine::loadBank(const File& file) {
    std::vector<std::uint8_t> bytes;
    if (!file.existsAsFile() || !file.loadFileAsData(bytes) || bytes.size() < 128) {
        status = "DX7: failed to load " + file.getFullPathName();
        return false;
    }
    bank = Dx7Voice::parseBank(bytes.data(), bytes.size());
    if (bank.empty()) {
        status = "DX7: no voices in " + file.getFileName();
        return false;
    }
    currentVoice = 0;
    status = "DX7: " + String(static_cast<int>(bank.size())) + " voices from " +
             file.getFileName() + " [FM enabled]";
    return true;
}

inline String Dx7Engine::getVoiceName(int index) const {
    if (index < 0 || index >= static_cast<int>(bank.size())) return String();
    return String(bank[static_cast<std::size_t>(index)].name);
}

inline void Dx7Engine::prepare(const EngineContext& ctx) {
    Engine::prepare(ctx);
    sampleRate = std::max(8000.0, ctx.sampleRate);
    for (auto& v : voices) v = VoiceState{};
    dcX1L = dcY1L = dcX1R = dcY1R = 0.0;
}

inline double Dx7Engine::rateDbPerSecond(int rate, int note, int rateScale) {
    double r = dx7Clamp(static_cast<double>(rate), 0.0, kDx7RateMax);
    r += static_cast<double>(note - 60) *
         (dx7Clamp(static_cast<double>(rateScale), 0.0, 7.0) / 7.0) * 0.35;
    r = dx7Clamp(r, 0.0, kDx7RateMax);
    const int q = static_cast<int>(std::lround(r * static_cast<double>(kDx7RateSteps) / kDx7RateMax));
    return 0.0705 * static_cast<double>(4 + (q & 3)) * std::pow(2.0, q >> 2);
}

inline double Dx7Engine::levelToDb(int level) {
    const int l = static_cast<int>(dx7Clamp(static_cast<double>(level), 0.0, 99.0));
    if (l >= 20) return -kDx7LevelStepDb * static_cast<double>(99 - l);
    const double below = static_cast<double>(20 - l);
    return -kDx7LevelStepDb * 79.0 - below * (2.2 + 0.12 * below);
}

inline double Dx7Engine::dbToAmp(double db) {
    if (!std::isfinite(db) || db <= kDx7SilenceDb) return 0.0;
    return std::pow(10.0, db / 20.0);
}

inline void Dx7Engine::advanceOpEnvelope(OpState& os, const Dx7Operator& op, int note,
                                        bool released, double sr) {
    const auto setRate = [&](int stage) {
        const double rate =
            rateDbPerSecond(op.egRate[static_cast<std::size_t>(clampValue(stage, 0, 3))], note,
                            op.rateScale);
        os.rateDbPerSample = std::max(1.0e-9, rate / std::max(8000.0, sr));
    };

    if (released && !os.releasing) {
        os.releasing = true;
        os.egStage = 3;
        setRate(3);
    }

    const double step = os.rateDbPerSample;

    if (os.releasing) {
        const double target =
            std::max(kDx7SilenceDb, levelToDb(op.egLevel[3]));
        if (os.egDb > target) os.egDb = std::max(target, os.egDb - step);
        else os.egDb = std::min(target, os.egDb + step);
        return;
    }

    if (os.egStage == 0) {
        const double target = levelToDb(op.egLevel[0]);
        os.egDb = std::min(target, os.egDb + step);
        if (os.egDb >= target) {
            os.egStage = 1;
            setRate(1);
        }
        return;
    }

    if (os.egStage == 3) return;

    const int levelIndex = std::min(2, os.egStage);
    const double target = levelToDb(op.egLevel[static_cast<std::size_t>(levelIndex)]);
    if (os.egDb > target) os.egDb = std::max(target, os.egDb - step);
    else os.egDb = std::min(target, os.egDb + step);

    if (std::abs(os.egDb - target) < 1.0e-6) {
        os.egDb = target;
        if (os.egStage < 2) {
            ++os.egStage;
            setRate(os.egStage);
        } else {
            os.egStage = 3;
        }
    }
}

inline double Dx7Engine::opFreq(int opIndex, int note, const Dx7Voice& v) const {
    const auto& op = v.ops[static_cast<std::size_t>(opIndex)];
    if (op.oscMode == 1) {
        static const double decades[4] = {1.0, 10.0, 100.0, 1000.0};
        const double range = decades[op.coarse & 3];
        return std::max(0.1, range * (1.0 + static_cast<double>(op.fine & 0x7F) / 100.0));
    }
    double ratio = (op.coarse == 0) ? 0.5 : static_cast<double>(op.coarse);
    ratio *= 1.0 + static_cast<double>(op.fine & 0x7F) / 100.0;
    int det = static_cast<int>(op.detune);
    if (det > 7) det -= 16;
    const double detuneCents = static_cast<double>(det) * 1.4;
    const double base = 440.0 * std::pow(2.0, (static_cast<double>(note) - 69.0) / 12.0);
    return base * ratio * std::pow(2.0, detuneCents / 1200.0);
}

inline double Dx7Engine::rateToSamples(std::uint8_t rate, int note, const Dx7Voice& v,
                                      int opIndex) const {
    const auto& op = v.ops[static_cast<std::size_t>(clampValue(opIndex, 0, 5))];
    const double dbs = std::max(0.001, rateDbPerSecond(rate, note, op.rateScale));
    return dx7Clamp(sampleRate * 96.0 / dbs, 1.0, sampleRate * 10.0);
}

inline void Dx7Engine::triggerVoice(VoiceState& vs, int note, float vel) {
    vs.active = true;
    vs.note = note;
    vs.velocity = clampValue(0.0f, 1.0f, vel);
    vs.released = false;
    vs.releaseAge = 0.0;
    vs.age = 0.0;

    const auto& v = voice();
    for (int i = 0; i < 6; ++i) {
        auto& os = vs.ops[static_cast<std::size_t>(i)];
        os.phase = 0.0;
        os.egDb = kDx7AttackStartDb;
        os.egStage = 0;
        os.releasing = false;
        os.lastOut = 0.0;
        os.rateDbPerSample =
            std::max(1.0e-9, rateDbPerSecond(v.ops[static_cast<std::size_t>(i)].egRate[0], note,
                                            v.ops[static_cast<std::size_t>(i)].rateScale) /
                                sampleRate);
        vs.opHz[static_cast<std::size_t>(i)] = opFreq(i, note, v);
    }

    vs.pegStage = 0;
    vs.pegLevel = 0.0;
    vs.pegTarget = (static_cast<double>(v.pitchEgLevel[0]) - 50.0) / 50.0;
    vs.pegSamples = static_cast<int>(rateToSamples(v.pitchEgRate[0], note, v, 0));
    vs.pegCounter = 0;
    vs.pegReleasing = false;
    vs.lfoPhase = 0.0;
}

inline void Dx7Engine::releaseVoice(VoiceState& vs) {
    if (!vs.active || vs.released) return;
    vs.released = true;
    vs.pegReleasing = true;
    vs.pegTarget = 0.0;
    const auto& v = voice();
    vs.pegSamples = static_cast<int>(rateToSamples(v.pitchEgRate[3], vs.note, v, 0));
    vs.pegCounter = 0;
}

inline int Dx7Engine::findFreeVoice() {
    for (int i = 0; i < kPoly; ++i)
        if (!voices[static_cast<std::size_t>(i)].active) return i;

    int best = 0;
    double bestAge = -1.0;
    for (int i = 0; i < kPoly; ++i) {
        const auto& v = voices[static_cast<std::size_t>(i)];
        if (!v.released) continue;
        if (v.releaseAge > bestAge) {
            bestAge = v.releaseAge;
            best = i;
        }
    }
    if (bestAge >= 0.0) return best;

    for (int i = 0; i < kPoly; ++i) {
        if (voices[static_cast<std::size_t>(i)].age > bestAge) {
            bestAge = voices[static_cast<std::size_t>(i)].age;
            best = i;
        }
    }
    return best;
}

inline void Dx7Engine::process(AudioBuffer& buffer, MidiBuffer& midi) {
    if (bank.empty()) {
        buffer.clear();
        return;
    }

    const auto& v = voice();
    const int numSamples = buffer.getNumSamples();
    const int numCh = buffer.getNumChannels();
    for (int c = 0; c < numCh; ++c) buffer.clear(c, 0, numSamples);

    for (const auto& meta : midi) {
        const auto msg = meta.getMessage();
        if (msg.isNoteOn()) {
            const int idx = findFreeVoice();
            triggerVoice(voices[static_cast<std::size_t>(idx)], msg.getNoteNumber(),
                         msg.getFloatVelocity());
        } else if (msg.isNoteOff()) {
            for (auto& vs : voices)
                if (vs.active && !vs.released && vs.note == msg.getNoteNumber())
                    releaseVoice(vs);
        } else if (msg.isAllNotesOff() || msg.isAllSoundOff()) {
            for (auto& vs : voices) vs.active = false;
        }
    }

    const int algoIdx = clampValue(0, 31, static_cast<int>(v.algorithm));
    const Dx7Algo& algo = DX7_ALGOS[static_cast<std::size_t>(algoIdx)];

    const double lfoRate =
        0.05 + std::pow(clampValue(0.0, 1.0, static_cast<double>(v.lfoSpeed) / 99.0), 2.0) * 24.0;
    const double lfoPmSemis =
        (static_cast<double>(v.lfoPmDepth) / 99.0) * (static_cast<double>(v.pitchModSens) / 7.0) * 2.0;
    const double lfoAmDepth = static_cast<double>(v.lfoAmDepth) / 99.0;
    const double fbAmount = clampValue(0.0, 1.0, static_cast<double>(v.feedback) / 7.0);

    std::array<double, 7> carrierGain{};
    for (int n = 1; n <= 6; ++n)
        carrierGain[static_cast<std::size_t>(n)] = 0.12 / std::sqrt(static_cast<double>(n));

    for (int s = 0; s < numSamples; ++s) {
        double outL = 0.0;
        double outR = 0.0;

        for (auto& vs : voices) {
            if (!vs.active) continue;
            vs.age += 1.0;
            if (vs.released) vs.releaseAge += 1.0;

            vs.lfoPhase = dx7WrapPhase(vs.lfoPhase + kDx7TwoPi * lfoRate / sampleRate);
            const double lfoSin = std::sin(vs.lfoPhase);

            ++vs.pegCounter;
            if (vs.pegCounter >= vs.pegSamples) {
                if (!vs.pegReleasing) {
                    if (vs.pegStage < 3) ++vs.pegStage;
                    const int lvl = v.pitchEgLevel[static_cast<std::size_t>(vs.pegStage)];
                    vs.pegTarget = (static_cast<double>(lvl) - 50.0) / 50.0;
                    vs.pegSamples =
                        static_cast<int>(rateToSamples(v.pitchEgRate[static_cast<std::size_t>(vs.pegStage)],
                                                       vs.note, v, 0));
                    vs.pegCounter = 0;
                }
            }
            vs.pegLevel += (vs.pegTarget - vs.pegLevel) / static_cast<double>(std::max(1, vs.pegSamples));
            const double pitchEgSemis = vs.pegLevel * 4.0;
            const double pitchModSemis = pitchEgSemis + lfoSin * lfoPmSemis;
            const double pitchMul = std::pow(2.0, pitchModSemis / 12.0);

            std::array<double, 6> amp{};
            for (int i = 0; i < 6; ++i) {
                auto& os = vs.ops[static_cast<std::size_t>(i)];
                advanceOpEnvelope(os, v.ops[static_cast<std::size_t>(i)], vs.note, vs.released,
                                  sampleRate);
                const double velSens = static_cast<double>(v.ops[static_cast<std::size_t>(i)].velSens) / 7.0;
                const double velDb = -(1.0 - static_cast<double>(vs.velocity)) * velSens * 36.0;
                const double outputDb = levelToDb(v.ops[static_cast<std::size_t>(i)].outputLevel);
                amp[static_cast<std::size_t>(i)] = dbToAmp(os.egDb + outputDb + velDb);
            }

            bool allAtRelease = vs.released;
            for (int i = 0; i < 6; ++i) {
                const double floorDb =
                    std::max(kDx7SilenceDb, levelToDb(v.ops[static_cast<std::size_t>(i)].egLevel[3]));
                if (vs.ops[static_cast<std::size_t>(i)].egDb > floorDb + 0.5) allAtRelease = false;
            }
            if (allAtRelease) {
                vs.active = false;
                continue;
            }

            std::array<double, 6> opOut{};
            for (int idx = 5; idx >= 0; --idx) {
                double mod = 0.0;
                for (int m = 0; m < 6; ++m)
                    if (algo.modMask[static_cast<std::size_t>(idx)] & (1 << m))
                        mod += opOut[static_cast<std::size_t>(m)];
                if (algo.fbDst == idx && algo.fbSrc >= 0)
                    mod += vs.ops[static_cast<std::size_t>(algo.fbSrc)].lastOut * fbAmount * 1.4;

                const double freq = vs.opHz[static_cast<std::size_t>(idx)] * pitchMul;
                auto& os = vs.ops[static_cast<std::size_t>(idx)];
                os.phase = dx7WrapPhase(os.phase + kDx7TwoPi * freq / sampleRate);

                const double ams = static_cast<double>(v.ops[static_cast<std::size_t>(idx)].ampModSens) / 3.0;
                const double am = 1.0 - lfoAmDepth * ams * (0.5 - 0.5 * lfoSin);
                const double smp = std::sin(os.phase + mod * kDx7ModIndex);
                os.lastOut = smp * amp[static_cast<std::size_t>(idx)] * am;
                opOut[static_cast<std::size_t>(idx)] = os.lastOut;
            }

            double voiceOut = 0.0;
            int carriers = 0;
            for (int i = 0; i < 6; ++i) {
                if (algo.carrierMask & (1 << i)) {
                    voiceOut += opOut[static_cast<std::size_t>(i)];
                    ++carriers;
                }
            }

            voiceOut = std::tanh(voiceOut * carrierGain[static_cast<std::size_t>(carriers)]);
            outL += voiceOut;
            outR += voiceOut;
        }

        const double dcR = 1.0 - kDx7TwoPi * 5.0 / sampleRate;
        const double yL = outL - dcX1L + dcR * dcY1L;
        dcX1L = outL;
        dcY1L = yL;
        const double yR = outR - dcX1R + dcR * dcY1R;
        dcX1R = outR;
        dcY1R = yR;

        if (numCh >= 1) buffer.getWritePointer(0)[s] += static_cast<float>(dx7Clamp(yL, -1.0, 1.0));
        if (numCh >= 2) buffer.getWritePointer(1)[s] += static_cast<float>(dx7Clamp(yR, -1.0, 1.0));
    }
}

} // namespace ss
