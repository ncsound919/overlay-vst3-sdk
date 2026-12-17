#pragma once

// 808 Designer voice + effects DSP, ported from the JUCE plugin
// E:\VST PLUGINS\808-Designer\source\808-designer\Source\PluginProcessor.cpp.
//
// JUCE-free: the APVTS reads are replaced by a plain EngineParams snapshot and
// the sample layer takes a non-owning SampleView instead of a juce::AudioBuffer.
// Every coefficient, envelope and transfer function is kept as in the original.
//
// Deliberate deviations (documented in specs/808-designer.md):
//  - the sub-layer noise uses a seeded xorshift RNG instead of
//    juce::Random::getSystemRandom(), so a render is reproducible;
//  - parameters are consumed as a snapshot (the plugin refreshes it every
//    control tick) instead of reading APVTS atomics per sample.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <AnalogCore.hpp>

namespace designer808 {

inline constexpr int kMaxVoices = 8;
inline constexpr double kPi = 3.14159265358979323846;

inline double midiToFreq(int note) {
    return 440.0 * std::pow(2.0, (note - 69) / 12.0);
}

inline double fastTanh(double x) {
    x = std::clamp(x, -6.0, 6.0);
    const double e2 = std::exp(2.0 * x);
    return (e2 - 1.0) / (e2 + 1.0);
}

// Non-owning mono sample view. The plugin averages loaded channels down to
// mono exactly like the original's `at()` did on read.
struct SampleView {
    const float* mono = nullptr;
    int frames = 0;
    double sourceRate = 44100.0;

    bool valid() const noexcept { return mono != nullptr && frames > 1; }
};

// One parameter snapshot in the parameter's own units. Filled by the plugin
// from its atomic targets; tests drive it directly.
struct EngineParams {
    float subLevel = 0.9f;
    float superLevel = 0.45f;
    float sampleLevel = 0.0f;
    int blendMode = 0;
    float blendMorph = 50.0f;

    int subWave = 2;
    float tune = 0.0f;
    float pitchDrop = 18.0f;
    float pitchDecay = 45.0f;
    float attack = 1.0f;
    float decay = 1.8f;
    float body = 55.0f;
    float punch = 30.0f;
    float noise = 0.0f;
    int envCurve = 0;
    int glideMode = 2;
    float glideTime = 120.0f;

    int superMode = 0;
    float superDrive = 10.0f;
    float superWidth = 20.0f;

    bool sampleOn = false;
    float sampleTune = 0.0f;
    float sampleStart = 0.0f;
    int sampleRoot = 36;
    bool sampleReverse = false;

    int filterMode = 0;
    float cutoff = 9000.0f;
    float resonance = 12.0f;
    float filterEnv = 40.0f;
    float filterDrive = 0.0f;

    bool satOn = true;
    int satType = 0;
    float satDrive = 15.0f;
    float satMix = 100.0f;
    bool satMulti = false;
    float satLow = 20.0f;
    float satMid = 10.0f;
    float satHigh = 5.0f;

    bool compOn = false;
    float compAmount = 25.0f;
    float compAttack = 10.0f;
    float compRelease = 150.0f;
    float compMix = 100.0f;
    bool compMulti = false;
    float compLow = 30.0f;
    float compMid = 20.0f;
    float compHigh = 15.0f;

    bool eqOn = true;
    float eqLow = 0.0f;
    float eqMid = 0.0f;
    float eqHigh = 0.0f;
    float eqMidFreq = 800.0f;
    bool eqMulti = false;

    float width = 100.0f;
    float monoBelow = 120.0f;
    float outGain = 0.0f;
    float clipCeiling = -1.0f;

    float cubeX = 0.0f;
    float cubeY = 0.0f;
    float cubeZ = 0.0f;
    float cubeMorph = 0.2f;
    float cubeBend = 0.0f;
};

// The polyphonic 808 voice plus the master chain (EQ -> drive -> saturation ->
// compressor -> mono-below/width -> clip). One instance per plugin.
class Drum808Engine {
  public:
    void prepare(double sampleRate) {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        reset();
        for (int i = 0; i < kMaxVoices; ++i) {
            voices_[static_cast<std::size_t>(i)].noise.seed(
                0x8080808u + static_cast<std::uint32_t>(i) * 2654435761u);
        }
    }

    void reset() {
        for (auto& v : voices_) v = Voice{};
        // Keep the seeded noise state across resets: a reset must not make the
        // noise sequence repeat inside one render.
        for (int i = 0; i < kMaxVoices; ++i) {
            voices_[static_cast<std::size_t>(i)].noise.seed(
                0x8080808u + static_cast<std::uint32_t>(i) * 2654435761u);
        }
        monoLowLp_ = 0.0;
        eqLpL_ = eqLpR_ = eqHpL_ = eqHpR_ = 0.0;
        satSplitLoL_ = satSplitLoR_ = satSplitHiL_ = satSplitHiR_ = 0.0;
        compSplitLoL_ = compSplitLoR_ = compSplitHiL_ = compSplitHiR_ = 0.0;
        compEnv_ = 0.0;
        compEnvLo_ = compEnvMid_ = compEnvHi_ = 0.0;
        satEnv_ = 0.0;
    }

    double sampleRate() const noexcept { return sampleRate_; }

    // ---------------------------------------------------------------- notes
    void noteOn(int note, double velocity, const EngineParams& p) {
        Voice* slot = nullptr;
        for (auto& v : voices_)
            if (!v.active) {
                slot = &v;
                break;
            }
        if (slot == nullptr) slot = &voices_[0];

        const double freq = midiToFreq(note) * std::pow(2.0, static_cast<double>(p.tune) / 12.0);
        const double drop = p.pitchDrop;
        const bool doGlide =
            (p.glideMode == 1 || (p.glideMode == 2 && slot->active));

        slot->active = true;
        slot->inAttack = true;
        slot->note = note;
        slot->velocity = std::clamp(velocity, 0.0, 1.0);
        slot->env = 0.0;
        slot->clickEnv = 1.0;
        slot->subPhase = 0.0;
        slot->sub2Phase = 0.0;
        slot->samplePos = 0.0;
        slot->filterLp = 0.0;
        slot->filterBp = 0.0;
        slot->pitchT = 0.0;

        if (doGlide) {
            slot->startFreq = slot->freq;
            slot->targetFreq = freq;
        } else {
            slot->freq = freq * std::pow(2.0, drop / 12.0);
            slot->startFreq = slot->freq;
            slot->targetFreq = freq;
        }
    }

    void noteOff(int note) {
        for (auto& v : voices_)
            if (v.active && v.note == note) v.env = std::min(v.env, 0.35);
    }

    int activeVoices() const noexcept {
        int count = 0;
        for (const auto& v : voices_)
            if (v.active) ++count;
        return count;
    }

    // ------------------------------------------------------------- rendering
    // Block-level values the original computed once per processBlock.
    void beginBlock(const EngineParams& p) {
        outGain_ = std::pow(10.0, static_cast<double>(p.outGain) / 20.0);
        clipLin_ = std::pow(10.0, static_cast<double>(p.clipCeiling) / 20.0);
        const double width = p.width / 100.0;
        monoAlpha_ = 1.0 - std::exp(-2.0 * kPi * static_cast<double>(p.monoBelow) / sampleRate_);

        cubeDrive_ = std::clamp(0.5f + p.cubeX * 0.5f, 0.0f, 1.0f);
        cubeBright_ = std::clamp(p.cubeY, -1.0f, 1.0f);
        cubePunch_ = std::clamp(0.5f + p.cubeZ * 0.5f, 0.0f, 1.0f);
        cubeBlend_ = std::clamp(p.blendMorph / 100.0f + p.cubeMorph * 0.25f, 0.0f, 1.0f);
        cubeWidth_ = std::clamp(static_cast<float>(width) + p.cubeZ * 0.15f, 0.0f, 2.0f);

        blendMode_ = p.blendMode;
        subLevel_ = p.subLevel;
        superLevel_ = p.superLevel;
        sampleLevel_ = p.sampleLevel;
        sampleOn_ = p.sampleOn;
    }

    void renderSample(const EngineParams& p, const SampleView* sample, float& outL,
                      float& outR) noexcept {
        double mixed = 0.0;
        for (auto& v : voices_) {
            if (!v.active) continue;
            const float sub = renderSubLayer(v, p);
            const float sup = renderSuperSubLayer(v, p);
            float smp = 0.0f;
            if (sampleOn_ && sample != nullptr && sample->valid())
                smp = renderSampleLayer(v, p, *sample);

            double layer = 0.0;
            if (blendMode_ == 1) { // Morph
                const double a = 1.0 - cubeBlend_;
                layer = sub * subLevel_ * (0.6 + 0.4 * a) +
                        sup * superLevel_ * (0.3 + 0.7 * cubeBlend_) +
                        smp * sampleLevel_ * (0.5 + 0.5 * cubeBlend_);
            } else if (blendMode_ == 2) { // Stack
                layer = sub * subLevel_ + sup * superLevel_ * 0.8 + smp * sampleLevel_;
            } else if (blendMode_ == 3) { // Split
                layer = sub * subLevel_ * 0.9 + sup * superLevel_ + smp * sampleLevel_ * 1.1;
            } else { // Sum
                layer = sub * subLevel_ + sup * superLevel_ + smp * sampleLevel_;
            }

            layer *= (0.85 + 0.3 * cubePunch_);
            mixed += layer;
        }

        double l = mixed * outGain_;
        double r = mixed * outGain_;

        if (std::abs(cubeBright_) > 0.001f) {
            const double tilt = 1.0 + cubeBright_ * 0.18;
            l *= tilt;
            r *= tilt;
        }

        applyEq(l, r, p);
        if (cubeDrive_ > 0.01f && p.satOn) {
            const double cd = cubeDrive_ * 0.25;
            l = fastTanh(l * (1.0 + cd));
            r = fastTanh(r * (1.0 + cd));
        }
        applySaturation(l, r, p);
        applyCompressor(l, r, p);

        // mono below
        const double mono = 0.5 * (l + r);
        monoLowLp_ += monoAlpha_ * (mono - monoLowLp_);
        const double low = monoLowLp_;
        const double hiL = l - low;
        const double hiR = r - low;
        l = low + hiL * cubeWidth_;
        r = low + hiR * cubeWidth_;

        l = std::clamp(l, -clipLin_, clipLin_);
        r = std::clamp(r, -clipLin_, clipLin_);

        outL = static_cast<float>(l);
        outR = static_cast<float>(r);
    }

    // -------------------------------------------------------------- voices
    struct Voice {
        bool active = false;
        bool inAttack = true;
        int note = 36;
        double velocity = 1.0;

        double subPhase = 0.0;
        double sub2Phase = 0.0;
        double freq = 55.0, targetFreq = 55.0, startFreq = 55.0;
        double pitchT = 1.0;
        double env = 0.0;
        double clickEnv = 0.0;
        double filterLp = 0.0, filterBp = 0.0;

        double samplePos = 0.0;
        analog::Rng noise;
    };

    const Voice& voice(int index) const noexcept {
        return voices_[static_cast<std::size_t>(index)];
    }

    float renderSubLayer(Voice& v, const EngineParams& p) noexcept {
        const double attackMs = std::max(0.1, static_cast<double>(p.attack));
        const double decayS = std::max(0.05, static_cast<double>(p.decay));
        const double body = p.body / 100.0;
        const double pitchMs = std::max(5.0, static_cast<double>(p.pitchDecay));
        const double punch = p.punch / 100.0;
        const int wave = p.subWave;

        const double attackRate = 1.0 / ((attackMs / 1000.0) * sampleRate_);
        const double decayRate = 1.0 / (decayS * sampleRate_);
        const double pitchRate = 1.0 / ((pitchMs / 1000.0) * sampleRate_);

        if (v.pitchT < 1.0) {
            v.pitchT = std::min(1.0, v.pitchT + pitchRate);
            const double k = v.pitchT * v.pitchT * (3.0 - 2.0 * v.pitchT);
            v.freq = v.startFreq + (v.targetFreq - v.startFreq) * k;
        }

        if (v.inAttack) {
            v.env = std::min(1.0, v.env + attackRate);
            if (v.env >= 1.0) v.inAttack = false;
        } else {
            const int curve = p.envCurve;
            const double shaped = 0.25 + 0.75 * (1.0 - body * 0.6);
            const double envPow = curve == 1 ? 1.0 : curve == 2 ? 0.6 : 1.4;
            v.env -= decayRate * shaped *
                     (0.25 + 0.75 * std::pow(std::max(0.0, v.env), envPow));
        }
        if (v.env <= 0.0005) {
            v.active = false;
            return 0.0f;
        }

        const double inc = v.freq / sampleRate_;
        v.subPhase += inc;
        if (v.subPhase >= 1.0) v.subPhase -= 1.0;
        const double twoPi = 2.0 * kPi;
        const double s = std::sin(v.subPhase * twoPi);
        double osc = s;
        if (wave == 1)
            osc = 2.0 * std::abs(2.0 * (v.subPhase - std::floor(v.subPhase + 0.5))) - 1.0;
        else if (wave == 3)
            osc = s >= 0.0 ? 0.85 : -0.85;
        else if (wave == 2) {
            const double s2 = std::sin(v.subPhase * twoPi * 0.5);
            osc = s * 0.75 + s2 * 0.45;
        }

        v.clickEnv *= 0.9991 - (1.0 - punch) * 0.002;
        double out = osc;
        if (v.clickEnv > 0.0001)
            out += v.clickEnv * v.clickEnv * punch * (s >= 0.0 ? 1.0 : -1.0);
        const double noiseAmt = p.noise / 100.0;
        if (noiseAmt > 0.0001) {
            const double n = static_cast<double>(v.noise.nextBi());
            out += n * noiseAmt * 0.25 * (0.3 + 0.7 * v.env);
        }

        // filter
        const double baseCutoff = std::clamp(static_cast<double>(p.cutoff), 40.0, 18000.0);
        const double res = std::clamp(static_cast<double>(p.resonance) / 100.0, 0.0, 1.0);
        const double fenv = p.filterEnv / 100.0;
        const double fdrive = p.filterDrive / 100.0;
        const int fmode = p.filterMode;
        const double envShape = v.env * v.env;
        const double cutoff = std::clamp(baseCutoff * (1.0 + fenv * envShape * 3.0), 40.0, 18000.0);
        const double q = 0.5 + res * 5.5;
        if (fdrive > 0.001) out = fastTanh(out * (1.0 + fdrive * 2.5));

        // TPT state-variable filter (Zavalishin): stable for any cutoff.
        const double cutoffSafe = std::clamp(cutoff, 40.0, std::min(18000.0, 0.49 * sampleRate_));
        const double g = std::tan(kPi * cutoffSafe / sampleRate_);
        const double k = q;
        const double a1 = 1.0 / (1.0 + g * (g + k));
        const double a2 = g * a1;
        const double a3 = g * a2;
        const double v3 = out - v.filterLp;
        const double v1 = a1 * v.filterBp + a2 * v3;
        const double v2 = v.filterLp + a2 * v.filterBp + a3 * v3;
        v.filterBp = 2.0 * v1 - v.filterBp;
        v.filterLp = 2.0 * v2 - v.filterLp;
        const double bp = v1;
        const double hp = out - k * v1 - v2;
        out = fmode == 1 ? bp : fmode == 2 ? hp : v2;

        return static_cast<float>(out * envShape * v.velocity * v.velocity);
    }

    float renderSuperSubLayer(Voice& v, const EngineParams& p) noexcept {
        const int mode = p.superMode;
        double ratio = 0.5; // octave
        if (mode == 1) ratio = 0.75;
        else if (mode == 2) ratio = 1.5;
        else if (mode == 3) ratio = 1.0;
        v.sub2Phase += (v.freq * ratio) / sampleRate_;
        if (v.sub2Phase >= 1.0) v.sub2Phase -= std::floor(v.sub2Phase);
        const double s = std::sin(v.sub2Phase * 2.0 * kPi);
        const double drive = p.superDrive / 100.0;
        double out = s;
        if (drive > 0.001) out = fastTanh(out * (1.0 + drive * 3.0));
        return static_cast<float>(out * (v.env * v.env) * v.velocity * v.velocity * 0.9);
    }

    float renderSampleLayer(Voice& v, const EngineParams& p, const SampleView& sample) noexcept {
        if (!sample.valid()) return 0.0f;
        const int nSamp = sample.frames;
        const float tune = p.sampleTune;
        const float startPct = p.sampleStart / 100.0f;
        const int root = std::clamp(p.sampleRoot, 0, 127);
        const bool reverse = p.sampleReverse;

        const double targetFreq =
            midiToFreq(v.note) * std::pow(2.0, (static_cast<double>(p.tune) + tune) / 12.0);
        const double rootFreq = midiToFreq(root);
        const double ratio = (targetFreq / std::max(1.0, rootFreq)) * (sample.sourceRate / sampleRate_);

        const double startPos =
            reverse ? static_cast<double>(nSamp - 2) * (1.0 - static_cast<double>(startPct))
                    : static_cast<double>(startPct) * static_cast<double>(nSamp - 2);
        const double pos = reverse ? (startPos - v.samplePos) : (startPos + v.samplePos);
        if (pos < 0.0 || pos >= static_cast<double>(nSamp - 1)) return 0.0f;

        const int i0 = static_cast<int>(pos);
        const int i1 = std::min(i0 + 1, nSamp - 1);
        const double frac = pos - static_cast<double>(i0);
        const double s0 = sample.mono[i0];
        const double s1 = sample.mono[i1];
        const double s = s0 + (s1 - s0) * frac;
        v.samplePos += ratio;
        return static_cast<float>(s * (v.env * v.env) * v.velocity * v.velocity);
    }

    // ----------------------------------------------------------- master FX
    void applySaturation(double& l, double& r, const EngineParams& p) noexcept {
        if (!p.satOn) return;
        const int type = p.satType;
        const double mix = p.satMix / 100.0;
        const bool multi = p.satMulti;
        auto shape = [&](double x, double drivePct) {
            const double d = 1.0 + (drivePct / 100.0) * 6.0;
            double y = x * d;
            if (type == 1) y = std::clamp(y, -1.2, 1.2);
            else if (type == 2) y = fastTanh(y * 0.8) * 1.2 - 0.2 * fastTanh(y * 2.2);
            else if (type == 3) y = std::sin(y * 1.3);
            else if (type == 4) y = fastTanh(y) + 0.08 * std::sin(y * 3.0);
            else y = fastTanh(y);
            return y / (1.0 + (drivePct / 100.0) * 1.2);
        };

        if (!multi) {
            const double d = p.satDrive;
            const double dl = shape(l, d), dr = shape(r, d);
            l = l * (1.0 - mix) + dl * mix;
            r = r * (1.0 - mix) + dr * mix;
            return;
        }

        const double loX = 1.0 - std::exp(-2.0 * kPi * 120.0 / sampleRate_);
        const double hiX = 1.0 - std::exp(-2.0 * kPi * 2500.0 / sampleRate_);
        const double dLo = p.satLow;
        const double dMid = p.satMid;
        const double dHi = p.satHigh;
        for (int ch = 0; ch < 2; ++ch) {
            double& x = ch == 0 ? l : r;
            double& lp = ch == 0 ? satSplitLoL_ : satSplitLoR_;
            double& hpState = ch == 0 ? satSplitHiL_ : satSplitHiR_;
            lp += loX * (x - lp);
            hpState += hiX * (x - hpState);
            const double low = lp;
            const double mid = hpState - lp;
            const double high = x - hpState;
            const double out = shape(low, dLo) + shape(mid, dMid) + shape(high, dHi);
            x = x * (1.0 - mix) + out * mix;
        }
    }

    void applyCompressor(double& l, double& r, const EngineParams& p) noexcept {
        if (!p.compOn) return;
        const bool multi = p.compMulti;
        const double amt = p.compAmount / 100.0;
        const double mix = p.compMix / 100.0;
        const double atk =
            std::exp(-1.0 / (std::max(1.0, static_cast<double>(p.compAttack)) * 0.001 * sampleRate_));
        const double rel = std::exp(
            -1.0 / (std::max(20.0, static_cast<double>(p.compRelease)) * 0.001 * sampleRate_));

        auto gr = [](double level, double amount) {
            const double over = std::max(0.0, level - 0.18);
            return 1.0 / (1.0 + over * amount * 8.0);
        };

        if (!multi) {
            const double level = 0.5 * (std::abs(l) + std::abs(r));
            compEnv_ = level > compEnv_ ? atk * compEnv_ + (1.0 - atk) * level
                                       : rel * compEnv_ + (1.0 - rel) * level;
            const double g = gr(compEnv_, amt);
            l = l * (1.0 - mix) + (l * g) * mix;
            r = r * (1.0 - mix) + (r * g) * mix;
            return;
        }

        const double loX = 1.0 - std::exp(-2.0 * kPi * 120.0 / sampleRate_);
        const double hiX = 1.0 - std::exp(-2.0 * kPi * 2500.0 / sampleRate_);
        const double aLo = p.compLow / 100.0;
        const double aMid = p.compMid / 100.0;
        const double aHi = p.compHigh / 100.0;
        auto processBand = [&](double& x, double& lp, double& hpState, double& eLo, double& eMid,
                               double& eHi) {
            lp += loX * (x - lp);
            hpState += hiX * (x - hpState);
            const double low = lp, mid = hpState - lp, high = x - hpState;
            auto envF = [&](double env, double sig) {
                const double lv = std::abs(sig);
                return lv > env ? atk * env + (1 - atk) * lv : rel * env + (1 - rel) * lv;
            };
            eLo = envF(eLo, low);
            eMid = envF(eMid, mid);
            eHi = envF(eHi, high);
            const double out = low * gr(eLo, aLo) + mid * gr(eMid, aMid) + high * gr(eHi, aHi);
            x = x * (1.0 - mix) + out * mix;
        };
        // Shared envelopes for stereo coherence, exactly like the original.
        processBand(l, compSplitLoL_, compSplitHiL_, compEnvLo_, compEnvMid_, compEnvHi_);
        double eLoR = compEnvLo_, eMidR = compEnvMid_, eHiR = compEnvHi_;
        processBand(r, compSplitLoR_, compSplitHiR_, eLoR, eMidR, eHiR);
    }

    void applyEq(double& l, double& r, const EngineParams& p) noexcept {
        if (!p.eqOn) return;
        const double lowG = std::pow(10.0, p.eqLow / 20.0);
        const double midG = std::pow(10.0, p.eqMid / 20.0);
        const double highG = std::pow(10.0, p.eqHigh / 20.0);
        const double loX = 1.0 - std::exp(-2.0 * kPi * 150.0 / sampleRate_);
        const double hiX =
            1.0 - std::exp(-2.0 * kPi * std::clamp(static_cast<double>(p.eqMidFreq), 200.0, 8000.0) /
                           sampleRate_);
        for (int ch = 0; ch < 2; ++ch) {
            double& x = ch == 0 ? l : r;
            double& lp = ch == 0 ? eqLpL_ : eqLpR_;
            double& hpState = ch == 0 ? eqHpL_ : eqHpR_;
            lp += loX * (x - lp);
            hpState += hiX * (x - hpState);
            const double low = lp;
            const double mid = hpState - lp;
            const double high = x - hpState;
            x = low * lowG + mid * midG + high * highG;
        }
    }

  private:
    Voice voices_[kMaxVoices];
    double sampleRate_ = 48000.0;

    // Block-level cache (original processBlock locals).
    double outGain_ = 1.0;
    double clipLin_ = 1.0;
    double monoAlpha_ = 0.0;
    float cubeDrive_ = 0.5f;
    float cubeBright_ = 0.0f;
    float cubePunch_ = 0.5f;
    float cubeBlend_ = 0.0f;
    float cubeWidth_ = 1.0f;
    int blendMode_ = 0;
    float subLevel_ = 0.9f;
    float superLevel_ = 0.45f;
    float sampleLevel_ = 0.0f;
    bool sampleOn_ = false;

    // FX / crossover states.
    double monoLowLp_ = 0.0;
    double eqLpL_ = 0.0, eqLpR_ = 0.0, eqHpL_ = 0.0, eqHpR_ = 0.0;
    double satSplitLoL_ = 0.0, satSplitLoR_ = 0.0, satSplitHiL_ = 0.0, satSplitHiR_ = 0.0;
    double compSplitLoL_ = 0.0, compSplitLoR_ = 0.0, compSplitHiL_ = 0.0, compSplitHiR_ = 0.0;
    double compEnv_ = 0.0;
    double compEnvLo_ = 0.0, compEnvMid_ = 0.0, compEnvHi_ = 0.0;
    double satEnv_ = 0.0;
};

} // namespace designer808
