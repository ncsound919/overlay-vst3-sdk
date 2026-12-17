#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>
#include <cmath>
#include <algorithm>
#include "AnalogCore.hpp"

namespace perry {

// --- Framework-free replacements for the host framework helpers -------------
// The DSP was written against JUCE's small math helpers and a spin lock. These
// local definitions keep the ported arithmetic byte-identical.
inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr double kPiD = 3.14159265358979323846;

template <typename T>
constexpr T jlimit(T lower, T upper, T value) noexcept {
    return value < lower ? lower : (value > upper ? upper : value);
}
template <typename T>
constexpr T jmax(T a, T b) noexcept { return a < b ? b : a; }
template <typename T>
constexpr T jmin(T a, T b) noexcept { return b < a ? b : a; }

// Non-blocking on the audio side: the audio thread only ever try-locks (a
// single lock-free test-and-set), the message thread may spin briefly.
class SpinLock {
  public:
    void lock() noexcept {
        while (flag_.test_and_set(std::memory_order_acquire)) {
        }
    }
    bool tryLock() noexcept { return !flag_.test_and_set(std::memory_order_acquire); }
    void unlock() noexcept { flag_.clear(std::memory_order_release); }

    class ScopedLock {
      public:
        explicit ScopedLock(SpinLock& lock) noexcept : lock_(lock) { lock_.lock(); }
        ~ScopedLock() { lock_.unlock(); }
        ScopedLock(const ScopedLock&) = delete;
        ScopedLock& operator=(const ScopedLock&) = delete;

      private:
        SpinLock& lock_;
    };

    class ScopedTryLock {
      public:
        explicit ScopedTryLock(SpinLock& lock) noexcept : lock_(lock), locked_(lock.tryLock()) {}
        ~ScopedTryLock() {
            if (locked_) lock_.unlock();
        }
        bool isLocked() const noexcept { return locked_; }
        ScopedTryLock(const ScopedTryLock&) = delete;
        ScopedTryLock& operator=(const ScopedTryLock&) = delete;

      private:
        SpinLock& lock_;
        bool locked_;
    };

  private:
    std::atomic_flag flag_ = ATOMIC_FLAG_INIT;
};

enum ParamID : int {
    pOsc1Wave=0, pOsc1Oct, pOsc1Semi, pOsc1Detune, pOsc1Shape, pOsc1Level,
    pOsc2Wave, pOsc2Oct, pOsc2Semi, pOsc2Detune, pOsc2Shape, pOsc2Level,
    pOscMix,
    pOsEnabled, pOsKeyFollow, pOsVinylBypass, pOsLevel, pOsPitch, pOsStart,
    pFilterMode, pFilterSlope, pCutoff, pResonance, pDrive, pKeytrack, pFilterEnvAmt,
    pAmpA, pAmpD, pAmpS, pAmpR,
    pFiltA, pFiltD, pFiltS, pFiltR,
    pLfoEnabled, pLfoWave, pLfoRate, pLfoSync, pLfoSyncDiv, pLfoDepth, pLfoDest,
    pVinylBypass, pCrackleEnabled, pCrackleGain, pWowEnabled, pWowDepth, pFlutterDepth, pFlutterRate,
    pSatEnabled, pSatDrive, pSatBias, pVinylFilterEnabled, pLowCut, pHighCut,
    pMasterVolume, pBpm, pPolyphony, pPitchBend, pModWheel,
    pOversample,
    pGlide, pSpread, pFmAmount, pNoiseLevel, pSubLevel,
    pUnisonVoices, pUnisonDetune, pSupersaw,
    pNumParams
};

struct ParamMeta { const char* id; const char* name; float def; float min; float max; };

inline constexpr ParamMeta kParamMeta[pNumParams] = {
    {"osc1_wave","Osc1 Wave",0,0,3}, {"osc1_oct","Osc1 Oct",0,-2,2}, {"osc1_semi","Osc1 Semi",0,-12,12},
    {"osc1_detune","Osc1 Detune",0,-50,50}, {"osc1_shape","Osc1 Shape",50,0,100}, {"osc1_level","Osc1 Level",85,0,100},
    {"osc2_wave","Osc2 Wave",1,0,3}, {"osc2_oct","Osc2 Oct",-1,-2,2}, {"osc2_semi","Osc2 Semi",0,-12,12},
    {"osc2_detune","Osc2 Detune",-7,-50,50}, {"osc2_shape","Osc2 Shape",42,0,100}, {"osc2_level","Osc2 Level",72,0,100},
    {"osc_mix","Osc Mix",55,0,100},
    {"os_enabled","OneShot Enabled",1,0,1}, {"os_keyfollow","OneShot KeyFollow",1,0,1}, {"os_vinyl_bypass","OneShot VinylBypass",0,0,1},
    {"os_level","OneShot Level",40,0,100}, {"os_pitch","OneShot Pitch",0,-24,24}, {"os_start","OneShot Start",0,0,100},
    {"filter_mode","Filter Mode",0,0,2}, {"filter_slope","Filter Slope",1,0,1}, {"cutoff","Cutoff",4200,20,20000},
    {"resonance","Resonance",22,0,100}, {"drive","Drive",18,0,100}, {"keytrack","Keytrack",35,0,100}, {"filter_env_amt","Filter Env Amt",58,0,100},
    {"amp_a","Amp Attack",0.01f,0.001f,5.0f}, {"amp_d","Amp Decay",0.24f,0.001f,5.0f}, {"amp_s","Amp Sustain",0.72f,0.0f,1.0f}, {"amp_r","Amp Release",0.28f,0.001f,10.0f},
    {"filt_a","Filter Attack",0.01f,0.001f,5.0f}, {"filt_d","Filter Decay",0.32f,0.001f,5.0f}, {"filt_s","Filter Sustain",0.28f,0.0f,1.0f}, {"filt_r","Filter Release",0.24f,0.001f,10.0f},
    {"lfo_enabled","LFO Enabled",1,0,1}, {"lfo_wave","LFO Wave",1,0,4}, {"lfo_rate","LFO Rate",2.8f,0.05f,20.0f},
    {"lfo_sync","LFO Sync",0,0,1}, {"lfo_sync_div","LFO Sync Div",3,0,5}, {"lfo_depth","LFO Depth",24,0,100}, {"lfo_dest","LFO Dest",0,0,3},
    {"vinyl_bypass","Vinyl Bypass",0,0,1}, {"crackle_enabled","Crackle Enabled",1,0,1}, {"crackle_gain","Crackle Gain",18,0,100},
    {"wow_enabled","WowFlutter Enabled",1,0,1}, {"wow_depth","Wow Depth",22,0,100}, {"flutter_depth","Flutter Depth",10,0,100}, {"flutter_rate","Flutter Rate",5.2f,0.1f,20.0f},
    {"sat_enabled","Sat Enabled",1,0,1}, {"sat_drive","Sat Drive",28,0,100}, {"sat_bias","Sat Bias",8,-100,100},
    {"vinyl_filter_enabled","Vinyl Filter Enabled",1,0,1}, {"low_cut","Low Cut",48,20,2000}, {"high_cut","High Cut",13500,1000,20000},
    {"master_volume","Master Volume",78,0,100}, {"bpm","BPM",128,40,240}, {"polyphony","Polyphony",8,1,16}, {"pitch_bend","Pitch Bend",0,-1,1}, {"mod_wheel","Mod Wheel",0,0,1},
    {"oversample","Oversample",0,0,2},
    {"glide","Glide",0.0f,0.0f,2.0f},
    {"spread","Spread",18.0f,0.0f,100.0f},
    {"fm_amount","FM Amount",0.0f,0.0f,100.0f},
    {"noise_level","Noise Level",0.0f,0.0f,100.0f},
    {"sub_level","Sub Level",0.0f,0.0f,100.0f},
    {"unison_voices","Unison Voices",1.0f,1.0f,7.0f},
    {"unison_detune","Unison Detune",20.0f,0.0f,100.0f},
    {"supersaw","Supersaw",0.0f,0.0f,1.0f},
};

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float midiToHz(float m) { return 440.0f * std::pow(2.0f, (m - 69.0f) / 12.0f); }

struct ADSR {
    enum Stage { Idle, Attack, Decay, Sustain, Release } stage = Idle;
    float level = 0.0f;
    void noteOn() { stage = Attack; }
    void noteOff() { if (stage != Idle) stage = Release; }
    void reset() { stage = Idle; level = 0.0f; }
    float tick(float a, float d, float s, float r, float sr) {
        a = std::max(0.0005f,a); d = std::max(0.0005f,d); r = std::max(0.0005f,r);
        switch (stage) {
            case Attack: {
                // Analog-ish convex attack: rises quickly then rounds into the peak.
                const float t = 1.0f / (a * sr);
                level += t * (1.0f + (1.0f - level) * 0.35f);
                if (level >= 1.0f) { level = 1.0f; stage = Decay; }
                break;
            }
            case Decay: {
                float target = clampf(s, 0.0f, 1.0f);
                level += (target - level) * (1.0f - std::exp(-1.0f / (d * sr)));
                if (std::fabs(level - target) < 0.0005f) { level = target; stage = Sustain; }
                break;
            }
            case Sustain: level = clampf(s, 0.0f, 1.0f); break;
            case Release:
                level += (0.0f - level) * (1.0f - std::exp(-1.0f / (r * sr)));
                if (level <= 0.0002f) { level = 0.0f; stage = Idle; }
                break;
            case Idle: default: level = 0.0f; break;
        }
        return clampf(level, 0.0f, 1.0f);
    }
    bool active() const { return stage != Idle; }
};

struct SampleBuffer {
    std::vector<float> data;
    double sampleRate = 44100.0;
    bool valid() const { return !data.empty(); }
};

struct OneShot {
    bool active = false; float phase = 0.0f; float env = 0.0f; float freq = 120.0f;
    float level = 0.0f; float age = 0.0f; float duration = 0.18f; int mode = 0;
    double samplePos = 0.0;
    double sampleStep = 1.0;
    bool useSample = false;
    std::shared_ptr<SampleBuffer> samplePtr;
    void trigger(int midi, float vel, float pitchSemis, bool keyFollow, float lvl, int sampleId,
                 std::shared_ptr<SampleBuffer> sample, float startOffset01, double engineSr) {
        active = true; phase = 0.0f; env = 1.0f; age = 0.0f; level = lvl * vel;
        const float baseMidi = keyFollow ? (float)midi : 60.0f;
        freq = midiToHz(baseMidi + pitchSemis);
        mode = (sampleId < 0 ? 0 : (sampleId % 3));
        duration = (mode == 1) ? 0.14f : (mode == 2 ? 0.04f : 0.2f);
        samplePtr = std::move(sample);
        useSample = (samplePtr && samplePtr->valid());
        samplePos = 0.0;
        sampleStep = 1.0;
        if (useSample) {
            const double baseRate = samplePtr->sampleRate > 0 ? samplePtr->sampleRate : engineSr;
            const double pitchRatio = std::pow(2.0, (double)pitchSemis / 12.0);
            sampleStep = (baseRate / engineSr) * pitchRatio;
            const double maxStart = (double)samplePtr->data.size() * 0.9;
            samplePos = jlimit(0.0, maxStart, (double)startOffset01 * maxStart);
            duration = (float)((double)samplePtr->data.size() / (baseRate * std::max(0.01, pitchRatio)));
        }
    }
    float tick(float sr) {
        if (!active) return 0.0f;
        age += 1.0f / sr;
        const auto* sample = samplePtr.get();
        if (useSample && sample && sample->valid()) {
            const int i0 = (int)samplePos;
            if (i0 >= (int)sample->data.size() - 1) { active = false; return 0.0f; }
            const int i1 = i0 + 1;
            const float frac = (float)(samplePos - (double)i0);
            const float s = sample->data[(size_t)i0] + (sample->data[(size_t)i1] - sample->data[(size_t)i0]) * frac;
            samplePos += sampleStep;
            // simple tail fade
            float tail = 1.0f;
            const int remaining = (int)sample->data.size() - i0;
            if (remaining < 256) tail = jmax(0.0f, remaining / 256.0f);
            return s * level * tail;
        }
        float out = 0.0f;
        if (mode == 0) {
            float f = std::max(35.0f, freq * (1.0f - age * 4.0f) * 0.35f);
            phase += f / sr; if (phase >= 1.0f) phase -= 1.0f;
            out = std::sin(6.2831853f * phase);
            env *= std::exp(-6.0f / sr);
        } else if (mode == 1) {
            phase += (freq * 4.0f) / sr; if (phase >= 1.0f) phase -= 1.0f;
            out = (2.0f * std::fabs(2.0f * phase - 1.0f) - 1.0f);
            env *= std::exp(-18.0f / sr);
        } else {
            phase += (freq * 1.2f) / sr; if (phase >= 1.0f) phase -= 1.0f;
            out = (phase < 0.5f ? 1.0f : -1.0f);
            env *= std::exp(-60.0f / sr);
        }
        if (age >= duration || env < 0.0002f) active = false;
        return out * env * level;
    }
};

inline float oscSample(int wave, float phase, float shape01, float phaseInc = 0.0f) {
    // Delegates to shared AnalogCore oscillator (PolyBLEP + analog shaping).
    return analog::oscSample(wave, phase, shape01, phaseInc);
}

struct MultiModeLadder {
    // 4-pole transistor-ladder style (TPT/ZDF-ish) with multimode taps and 12/24dB selection.
    float s1=0, s2=0, s3=0, s4=0;
    float g = 0.0f;      // bilinear cutoff coefficient
    float G = 0.0f;      // g/(1+g)
    float k = 0.0f;      // resonance feedback
    float drive = 1.0f;
    float fbState = 0.0f;
    float lastCut = -1.0f, lastRes = -1.0f, lastDrive = -1.0f, lastSr = -1.0f;
    void reset() { s1=s2=s3=s4=fbState=0; }

    void set(float cutoffHz, float res01, float driveAmt, float sr) {
        // Called per sample per voice; skip the tan() when nothing changed.
        if (cutoffHz == lastCut && res01 == lastRes && driveAmt == lastDrive && sr == lastSr) return;
        lastCut = cutoffHz; lastRes = res01; lastDrive = driveAmt; lastSr = sr;
        const float c = jlimit(20.0f, sr * 0.45f, cutoffHz);
        g = std::tan(kPi * c / jmax(8000.0f, sr));
        g = jlimit(0.0f, 1.95f, g);
        G = g / (1.0f + g);
        const float r = jlimit(0.0f, 0.995f, res01);
        // Slightly over 4.0 for analog self-oscillation feel when stages saturate.
        k = r * 4.5f;
        drive = 1.0f + jlimit(0.0f, 1.0f, driveAmt) * 4.0f;
    }

    inline float stageTpt(float x, float &s) {
        // Trapezoidal one-pole with OTA-style saturation in the stage.
        const float v = G * (x - s);
        float y = v + s;
        // One Newton step toward tanh-shaped stage response (circuit nonlinearity).
        const float est = y;
        const float f = est - s - G * (x - analog::fastTanh(est));
        const float df = 1.0f + G * analog::fastTanhDeriv(est);
        y = est - f / jmax(0.25f, df);
        s = y + v;
        // Keep state bounded for hostile modulation.
        if (!std::isfinite(s) || !std::isfinite(y)) { s = 0.0f; y = 0.0f; }
        return y;
    }

    float process(float in, int mode, bool slope24) {
        // mode: 0=LP,1=BP,2=HP
        const float x = analog::fastTanh(in * drive);

        // Feedback from 4-pole tap with slight asymmetry (real OTA character).
        const float fbSat = analog::fastTanh(fbState * 1.1f) + 0.015f * fbState * fbState / (1.0f + fbState * fbState);
        const float G4 = (G * G) * (G * G);
        float u = (x - k * fbSat) / (1.0f + k * G4);
        u = analog::fastTanh(u);

        const float y1 = stageTpt(u, s1);
        const float y2 = stageTpt(y1, s2);
        const float y3 = stageTpt(y2, s3);
        const float y4 = stageTpt(y3, s4);
        fbState = y4;
        if (!std::isfinite(y4)) { reset(); return 0.0f; }

        const float lp24 = y4;
        const float lp12 = y2;
        // Multimode taps from ladder nodes.
        const float hp12 = analog::fastTanh(u - 2.0f * y1 + y2);
        const float hp24 = analog::fastTanh(u - 4.0f * y1 + 6.0f * y2 - 4.0f * y3 + y4);
        const float bp12 = analog::fastTanh((y1 - y2) * 2.0f);
        const float bp24 = analog::fastTanh((y2 - y4) * 4.0f);

        float out = lp24;
        if (mode == 0) out = slope24 ? lp24 : lp12;
        else if (mode == 1) out = slope24 ? bp24 : bp12;
        else out = slope24 ? hp24 : hp12;

        // Resonance gain compensation (keeps perceived level steadier).
        const float resNorm = jlimit(0.0f, 1.0f, k / 4.5f);
        const float comp = 1.0f + resNorm * (slope24 ? 0.30f : 0.18f);
        // Bass compensation at high resonance (ladder loses low end as feedback rises).
        const float lowMix = jlimit(0.0f, 0.25f, resNorm * 0.18f);
        const float bassRestore = x * lowMix;
        return analog::fastTanh((out + bassRestore) * comp);
    }
};

// Allocation-free biquad (direct form II transposed, same topology as
// direct-form II transposed biquad). Coefficients are plain floats computed on the
// stack, so retuning a filter on the audio thread never touches the heap.
struct BiquadCoeffs {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;

    static BiquadCoeffs lowPass(double sr, double freq, double q = 0.7071067811865476) { return rbj(sr, freq, q, 0); }
    static BiquadCoeffs highPass(double sr, double freq, double q = 0.7071067811865476) { return rbj(sr, freq, q, 1); }
    static BiquadCoeffs bandPass(double sr, double freq, double q = 0.7071067811865476) { return rbj(sr, freq, q, 2); }

    static BiquadCoeffs rbj(double sr, double freq, double q, int type) {
        BiquadCoeffs c;
        freq = jlimit(1.0, sr * 0.4995, freq);
        q = jmax(0.05, q);
        const double omega = 2.0 * kPiD * freq / sr;
        const double sn = std::sin(omega), cs = std::cos(omega);
        const double alpha = sn / (2.0 * q);
        double nb0 = 1.0, nb1 = 0.0, nb2 = 0.0, a0 = 1.0, na1 = 0.0, na2 = 0.0;
        if (type == 0)      { nb0 = (1 - cs) / 2; nb1 = 1 - cs;  nb2 = (1 - cs) / 2; a0 = 1 + alpha; na1 = -2 * cs; na2 = 1 - alpha; }
        else if (type == 1) { nb0 = (1 + cs) / 2; nb1 = -(1 + cs); nb2 = (1 + cs) / 2; a0 = 1 + alpha; na1 = -2 * cs; na2 = 1 - alpha; }
        else                { nb0 = alpha;      nb1 = 0;        nb2 = -alpha;       a0 = 1 + alpha; na1 = -2 * cs; na2 = 1 - alpha; }
        c.b0 = (float)(nb0 / a0); c.b1 = (float)(nb1 / a0); c.b2 = (float)(nb2 / a0);
        c.a1 = (float)(na1 / a0); c.a2 = (float)(na2 / a0);
        return c;
    }
};

struct Biquad {
    BiquadCoeffs c;
    float z1 = 0.0f, z2 = 0.0f;
    bool hasCoeffs = false;

    void reset() { z1 = z2 = 0.0f; }
    void setCoefficients(const BiquadCoeffs& next) { c = next; hasCoeffs = true; }
    inline float process(float x) {
        const float y = c.b0 * x + z1;
        z1 = c.b1 * x - c.a1 * y + z2;
        z2 = c.b2 * x - c.a2 * y;
        return y;
    }
};

struct Voice {
    bool active = false;
    int note = -1;
    float vel = 0.0f;
    float phase1 = 0.0f, phase2 = 0.0f, phaseSub = 0.0f;
    std::array<float,7> phase1u{};
    std::array<float,7> phase2u{};
    float glideMidi = 60.0f;
    float targetMidi = 60.0f;
    analog::VoiceDrift drift;
    analog::VoiceDrift drift2; // independent drift for osc2 analog slop
    analog::Noise noise;
    float dcX1 = 0.0f, dcY1 = 0.0f;
    ADSR amp; ADSR filt;
    OneShot oneshot;
    MultiModeLadder mmLadder;
    analog::DcBlocker dc;
    analog::SlewLimiter slew;
    // Per-voice analog character (set at note-on)
    float voiceCutoffMul = 1.0f;
    float voiceGainMul = 1.0f;
    float voicePanOffset = 0.0f;
    // Soft-voice-steal fade
    float stealFade = 1.0f;
    bool stealing = false;
    // Oversampling state (2x ladder path)
    float osPrevIn = 0.0f;
    float osDn1 = 0.0f;

    void resetFilters() {
        mmLadder.reset();
    }

    void noteOn(int n, float v) { active = true; note = n; vel = v; amp.reset(); filt.reset(); amp.noteOn(); filt.noteOn(); }
    void noteOff() { amp.noteOff(); filt.noteOff(); }
    bool isActive() const { return active && (amp.active() || oneshot.active); }
};

struct ArpStepCfg {
    bool active = true;
    float velocity = 0.8f;
    int pitchOffset = 0;
    int ratchet = 1;
    float probability = 1.0f;
};

struct ArpConfig {
    bool enabled = false;
    int pattern = 0; // 0 Up,1 Down,2 Up/Down,3 Random,4 Order,5 Converge
    int rateIndex = 3; // 0..5 matching 1/4..1/32
    int octaves = 1;
    bool latch = false;
    float swing = 0.0f; // 0..100
    float gate = 70.0f;  // 0..100
    std::array<ArpStepCfg,16> steps{};
    // Chord (applied to held notes before arp ordering)
    bool chordEnabled = false;
    int chordVoicing = 0; // 0 Triad,1 7th,2 9th,3 Sus4,4 Min9,5 Open5
    int chordInversion = 0;
    ArpConfig() { for (int i=0;i<16;++i){ steps[i].active = (i%2)==0; steps[i].velocity = (i%4==0)?0.95f:0.72f; } }
};

struct FxStepCfg { float value = 0.5f; bool enabled = true; };
struct FxConfig {
    bool enabled = false;
    float macro = 0.35f;
    bool seqEnabled = true;
    int seqRateIndex = 3; // 0=1/4 1=1/8 2=1/8T 3=1/16 4=1/16T 5=1/32
    float seqAmount = 0.65f;
    std::array<FxStepCfg,16> steps{};
    // drive
    bool distOn = true; float distDrive = 0.28f; float distTone = 0.55f; float distMix = 0.35f;
    // filter
    bool filterOn = true; int filterMode = 0; float filterCutoff = 4200.0f; float filterRes = 0.18f; float filterMix = 0.45f;
    // chorus/mod
    bool chorusOn = false; float chorusRate = 0.8f; float chorusDepth = 0.35f; float chorusMix = 0.25f;
    // delay
    bool delayOn = true; bool delaySync = true; float delayMs = 280.0f; int delayDiv = 1; float delayFeedback = 0.28f; float delayMix = 0.22f;
    // reverb
    bool reverbOn = true; float reverbSize = 0.38f; float reverbDamp = 0.45f; float reverbMix = 0.18f;
    FxConfig(){ for(int i=0;i<16;++i){ steps[i].value = (i%4==0)?0.9f:((i%2==0)?0.6f:0.2f); steps[i].enabled=true; } }
};

class StereoDelay {
public:
    void prepare(double sr) {
        sampleRate = sr;
        const int n = (int)std::ceil(sr * 2.5) + 4;
        bufL.assign((size_t)n, 0.0f); bufR.assign((size_t)n, 0.0f); size=n; w=0;
        fbLpL = fbLpR = 0.0f;
    }
    void reset(){ std::fill(bufL.begin(),bufL.end(),0.0f); std::fill(bufR.begin(),bufR.end(),0.0f); w=0; fbLpL=fbLpR=0.0f; }
    float read(const std::vector<float>& b, float dSamp) const {
        float d = jlimit(1.0f, (float)size-3.0f, dSamp);
        int di=(int)d; float f=d-(float)di;
        int i0=w-di; while(i0<0) i0+=size; int i1=i0-1; if(i1<0) i1+=size;
        return b[(size_t)i0]*(1.0f-f) + b[(size_t)i1]*f;
    }
    void process(float &l, float &r, float timeMs, float feedback, float mix, bool pingPong=false) {
        if (size<=4) return;
        const float d = (float)(jlimit(1.0, (double)size-4.0, (double)timeMs*0.001*sampleRate));
        float dl = read(bufL, d);
        float dr = read(bufR, d * (pingPong ? 0.75f : 1.0f));
        const float fb = jlimit(0.0f, 0.95f, feedback);
        // Damping + soft saturation in feedback path keeps repeats warm and stable.
        fbLpL += 0.28f * (dl - fbLpL);
        fbLpR += 0.28f * (dr - fbLpR);
        float fbL = std::tanh((pingPong ? fbLpR : fbLpL) * fb * 1.15f);
        float fbR = std::tanh((pingPong ? fbLpL : fbLpR) * fb * 1.15f);
        float inL = l + fbL;
        float inR = r + fbR;
        bufL[(size_t)w] = jlimit(-4.0f,4.0f,inL);
        bufR[(size_t)w] = jlimit(-4.0f,4.0f,inR);
        w++; if (w>=size) w=0;
        l = l * (1.0f - mix) + dl * mix;
        r = r * (1.0f - mix) + dr * mix;
    }
private:
    double sampleRate=44100.0; std::vector<float> bufL,bufR; int size=0,w=0;
    float fbLpL=0.0f, fbLpR=0.0f;
};

class SimpleReverb {
public:
    void prepare(double sr) {
        sampleRate = sr;
        auto mk=[&](std::vector<float>&b,float ms){ int n=std::max(2,(int)(sr*ms*0.001)); b.assign((size_t)n,0.0f); };
        // Slightly decorrelated L/R combs + more diffusion stages for smoother tail.
        mk(cL1,29.7f); mk(cR1,31.3f); mk(cL2,37.1f); mk(cR2,41.1f); mk(cL3,43.7f); mk(cR3,47.3f); mk(cL4,53.1f); mk(cR4,59.3f);
        mk(aL1,5.0f); mk(aR1,5.3f); mk(aL2,1.7f); mk(aR2,1.9f); mk(aL3,13.1f); mk(aR3,14.7f);
        i1=i2=i3=i4=i5=i6=i7=i8=i9=i10=i11=i12=i13=i14=0; lpL=lpR=0.0f; pre=0.0f;
    }
    void reset(){ for(auto*v:{&cL1,&cR1,&cL2,&cR2,&cL3,&cR3,&cL4,&cR4,&aL1,&aR1,&aL2,&aR2,&aL3,&aR3}) std::fill(v->begin(),v->end(),0.0f); i1=i2=i3=i4=i5=i6=i7=i8=i9=i10=i11=i12=i13=i14=0; lpL=lpR=0.0f; pre=0.0f; }
    inline float comb(std::vector<float>&b,int&idx,float in,float fb,float damp,float&lp){
        float y=b[(size_t)idx]; lp += damp*(y-lp); b[(size_t)idx]=in + lp*fb; idx++; if(idx>=(int)b.size()) idx=0; return y;
    }
    inline float allp(std::vector<float>&b,int&idx,float in,float g){
        float y=b[(size_t)idx]; float out = -g*in + y; b[(size_t)idx]=in + g*out; idx++; if(idx>=(int)b.size()) idx=0; return out;
    }
    void process(float &l,float &r,float size,float damp,float mix){
        // Small pre-diffusion smoothing to avoid metallic front edge.
        pre += 0.18f * (((l+r)*0.5f) - pre);
        const float in = pre;
        const float sz = jlimit(0.0f,1.0f,size);
        const float fb = 0.72f + sz*0.24f;
        const float d = 0.12f + jlimit(0.0f,1.0f,damp)*0.78f;
        float wetL = comb(cL1,i1,in,fb,d,lpL) + comb(cL2,i2,in,fb,d,lpL) + comb(cL3,i3,in,fb,d,lpL) + comb(cL4,i4,in,fb*0.98f,d,lpL);
        float wetR = comb(cR1,i5,in,fb,d,lpR) + comb(cR2,i6,in,fb,d,lpR) + comb(cR3,i7,in,fb,d,lpR) + comb(cR4,i8,in,fb*0.98f,d,lpR);
        wetL = allp(aL3,i13, allp(aL2,i11, allp(aL1,i9,  wetL, 0.5f), 0.5f), 0.45f);
        wetR = allp(aR3,i14, allp(aR2,i12, allp(aR1,i10, wetR, 0.5f), 0.5f), 0.45f);
        // Gentle stereo widening + level control.
        const float w = 0.12f + sz * 0.18f;
        float outL = wetL * (1.0f + w) - wetR * w;
        float outR = wetR * (1.0f + w) - wetL * w;
        outL *= 0.18f; outR *= 0.18f;
        const float m = jlimit(0.0f,1.0f,mix);
        l = l*(1.0f - m*0.35f) + outL*m;
        r = r*(1.0f - m*0.35f) + outR*m;
    }
private:
    double sampleRate=44100.0;
    std::vector<float> cL1,cR1,cL2,cR2,cL3,cR3,cL4,cR4,aL1,aR1,aL2,aR2,aL3,aR3;
    int i1=0,i2=0,i3=0,i4=0,i5=0,i6=0,i7=0,i8=0,i9=0,i10=0,i11=0,i12=0,i13=0,i14=0;
    float lpL=0,lpR=0,pre=0.0f;
};

class PerryDSP {
public:
    static constexpr int kMaxVoices = 16;
    std::array<Voice, kMaxVoices> voices{};

    struct UiNoteCmd { uint8_t type = 0; uint8_t note = 0; uint8_t vel = 0; }; // 1=on,2=off,3=allOff,4=inputOn,5=inputOff
    static constexpr int kUiCmdCap = 256;
    std::array<UiNoteCmd, kUiCmdCap> uiCmds{};
    std::atomic<int> uiCmdWrite {0};
    std::atomic<int> uiCmdRead {0};

    void enqueueUiNoteOn(int note, float vel) { enqueueUiCmd(1, note, (int)jlimit(1,127,(int)std::round(vel*127.0f))); }
    void enqueueUiNoteOff(int note) { enqueueUiCmd(2, note, 0); }
    void enqueueUiAllNotesOff() { enqueueUiCmd(3, 0, 0); }
    void enqueueUiInputNoteOn(int note, float vel) { enqueueUiCmd(4, note, (int)jlimit(1,127,(int)std::round(vel*127.0f))); }
    void enqueueUiInputNoteOff(int note) { enqueueUiCmd(5, note, 0); }
    void enqueueUiCmd(uint8_t type, int note, int vel) {
        const int w = uiCmdWrite.load(std::memory_order_relaxed);
        const int next = (w + 1) % kUiCmdCap;
        if (next == uiCmdRead.load(std::memory_order_acquire)) return; // drop if full
        uiCmds[(size_t)w] = UiNoteCmd{type, (uint8_t)jlimit(0,127,note), (uint8_t)jlimit(0,127,vel)};
        uiCmdWrite.store(next, std::memory_order_release);
    }
    void drainUiCommands() {
        while (true) {
            const int r = uiCmdRead.load(std::memory_order_relaxed);
            if (r == uiCmdWrite.load(std::memory_order_acquire)) break;
            const auto cmd = uiCmds[(size_t)r];
            uiCmdRead.store((r + 1) % kUiCmdCap, std::memory_order_release);
            if (cmd.type == 1) noteOnInternal(cmd.note, cmd.vel / 127.0f);
            else if (cmd.type == 2) noteOffInternal(cmd.note);
            else if (cmd.type == 3) { arpReleaseAll(); allNotesOffInternal(); }
            else if (cmd.type == 4) handleInputNoteOn(cmd.note, cmd.vel / 127.0f);
            else if (cmd.type == 5) handleInputNoteOff(cmd.note);
        }
    }
    double sampleRate = 44100.0;
    std::array<float, pNumParams> p{};

    // global
    analog::OutputStage outL, outR;
    analog::DcBlocker dcL, dcR;
    Biquad lowCutL, lowCutR, highCutL, highCutR;

    // User samples (protected for message/audio thread access)
    mutable SpinLock sampleLock;
    std::shared_ptr<SampleBuffer> oneShotSample = std::make_shared<SampleBuffer>();
    std::shared_ptr<SampleBuffer> crackleSample = std::make_shared<SampleBuffer>();
    std::atomic<double> cracklePos {0.0};

    std::shared_ptr<SampleBuffer> getOneShotSample() { const SpinLock::ScopedLock sl(sampleLock); return oneShotSample; }
    std::shared_ptr<SampleBuffer> getCrackleSample() { const SpinLock::ScopedLock sl(sampleLock); return crackleSample; }

    // Audio-thread accessors: never spin behind the message thread. On a missed
    // try-lock we keep using the last successfully snapshotted buffer.
    std::shared_ptr<SampleBuffer> oneShotAudio = oneShotSample;
    std::shared_ptr<SampleBuffer> crackleAudio = crackleSample;

    // Retired sample buffers: the audio thread moves shared_ptrs here instead of
    // releasing the last reference (which would free memory in the callback).
    // The message thread drains the bin via drainRetiredSamples().
    static constexpr int kRetireCap = 128;
    std::array<std::shared_ptr<SampleBuffer>, kRetireCap> retireBin {};
    std::atomic<int> retireWrite {0};
    std::atomic<int> retireRead {0};

    void retireSample(std::shared_ptr<SampleBuffer>&& s) {
        if (!s) return;
        const int w = retireWrite.load(std::memory_order_relaxed);
        const int r = retireRead.load(std::memory_order_acquire);
        if (w - r >= kRetireCap) return; // bin full: rare fallback to a normal release
        retireBin[(size_t)(w % kRetireCap)] = std::move(s);
        retireWrite.store(w + 1, std::memory_order_release);
    }

    // Message thread only.
    void drainRetiredSamples() {
        int r = retireRead.load(std::memory_order_relaxed);
        const int w = retireWrite.load(std::memory_order_acquire);
        while (r < w) {
            retireBin[(size_t)(r % kRetireCap)].reset();
            ++r;
        }
        retireRead.store(r, std::memory_order_release);
    }

    // Clears voices, sequencers and effect state (host reset / transport jump).
    void reset() {
        for (auto& v : voices) {
            retireSample(std::move(v.oneshot.samplePtr));
            v = Voice{};
        }
        heldNotes.clear();
        scheduledNoteOffs.clear();
        pendingTriggers.clear();
        arpStepIndex = 0; arpNoteCursor = 0; arpHasPpq = false; arpFallbackSamples = 0.0;
        fxDelayLr.reset(); fxReverb.reset();
        std::fill(fxChorusBufL.begin(), fxChorusBufL.end(), 0.0f);
        std::fill(fxChorusBufR.begin(), fxChorusBufR.end(), 0.0f);
        std::fill(delayL.begin(), delayL.end(), 0.0f);
        std::fill(delayR.begin(), delayR.end(), 0.0f);
        delayWrite = 0; fxChorusW = 0;
        lowCutL.reset(); lowCutR.reset(); highCutL.reset(); highCutR.reset();
        fxFilterL.reset(); fxFilterR.reset(); fxToneL.reset(); fxToneR.reset();
    }

    std::shared_ptr<SampleBuffer> getOneShotSampleAudio() {
        const SpinLock::ScopedTryLock sl(sampleLock);
        if (sl.isLocked() && oneShotAudio != oneShotSample) {
            auto old = std::move(oneShotAudio);
            oneShotAudio = oneShotSample;
            retireSample(std::move(old));
        }
        return oneShotAudio;
    }
    std::shared_ptr<SampleBuffer> getCrackleSampleAudio() {
        const SpinLock::ScopedTryLock sl(sampleLock);
        if (sl.isLocked() && crackleAudio != crackleSample) {
            auto old = std::move(crackleAudio);
            crackleAudio = crackleSample;
            retireSample(std::move(old));
        }
        return crackleAudio;
    }

    // wow/flutter delay line (stereo)
    std::vector<float> delayL, delayR;
    int delaySize = 1;
    int delayWrite = 0;
    float wowDelaySmL = 0.012f;
    float wowDelaySmR = 0.012f;
    float wowMix = 0.0f; // smoothed bypass

    uint32_t rng = 1234567u;
    float wowPhase = 0.0f;
    float flutterPhase = 0.0f;
    float lfoPhase = 0.0f;
    float noiseLP = 0.0f;      // legacy name: S&H held target
    float lfoOut = 0.0f;       // smoothed LFO output (analog slew)

    // Host-transport-synced arp scheduler (C++ engine; UI is editor)
    ArpConfig arpCfg;
    mutable SpinLock arpLock;
    ArpConfig arpAudio; // audio-thread snapshot (never blocks on the message thread)
    std::vector<int> heldNotes;
    int arpStepIndex = 0;
    int arpNoteCursor = 0;
    double arpNextPpq = 0.0;
    bool arpHasPpq = false;
    double arpFallbackSamples = 0.0;
    bool hostPlaying = false;
    bool hostHasPpq = false;
    double hostPpq = 0.0;
    double hostBpm = 120.0;
    std::atomic<int> currentArpStep {0};
    struct ScheduledNoteOff { int note; double samplesLeft; };
    std::vector<ScheduledNoteOff> scheduledNoteOffs;
    struct PendingTrigger { int note; float vel; double samplesUntil; double gateSamples; };
    std::vector<PendingTrigger> pendingTriggers;
    // Preallocated scratch so the arp never allocates on the audio thread.
    std::vector<int> arpPoolScratch;
    std::vector<int> arpPoolScratchB;

    // Overlay-inspired FX rack (Delay / Modulator / Reverb + drive/filter/chorus)
    FxConfig fx;
    FxConfig fxAudio; // audio-thread snapshot (never blocks on the message thread)
    mutable SpinLock fxLock;
    StereoDelay fxDelayLr;
    SimpleReverb fxReverb;
    Biquad fxFilterL, fxFilterR, fxToneL, fxToneR;
    float fxChorusPhase = 0.0f;
    std::vector<float> fxChorusBufL, fxChorusBufR;
    int fxChorusSize=1, fxChorusW=0;
    std::atomic<int> fxSeqStep {0};
    double fxSeqSamples = 0.0;
    double fxSeqNextPpq = 0.0;
    bool fxSeqHasPpq = false;
    std::atomic<float> fxMacroCurrent {0.35f};
    // Cached coefficient state so we don't allocate a new IIR design per block.
    float lastLowCutHz = -1.0f, lastHighCutHz = -1.0f;
    float lastFxToneHz = -1.0f, lastFxFilterCut = -1.0f, lastFxFilterQ = -1.0f;
    int lastFxFilterMode = -1;

    PerryDSP() {
        for (int i=0;i<pNumParams;++i) p[i] = kParamMeta[i].def;
    }

    void prepare(double sr) {
        sampleRate = sr;
        const float fs = (float)sr;
        outL.reset(); outR.reset();
        outL.prepare(fs, 20.0f, 16000.0f);
        outR.prepare(fs, 20.0f, 16000.0f);
        outL.setNoise(-110.0f, -95.0f);
        outR.setNoise(-110.0f, -95.0f);
        dcL.prepare(fs, 10.0f); dcR.prepare(fs, 10.0f);

        delaySize = std::max(2, (int)std::ceil(sr * 0.05)); // 50ms max
        delayL.assign((size_t)delaySize, 0.0f);
        delayR.assign((size_t)delaySize, 0.0f);
        delayWrite = 0;
        wowDelaySmL = 0.012f; wowDelaySmR = 0.012f; wowMix = 0.0f;
        lfoPhase = 0.0f; noiseLP = 0.0f; lfoOut = 0.0f;

        // Arp scheduler state + scratch buffers are preallocated so the audio
        // thread never touches the heap while sequencing.
        heldNotes.clear(); scheduledNoteOffs.clear(); pendingTriggers.clear();
        arpPoolScratch.clear(); arpPoolScratchB.clear();
        heldNotes.reserve(128);
        scheduledNoteOffs.reserve(256);
        pendingTriggers.reserve(128);
        arpPoolScratch.reserve(8192);
        arpPoolScratchB.reserve(8192);
        arpStepIndex = 0; arpNoteCursor = 0; arpHasPpq = false; arpFallbackSamples = 0.0;
        currentArpStep.store(0, std::memory_order_relaxed);
        arpAudio = arpCfg;

        for (size_t vi = 0; vi < voices.size(); ++vi) {
            auto &v = voices[vi];
            v = Voice{};
            // Free-running analog oscillators: randomize start phases so voices/oscillators
            // are not phase-locked (real VCOs are never perfectly aligned).
            const uint32_t seed = 0xA341316Cu ^ (uint32_t)(vi * 0x9E3779B9u);
            v.noise.seed(seed);
            v.phase1 = v.noise.white() * 0.5f + 0.5f;
            v.phase2 = v.noise.white() * 0.5f + 0.5f;
            v.phaseSub = v.noise.white() * 0.5f + 0.5f;
            for (int pi = 0; pi < 7; ++pi) { v.phase1u[(size_t)pi] = v.noise.white() * 0.5f + 0.5f; v.phase2u[(size_t)pi] = v.noise.white() * 0.5f + 0.5f; }
            v.drift.seed(seed ^ 0x51ED270Bu, 3.5f);
            v.drift2.seed(seed ^ 0xC3A5C85Cu, 2.8f);
            v.dc.prepare(fs, 10.0f);
            v.slew.setRates(20000.0f, 20000.0f);
            v.resetFilters();
            v.active=false;
        }
        fxDelayLr.prepare(sr);
        fxReverb.prepare(sr);
        lowCutL.reset(); lowCutR.reset(); highCutL.reset(); highCutR.reset();
        fxFilterL.reset(); fxFilterR.reset(); fxToneL.reset(); fxToneR.reset();
        fxChorusSize = std::max(2, (int)std::ceil(sr * 0.05));
        fxChorusBufL.assign((size_t)fxChorusSize,0.0f); fxChorusBufR.assign((size_t)fxChorusSize,0.0f); fxChorusW=0; fxChorusPhase=0.0f;
        fxSeqStep.store(0, std::memory_order_relaxed); fxSeqSamples=0.0; fxSeqNextPpq=0.0; fxSeqHasPpq=false;
        fxMacroCurrent.store(fx.macro, std::memory_order_relaxed);
        fxAudio = fx;
        lastLowCutHz = lastHighCutHz = -1.0f;
        lastFxToneHz = lastFxFilterCut = lastFxFilterQ = -1.0f;
        lastFxFilterMode = -1;
        updateFilters();
    }

    void setParam(int id, float value) { if (id>=0 && id<pNumParams) p[id]=value; }
    float getParam(int id) const { return (id>=0 && id<pNumParams)?p[id]:0.0f; }

    void setOneShotSample(const std::vector<float>& data, double sr) {
        auto next = std::make_shared<SampleBuffer>();
        next->data = data;
        next->sampleRate = sr;
        const SpinLock::ScopedLock sl(sampleLock);
        oneShotSample = next;
    }
    void clearOneShotSample() { const SpinLock::ScopedLock sl(sampleLock); oneShotSample = std::make_shared<SampleBuffer>(); }
    void setCrackleSample(const std::vector<float>& data, double sr) {
        auto next = std::make_shared<SampleBuffer>();
        next->data = data;
        next->sampleRate = sr;
        const SpinLock::ScopedLock sl(sampleLock);
        crackleSample = next;
        cracklePos.store(0.0);
    }
    void clearCrackleSample() { const SpinLock::ScopedLock sl(sampleLock); crackleSample = std::make_shared<SampleBuffer>(); cracklePos = 0.0; }

    void updateFilters() {
        float lc = clampf(p[pLowCut], 20.0f, 2000.0f);
        float hc = clampf(p[pHighCut], 1000.0f, 20000.0f);
        // Keep both filters inside Nyquist even at low host sample rates.
        const float nyq = (float)sampleRate * 0.45f;
        hc = clampf(hc, 100.0f, nyq);
        lc = clampf(lc, 20.0f, jmax(20.0f, hc * 0.95f));
        if (std::fabs(lc - lastLowCutHz) < 0.01f && std::fabs(hc - lastHighCutHz) < 0.01f)
            return;
        lastLowCutHz = lc; lastHighCutHz = hc;
        const auto lcCoeffs = BiquadCoeffs::highPass(sampleRate, lc);
        const auto hcCoeffs = BiquadCoeffs::lowPass(sampleRate, hc);
        lowCutL.setCoefficients(lcCoeffs); lowCutR.setCoefficients(lcCoeffs);
        highCutL.setCoefficients(hcCoeffs); highCutR.setCoefficients(hcCoeffs);
    }

    float rand01() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (rng & 0xFFFFFF) / float(0xFFFFFF); }

    Voice* allocVoice(int note, Voice* preferred = nullptr) {
        for (auto &v: voices) if (v.active && v.note == note) return &v;
        // Reuse the voice already marked for stealing so its fade state and
        // the new note live on the same voice.
        if (preferred != nullptr && preferred->active) return preferred;
        for (auto &v: voices) if (!v.isActive()) {
            retireSample(std::move(v.oneshot.samplePtr));
            v = Voice{}; v.resetFilters(); v.dc.prepare((float)sampleRate,10.0f); v.slew.setRates(20000,20000); return &v;
        }
        // No free voice: steal the first active one.
        for (auto &v: voices) if (v.active) { v.noteOff(); return &v; }
        return &voices[0];
    }

    float lastNoteMidi = 60.0f;

    void noteOn(int note, float vel) { noteOnInternal(note, vel); }

    void noteOnInternal(int note, float vel) {
        int poly = (int)clampf(p[pPolyphony],1,16);
        int activeCount = 0; for (auto &v: voices) if (v.isActive()) activeCount++;
        Voice* victim = nullptr;
        if (activeCount >= poly) {
            // Prefer stealing the quietest releasing voice, then the first active.
            for (auto &v: voices) {
                if (v.active && v.amp.stage == ADSR::Release) {
                    if (!victim || v.amp.level < victim->amp.level) victim = &v;
                }
            }
            if (!victim) {
                for (auto &v: voices) { if (v.isActive()) { victim = &v; break; } }
            }
            if (victim) {
                // Soft steal: fast fade-out to avoid click/pop (no hard cut).
                victim->noteOff();
                victim->stealing = true;
                victim->stealFade = jmin(victim->stealFade, 1.0f);
                // If already nearly silent, reclaim immediately.
                if (victim->amp.level < 0.001f) { victim->active = false; victim->oneshot.active = false; victim->stealing = false; victim->stealFade = 1.0f; }
            }
        }
        Voice* v = allocVoice(note, victim);
        if (!v) return;
        // Preserve free-running oscillator phases for analog realism (real VCOs
        // don't hard-reset phase on every key press).
        const float keepPhase1 = v->phase1;
        const float keepPhase2 = v->phase2;
        const float keepPhaseSub = v->phaseSub;
        auto keepPhase1u = v->phase1u;
        auto keepPhase2u = v->phase2u;
        // Soft steal / retrigger: keep the old amplitude and filter state so the
        // new note does not jump from the victim's level to zero (audible click).
        const float carryAmp = v->amp.level;
        const float carryFilt = v->filt.level;
        const auto carryLadder = v->mmLadder;
        retireSample(std::move(v->oneshot.samplePtr));
        *v = Voice{};
        v->mmLadder = carryLadder;
        v->phase1 = keepPhase1;
        v->phase2 = keepPhase2;
        v->phaseSub = keepPhaseSub;
        v->phase1u = keepPhase1u;
        v->phase2u = keepPhase2u;
        v->dc.prepare((float)sampleRate, 10.0f);
        v->slew.setRates(20000.0f, 20000.0f);
        v->noteOn(note, clampf(vel,0.0f,1.0f));
        // noteOn() resets the envelopes, so continue from the previous level
        // afterwards: the new note must not jump from the old amplitude to 0.
        v->amp.level = carryAmp;
        v->filt.level = carryFilt;
        const float glide = jlimit(0.0f, 2.0f, p[pGlide]);
        bool anyHeld = false;
        for (const auto &vv : voices) { if (vv.isActive() && vv.note != note) { anyHeld = true; break; } }
        v->targetMidi = (float)note;
        v->glideMidi = (glide > 0.001f && anyHeld) ? lastNoteMidi : (float)note;
        lastNoteMidi = (float)note;
        // Analog circuitry authenticity: per-voice drift/variance (shared core)
        const uint32_t seed = (uint32_t)(note * 2654435761u) ^ (uint32_t)(activeCount * 1013904223u) ^ 0x9E3779B9u;
        v->drift.seed(seed, 3.5f);
        v->drift2.seed(seed ^ 0x7F4A7C15u, 2.8f);
        v->noise.seed(seed ^ 0xA5A5A5A5u);
        // Per-voice analog variation (subtle component tolerances)
        auto rndSigned = [&]() { return v->noise.white(); }; // -1..1
        v->voiceCutoffMul = jlimit(0.92f, 1.08f, 1.0f + rndSigned() * 0.06f);
        v->voiceGainMul   = jlimit(0.90f, 1.10f, 1.0f + rndSigned() * 0.07f);
        v->voicePanOffset = jlimit(-0.12f, 0.12f, rndSigned() * 0.10f);
        v->stealFade = 1.0f;
        v->stealing = false;
        v->osPrevIn = 0.0f;
        v->osDn1 = 0.0f;
        if (p[pOsEnabled] > 0.5f && p[pOsLevel] > 0.5f) {
            auto osSample = getOneShotSampleAudio();
            int sid = osSample->valid() ? -1 : 0;
            v->oneshot.trigger(note, vel, p[pOsPitch], p[pOsKeyFollow] > 0.5f, p[pOsLevel]/100.0f, sid,
                               osSample,
                               clampf(p[pOsStart]/100.0f, 0.0f, 1.0f), sampleRate);
        }
    }

    void noteOff(int note) { noteOffInternal(note); }

    void noteOffInternal(int note) {
        for (auto &v: voices) if (v.active && v.note == note) v.noteOff();
    }

    void allNotesOff() { allNotesOffInternal(); }
    void allNotesOffInternal() { for (auto &v: voices) { v.noteOff(); v.oneshot.active=false; } scheduledNoteOffs.clear(); pendingTriggers.clear(); heldNotes.clear(); }

    void setArpConfig(const ArpConfig& cfg) {
        const SpinLock::ScopedLock sl(arpLock);
        arpCfg = cfg;
    }

    ArpConfig getArpConfigCopy() const {
        const SpinLock::ScopedLock sl(arpLock);
        return arpCfg;
    }

    // Audio-thread snapshots: try-lock so the audio thread never spins behind
    // the message thread. A missed update is picked up on the next block.
    void refreshArpSnapshot() {
        const SpinLock::ScopedTryLock sl(arpLock);
        if (sl.isLocked()) arpAudio = arpCfg;
    }
    void refreshFxSnapshot() {
        const SpinLock::ScopedTryLock sl(fxLock);
        if (sl.isLocked()) fxAudio = fx;
    }

    void setHostTransport(bool playing, bool hasPpq, double ppq, double bpm) {
        hostPlaying = playing;
        hostHasPpq = hasPpq;
        hostPpq = ppq;
        hostBpm = bpm > 0 ? bpm : hostBpm;
    }

    void noteOnInput(int note, float vel) {
        // Called from message thread (WebView). Queue for audio thread.
        enqueueUiInputNoteOn(note, vel);
    }

    void noteOffInput(int note) {
        // Called from message thread (WebView). Queue for audio thread.
        enqueueUiInputNoteOff(note);
    }

    void handleInputNoteOn(int note, float vel) {
        refreshArpSnapshot();
        if (arpAudio.enabled) {
            if (std::find(heldNotes.begin(), heldNotes.end(), note) == heldNotes.end()
                && heldNotes.size() < heldNotes.capacity())
                heldNotes.push_back(note);
            if (heldNotes.size() == 1) {
                // fresh start when first note arrives
                arpStepIndex = 0;
                arpNoteCursor = 0;
                arpHasPpq = false;
                arpFallbackSamples = 0.0;
                scheduledNoteOffs.clear();
                pendingTriggers.clear();
            }
            return;
        }
        noteOnInternal(note, vel);
    }

    void handleInputNoteOff(int note) {
        refreshArpSnapshot();
        if (arpAudio.enabled) {
            heldNotes.erase(std::remove(heldNotes.begin(), heldNotes.end(), note), heldNotes.end());
            if (heldNotes.empty()) arpReleaseAll();
            return;
        }
        noteOffInternal(note);
    }

    void arpReleaseAll() {
        heldNotes.clear();
        for (auto &s : scheduledNoteOffs) noteOffInternal(s.note);
        scheduledNoteOffs.clear();
        pendingTriggers.clear();
        arpStepIndex = 0; arpNoteCursor = 0; arpHasPpq = false; arpFallbackSamples = 0.0;
        currentArpStep.store(0, std::memory_order_relaxed);
    }

    static float arpRateBeats(int idx) {
        static const float b[6] = {1.f,0.5f,1.f/3.f,0.25f,1.f/6.f,0.125f};
        return b[jlimit(0,5,idx)];
    }

    static int chordIntervalsInto(int voicing, int* out) {
        switch (voicing) {
            case 1: out[0]=0; out[1]=4; out[2]=7; out[3]=10; return 4;          // 7th
            case 2: out[0]=0; out[1]=4; out[2]=7; out[3]=10; out[4]=14; return 5; // 9th
            case 3: out[0]=0; out[1]=5; out[2]=7; out[3]=12; return 4;          // Sus4
            case 4: out[0]=0; out[1]=3; out[2]=7; out[3]=10; out[4]=14; return 5; // Min9
            case 5: out[0]=0; out[1]=7; out[2]=12; out[3]=19; return 4;         // Open5
            default: out[0]=0; out[1]=4; out[2]=7; return 3;                    // Triad
        }
    }

    // Writes the expanded chord into caller-provided storage (no allocation).
    int expandChordNoteInto(int root, const ArpConfig& cfg, int* out) const {
        if (!cfg.chordEnabled) { out[0] = root; return 1; }
        const int n = chordIntervalsInto(cfg.chordVoicing, out);
        const int inv = cfg.chordInversion;
        if (inv > 0) { for (int i = 0; i < inv && i < n; ++i) out[i] += 12; }
        else if (inv < 0) { for (int i = 0; i < -inv && i < n; ++i) out[n - 1 - i] -= 12; }
        std::sort(out, out + n);
        for (int i = 0; i < n; ++i) out[i] += root;
        return n;
    }

    // Builds the arp pool in preallocated storage; never allocates once prepared.
    void buildArpPoolInto(const ArpConfig& cfg, std::vector<int>& pool) {
        pool.clear();
        int base[640]; int baseN = 0;
        for (int n : heldNotes) {
            int ex[5];
            const int en = expandChordNoteInto(n, cfg, ex);
            for (int i = 0; i < en; ++i) {
                const int v = ex[i];
                bool found = false;
                for (int j = 0; j < baseN; ++j) if (base[j] == v) { found = true; break; }
                if (!found && baseN < (int) (sizeof(base) / sizeof(base[0]))) base[baseN++] = v;
            }
        }
        std::sort(base, base + baseN);
        baseN = (int) (std::unique(base, base + baseN) - base);
        const int octs = jlimit(1, 4, cfg.octaves);
        for (int o = 0; o < octs; ++o)
            for (int i = 0; i < baseN; ++i) pool.push_back(base[i] + o * 12);
        std::sort(pool.begin(), pool.end());
        if (cfg.pattern == 1) std::reverse(pool.begin(), pool.end());
        else if (cfg.pattern == 2 && pool.size() > 1) {
            const size_t orig = pool.size();
            for (size_t i = orig - 1; i-- > 1; ) pool.push_back(pool[i]);
        } else if (cfg.pattern == 5) { // Converge
            arpPoolScratchB.clear();
            size_t l = 0, r = pool.empty() ? 0 : pool.size() - 1;
            while (!pool.empty() && l <= r) {
                arpPoolScratchB.push_back(pool[l++]);
                if (l <= r) arpPoolScratchB.push_back(pool[r--]);
            }
            pool.swap(arpPoolScratchB);
        } else if (cfg.pattern == 4) {
            // Order: keep insertion-ish order by heldNotes then octaves
            pool.clear();
            for (int o = 0; o < octs; ++o) for (int n : heldNotes) {
                int ex[5];
                const int en = expandChordNoteInto(n, cfg, ex);
                for (int i = 0; i < en; ++i) pool.push_back(ex[i] + o * 12);
            }
        }
    }

    void triggerArpNote(int midi, float vel, double gateSamples) {
        noteOn(midi, jlimit(0.01f, 1.0f, vel));
        if (scheduledNoteOffs.size() < scheduledNoteOffs.capacity())
            scheduledNoteOffs.push_back({ midi, std::max(64.0, gateSamples) });
    }

    void processArpBlock(int numSamples) {
        const ArpConfig &cfg = arpAudio;
        if (!cfg.enabled) {
            // If arp was turned off, make sure we don't leave stale scheduler state around.
            if (!heldNotes.empty() || !scheduledNoteOffs.empty() || !pendingTriggers.empty())
                arpReleaseAll();
            return;
        }

        // Tick note-offs (in-place compaction: no audio-thread allocation).
        {
            size_t w = 0;
            for (size_t i = 0; i < scheduledNoteOffs.size(); ++i) {
                auto &s = scheduledNoteOffs[i];
                s.samplesLeft -= (double) numSamples;
                if (s.samplesLeft <= 0.0) noteOffInternal(s.note);
                else scheduledNoteOffs[w++] = s;
            }
            scheduledNoteOffs.resize(w);
        }
        // Tick pending triggers (ratchets), same in-place approach.
        if (!pendingTriggers.empty()) {
            const size_t count = pendingTriggers.size();
            size_t w = 0;
            for (size_t i = 0; i < count; ++i) {
                auto t = pendingTriggers[i];
                t.samplesUntil -= (double) numSamples;
                if (t.samplesUntil <= 0.0) triggerArpNote(t.note, t.vel, t.gateSamples);
                else pendingTriggers[w++] = t;
            }
            pendingTriggers.resize(w);
        }

        const double sr = sampleRate;
        const double bpm = jmax(1.0, hostBpm > 0.0 ? hostBpm : (double)p[pBpm]);
        const double stepBeats = (double) arpRateBeats(cfg.rateIndex);
        const double swing = jlimit(0.0, 0.45, (double)cfg.swing / 100.0 * 0.45);

        auto fireStep = [&](double durSamples) {
            buildArpPoolInto(cfg, arpPoolScratch);
            const auto &pool = arpPoolScratch;
            const int stepIdx = arpStepIndex % 16;
            currentArpStep.store(stepIdx, std::memory_order_relaxed);
            arpStepIndex = (stepIdx + 1) % 16;
            if (pool.empty()) return;
            const auto &step = cfg.steps[(size_t)stepIdx];
            if (!step.active) return;
            if (step.probability < 1.0f && rand01() > step.probability) return;
            int idx = 0;
            if (cfg.pattern == 3) idx = jlimit(0, (int)pool.size()-1, (int)(rand01() * (float)pool.size()));
            else { idx = arpNoteCursor % (int)pool.size(); arpNoteCursor = (arpNoteCursor + 1) % jmax(1, (int)pool.size()); }
            const int note = pool[(size_t)idx] + step.pitchOffset;
            const int ratchet = jlimit(1, 4, step.ratchet);
            const double gateSamples = durSamples * (double)jlimit(0.05f, 1.0f, cfg.gate / 100.0f) / (double)ratchet;
            for (int r = 0; r < ratchet; ++r) {
                const double when = (durSamples * (double)r) / (double)ratchet;
                if (r == 0) triggerArpNote(note, step.velocity, gateSamples);
                else if (pendingTriggers.size() < pendingTriggers.capacity())
                    pendingTriggers.push_back({ note, step.velocity, when, gateSamples });
            }
        };

        if (hostHasPpq && hostPlaying) {
            // Host transport synced (PPQ). Keeps pattern locked to DAW timeline.
            if (!arpHasPpq) { arpNextPpq = std::floor(hostPpq / stepBeats) * stepBeats; arpHasPpq = true; }
            if (hostPpq + stepBeats * 4.0 < arpNextPpq) { arpNextPpq = std::floor(hostPpq / stepBeats) * stepBeats; arpStepIndex = 0; arpNoteCursor = 0; }
            int guard = 0;
            while (hostPpq + 1e-9 >= arpNextPpq && guard++ < 8) {
                const int swingIdx = arpStepIndex % 16;
                double durBeats = stepBeats;
                if (swing > 0.0001) durBeats = stepBeats * (((swingIdx % 2) == 0) ? (1.0 + swing) : (1.0 - swing));
                const double durSamples = (60.0 / bpm) * durBeats * sr;
                fireStep(durSamples);
                arpNextPpq += durBeats;
            }
        } else {
            // Free-running clock whenever the transport isn't rolling (stopped DAW
            // or standalone), so the arp still plays from held notes.
            if (arpHasPpq) { arpHasPpq = false; arpFallbackSamples = 0.0; }
            arpFallbackSamples -= (double) numSamples;
            int guard = 0;
            while (arpFallbackSamples <= 0.0 && guard++ < 8) {
                const int swingIdx = arpStepIndex % 16;
                double durBeats = stepBeats;
                if (swing > 0.0001) durBeats = stepBeats * (((swingIdx % 2) == 0) ? (1.0 + swing) : (1.0 - swing));
                const double durSamples = (60.0 / bpm) * durBeats * sr;
                arpFallbackSamples += durSamples;
                fireStep(durSamples);
            }
        }
    }

    void setFxConfig(const FxConfig& cfg) { const SpinLock::ScopedLock sl(fxLock); fx = cfg; }
    FxConfig getFxConfigCopy() const { const SpinLock::ScopedLock sl(fxLock); return fx; }
    float currentFxMacro() const { return fxMacroCurrent.load(std::memory_order_relaxed); }
    int currentFxStep() const { return fxSeqStep.load(std::memory_order_relaxed) % 16; }

    static float fxDivBeats(int idx){ static const float b[6]={1.f,0.5f,1.f/3.f,0.25f,1.f/6.f,0.125f}; return b[jlimit(0,5,idx)]; }

    void processFxMacro(int numSamples) {
        if (!fxAudio.enabled || !fxAudio.seqEnabled) {
            fxMacroCurrent.store(jlimit(0.0f,1.0f,fxAudio.macro), std::memory_order_relaxed);
            return;
        }
        const double bpm = jmax(1.0, hostBpm > 0.0 ? hostBpm : (double)p[pBpm]);
        const double stepBeats = (double)fxDivBeats(fxAudio.seqRateIndex);
        int step = fxSeqStep.load(std::memory_order_relaxed);
        auto advanceStep = [&](){ step = (step + 1) % 16; };
        if (hostHasPpq && hostPlaying) {
            if (!fxSeqHasPpq) { fxSeqNextPpq = std::floor(hostPpq / stepBeats) * stepBeats; fxSeqHasPpq = true; }
            if (hostPpq + stepBeats * 4.0 < fxSeqNextPpq) { fxSeqNextPpq = std::floor(hostPpq / stepBeats) * stepBeats; step = 0; }
            int guard=0;
            while (hostPpq + 1e-9 >= fxSeqNextPpq && guard++ < 8) { advanceStep(); fxSeqNextPpq += stepBeats; }
        } else {
            fxSeqSamples -= (double)numSamples;
            const double stepSamples = (60.0 / bpm) * stepBeats * sampleRate;
            int guard=0;
            while (fxSeqSamples <= 0.0 && guard++ < 8) { fxSeqSamples += stepSamples; advanceStep(); }
        }
        fxSeqStep.store(step, std::memory_order_relaxed);
        const auto &st = fxAudio.steps[(size_t)(step % 16)];
        const float seqVal = st.enabled ? jlimit(0.0f,1.0f,st.value) : 0.0f;
        const float manual = jlimit(0.0f,1.0f,fxAudio.macro);
        const float amt = jlimit(0.0f,1.0f,fxAudio.seqAmount);
        fxMacroCurrent.store(manual * (1.0f - amt) + seqVal * amt, std::memory_order_relaxed);
    }

    // Rebuild FX IIR designs at most once per block (and only when they change),
    // instead of allocating fresh coefficients on every audio sample.
    void updateFxCoefficients() {
        if (!fxAudio.enabled) return;
        const float macro = fxMacroCurrent.load(std::memory_order_relaxed);
        const float maxHz = jmax(100.0f, (float) sampleRate * 0.45f);
        if (fxAudio.distOn) {
            const float toneHz = jlimit(20.0f, maxHz,
                800.0f + jlimit(0.0f,1.0f,fxAudio.distTone) * 12000.0f);
            if (std::fabs(toneHz - lastFxToneHz) > 1.0f) {
                lastFxToneHz = toneHz;
                const auto c = BiquadCoeffs::lowPass(sampleRate, toneHz);
                fxToneL.setCoefficients(c); fxToneR.setCoefficients(c);
            }
        }
        if (fxAudio.filterOn) {
            const float base = jlimit(20.0f,20000.0f,fxAudio.filterCutoff);
            const float cut = jlimit(20.0f, maxHz, base * (0.25f + macro * 1.75f));
            const float q = 0.5f + jlimit(0.0f,1.0f,fxAudio.filterRes) * 10.0f;
            const int mode = fxAudio.filterMode;
            if (std::fabs(cut - lastFxFilterCut) > 0.5f || std::fabs(q - lastFxFilterQ) > 0.01f
                || mode != lastFxFilterMode) {
                lastFxFilterCut = cut; lastFxFilterQ = q; lastFxFilterMode = mode;
                BiquadCoeffs c;
                if (mode == 1) c = BiquadCoeffs::bandPass(sampleRate, cut, q);
                else if (mode == 2) c = BiquadCoeffs::highPass(sampleRate, cut, q);
                else c = BiquadCoeffs::lowPass(sampleRate, cut, q);
                fxFilterL.setCoefficients(c); fxFilterR.setCoefficients(c);
            }
        }
    }

    void processFxSample(float &l, float &r) {
        if (!fxAudio.enabled) return;
        const float macro = fxMacroCurrent.load(std::memory_order_relaxed);
        // Drive (Overlay-style saturation stage)
        if (fxAudio.distOn && fxToneL.hasCoeffs) {
            const float drive = 1.0f + jlimit(0.0f,1.0f, fxAudio.distDrive + macro*0.35f) * 8.0f;
            float dl = analog::fastTanh(l * drive);
            float dr = analog::fastTanh(r * drive);
            dl = fxToneL.process(dl); dr = fxToneR.process(dr);
            const float m = jlimit(0.0f,1.0f,fxAudio.distMix);
            l = l*(1.0f-m) + dl*m; r = r*(1.0f-m) + dr*m;
        }
        // Filter (macro-swept)
        if (fxAudio.filterOn && fxFilterL.hasCoeffs) {
            float fl = fxFilterL.process(l); float fr = fxFilterR.process(r);
            const float m = jlimit(0.0f,1.0f,fxAudio.filterMix);
            l = l*(1.0f-m) + fl*m; r = r*(1.0f-m) + fr*m;
        }
        // Chorus (wider stereo movement + gentle thickness)
        if (fxAudio.chorusOn && fxChorusSize > 4) {
            fxChorusPhase += jlimit(0.01f, 10.0f, fxAudio.chorusRate) / (float)sampleRate;
            if (fxChorusPhase >= 1.0f) fxChorusPhase -= std::floor(fxChorusPhase);
            const float dBase = 0.014f;
            const float depth = jlimit(0.0f,1.0f,fxAudio.chorusDepth) * 0.008f;
            const float modA = std::sin(6.2831853f * fxChorusPhase);
            const float modB = std::cos(6.2831853f * fxChorusPhase); // quadrature for richer motion
            float dL = (dBase + modA*depth) * (float)sampleRate;
            float dR = (dBase + ( -modA*0.75f + modB*0.35f ) * depth) * (float)sampleRate;
            auto readD=[&](const std::vector<float>&b,float dS){ float d=jlimit(1.0f,(float)fxChorusSize-2.0f,dS); int i0=fxChorusW-(int)d; while(i0<0)i0+=fxChorusSize; int i1=i0-1; if(i1<0)i1+=fxChorusSize; float f=d-std::floor(d); return b[(size_t)i0]*(1.0f-f)+b[(size_t)i1]*f; };
            float cl = readD(fxChorusBufL,dL); float cr = readD(fxChorusBufR,dR);
            // tiny crossfeed for width/gel
            float cl2 = 0.92f*cl + 0.08f*cr;
            float cr2 = 0.92f*cr + 0.08f*cl;
            fxChorusBufL[(size_t)fxChorusW]=l; fxChorusBufR[(size_t)fxChorusW]=r; fxChorusW++; if (fxChorusW>=fxChorusSize) fxChorusW=0;
            const float m = jlimit(0.0f,1.0f,fxAudio.chorusMix);
            l = l*(1.0f-m*0.5f) + cl2*m; r = r*(1.0f-m*0.5f) + cr2*m;
        }
        // Delay (Overlay-delay inspired)
        if (fxAudio.delayOn) {
            const double bpm = jmax(1.0, hostBpm > 0.0 ? hostBpm : (double)p[pBpm]);
            const float syncMs = (float)((60.0 / bpm) * (double)fxDivBeats(fxAudio.delayDiv) * 1000.0);
            const float ms = fxAudio.delaySync ? syncMs : jlimit(5.0f, 2000.0f, fxAudio.delayMs);
            fxDelayLr.process(l,r,ms, jlimit(0.0f,0.95f,fxAudio.delayFeedback), jlimit(0.0f,1.0f,fxAudio.delayMix), false);
        }
        // Reverb
        if (fxAudio.reverbOn) {
            fxReverb.process(l,r, jlimit(0.0f,1.0f,fxAudio.reverbSize), jlimit(0.0f,1.0f,fxAudio.reverbDamp), jlimit(0.0f,1.0f,fxAudio.reverbMix));
        }
    }

    float lfoSampleRaw() const {
        int w = (int)p[pLfoWave];
        float ph = lfoPhase - std::floor(lfoPhase);
        switch (w) {
            case 0: return std::sin(6.2831853f * ph);
            case 1: return 2.0f * std::fabs(2.0f * ph - 1.0f) - 1.0f; // tri
            case 2: return 2.0f * ph - 1.0f;                           // saw
            case 3: return ph < 0.5f ? 1.0f : -1.0f;                   // square
            case 4: default: return noiseLP;                            // S&H held value
        }
    }

    static float readDelay(const std::vector<float>& buf, int size, int writePos, float delaySamples) {
        float d = jlimit(1.0f, (float)size - 2.0f, delaySamples);
        float readPos = (float)writePos - d;
        while (readPos < 0.0f) readPos += (float)size;
        int i0 = (int)readPos;
        int i1 = (i0 + 1) % size;
        float frac = readPos - (float)i0;
        return buf[(size_t)i0] + (buf[(size_t)i1] - buf[(size_t)i0]) * frac;
    }

    void render(float* const* channels, int numChannels, int numSamples) {
        // Snapshot message-thread state without ever blocking the audio thread.
        refreshArpSnapshot();
        refreshFxSnapshot();
        drainUiCommands();
        const int n = numSamples;
        auto osSample = getOneShotSampleAudio();
        auto crSample = getCrackleSampleAudio();
        const int ch = numChannels;
        if (ch <= 0 || n <= 0 || channels == nullptr || channels[0] == nullptr) return;
        std::fill_n(channels[0], n, 0.0f);
        if (ch > 1 && channels[1] != nullptr) std::fill_n(channels[1], n, 0.0f);
        updateFilters();
        processArpBlock(n);

        const float sr = (float)sampleRate;
        const float master = clampf(p[pMasterVolume]/100.0f, 0.0f, 1.0f) * 0.8f;
        const float bpm = clampf(p[pBpm], 40.0f, 240.0f);
        static const float kDivBeats[6] = {1.f,0.5f,1.f/3.f,0.25f,1.f/6.f,0.125f};
        const float lfoHz = (p[pLfoSync] > 0.5f)
            ? (bpm / 60.0f / kDivBeats[(int)clampf(p[pLfoSyncDiv],0,5)])
            : clampf(p[pLfoRate], 0.05f, 20.0f);

        processFxMacro(n);
        updateFxCoefficients();

        for (int i=0;i<n;++i) {
            // LFO (smoothed for analog feel; S&H uses sampled+glide behavior)
            float prevPhase = lfoPhase;
            lfoPhase += lfoHz / sr;
            if (lfoPhase >= 1.0f) lfoPhase -= std::floor(lfoPhase);
            if ((int)p[pLfoWave] == 4 && lfoPhase < prevPhase)
                noiseLP = rand01() * 2.0f - 1.0f;

            float lfoTarget = lfoSampleRaw();
            // Small analog slew: keeps square/S&H from being perfectly "digital" while
            // leaving sine/tri/saw essentially intact.
            const int lfoWave = (int)p[pLfoWave];
            const float slewMs = (lfoWave == 4) ? 8.0f : (lfoWave == 3 ? 2.5f : 0.7f);
            const float lfoCoef = 1.0f - std::exp(-1.0f / (jmax(0.1f, slewMs) * 0.001f * sr));
            lfoOut += (lfoTarget - lfoOut) * lfoCoef;
            const float lfo = (lfoWave == 0 || lfoWave == 1 || lfoWave == 2) ? lfoTarget : lfoOut;
            float lfoAmt = (p[pLfoEnabled] > 0.5f) ? (p[pLfoDepth]/100.0f) * (1.0f + p[pModWheel]*1.4f) : 0.0f;

            float mixOutL = 0.0f;
            float mixOutR = 0.0f;
            float oneShotOut = 0.0f;
            bool anyVoiceActive = false;

            for (size_t vi = 0; vi < voices.size(); ++vi) {
                auto &v = voices[vi];
                if (!v.isActive()) { if (!v.oneshot.active) v.active=false; continue; }
                anyVoiceActive = true;
                const float bend = p[pPitchBend] * 2.0f;
                // Glide / portamento
                const float glideSec = jlimit(0.0f, 2.0f, p[pGlide]);
                if (glideSec > 0.001f) {
                    const float gk = 1.0f - std::exp(-1.0f / (glideSec * sr));
                    v.glideMidi += (v.targetMidi - v.glideMidi) * gk;
                } else {
                    v.glideMidi = v.targetMidi;
                }
                // Slow analog drift (component instability) via shared AnalogCore.
                // Each oscillator gets its own slow wander so they never lock perfectly.
                const float driftSemis1 = v.drift.tick((float)sr);
                const float driftSemis2 = v.drift2.tick((float)sr);

                const float baseMidi = v.glideMidi;
                const float note1 = baseMidi + p[pOsc1Oct]*12.0f + p[pOsc1Semi] + bend + driftSemis1;
                const float note2 = baseMidi + p[pOsc2Oct]*12.0f + p[pOsc2Semi] + bend + driftSemis2;
                float det1 = p[pOsc1Detune] * 0.01f;
                float det2 = p[pOsc2Detune] * 0.01f;
                // Stereo/unison spread (detune + subtle per-voice offset)
                const float spreadAmt = jlimit(0.0f, 100.0f, p[pSpread]) / 100.0f;
                const float voiceSign = ((vi % 2) == 0) ? 1.0f : -1.0f;
                const float spreadCents = voiceSign * spreadAmt * 8.0f * ((float)(vi % 4) * 0.25f + 0.5f);
                det1 += spreadCents * 0.01f;
                det2 -= spreadCents * 0.008f;

                const float fmAmt = jlimit(0.0f, 100.0f, p[pFmAmount]) / 100.0f;
                const int uCount = (int)clampf(p[pUnisonVoices], 1.0f, 7.0f);
                const float uDet = clampf(p[pUnisonDetune], 0.0f, 100.0f);
                const bool sup = p[pSupersaw] > 0.5f;
                const int osc1WaveUse = sup ? 0 : (int)p[pOsc1Wave];
                const float lfoCentsPitch = (p[pLfoEnabled] > 0.5f && (int)p[pLfoDest] == 1) ? (lfo * lfoAmt * 120.0f) : 0.0f;
                float s1sum = 0.0f, s2sum = 0.0f;
                for (int ui = 0; ui < uCount; ++ui) {
                    const float layerNorm = (uCount == 1) ? 0.0f : ((float)ui - (uCount - 1) * 0.5f) / std::max(1.0f, (uCount - 1) * 0.5f);
                    // uDet is 0..100 on a cents-like scale: at 100 the outermost
                    // unison layer is +/- half a semitone, not +/- 50 semitones.
                    const float detC = layerNorm * uDet * 0.005f;
                    const float f1l = midiToHz(note1 + det1 + detC + lfoCentsPitch);
                    const float f2l = midiToHz(note2 + det2 + detC * 0.7f + lfoCentsPitch);
                    const float inc2l = jlimit(0.0f, 0.49f, f2l / sr);
                    float ph2 = v.phase2u[(size_t)ui] + inc2l;
                    ph2 -= std::floor(ph2);
                    float s2l = oscSample((int)p[pOsc2Wave], ph2, clampf(p[pOsc2Shape]/100.0f,0,1), inc2l);
                    v.phase2u[(size_t)ui] = ph2;
                    const float fmL = s2l * fmAmt * 0.35f;
                    const float inc1l = jlimit(0.0f, 0.49f, f1l / sr);
                    float ph1 = v.phase1u[(size_t)ui] + inc1l + fmL;
                    ph1 -= std::floor(ph1);
                    float s1l = oscSample(osc1WaveUse, ph1, clampf(p[pOsc1Shape]/100.0f,0,1), inc1l);
                    v.phase1u[(size_t)ui] = ph1;
                    s1sum += s1l;
                    s2sum += s2l;
                }
                const float uNorm = 1.0f / std::sqrt((float)uCount);
                float s1 = s1sum * uNorm;
                float s2 = s2sum * uNorm;
                if (uCount > 0) { v.phase1 = v.phase1u[(size_t)(uCount/2)]; v.phase2 = v.phase2u[(size_t)(uCount/2)]; }

                float mix = clampf(p[pOscMix]/100.0f,0,1);
                // Equal-power crossfade keeps perceived level stable across blend positions.
                const float mixA = std::cos(mix * 1.57079632679f);
                const float mixB = std::sin(mix * 1.57079632679f);
                float osc = s1 * mixA * (p[pOsc1Level]/100.0f) + s2 * mixB * (p[pOsc2Level]/100.0f);
                // Sub oscillator (one octave below osc1). Slightly rounded for analog warmth.
                const float subLvl = jlimit(0.0f, 100.0f, p[pSubLevel]) / 100.0f;
                if (subLvl > 0.001f) {
                    float subFreq = midiToHz(note1 - 12.0f);
                    v.phaseSub += subFreq / sr; v.phaseSub -= std::floor(v.phaseSub);
                    const float sub = std::sin(6.28318530718f * v.phaseSub);
                    osc += analog::fastTanh(sub * 1.15f) * subLvl * 0.72f;
                }
                // Noise
                const float noiseLvl = jlimit(0.0f, 100.0f, p[pNoiseLevel]) / 100.0f;
                if (noiseLvl > 0.001f) osc += (rand01()*2.0f-1.0f) * noiseLvl * 0.35f;
                osc *= 0.55f;
                // Analog circuitry: gentle pre-filter saturation + DC blocking
                osc = analog::fastTanh(osc * (1.05f + (p[pDrive]/100.0f) * 0.15f));
                osc = v.dc.process(osc);

                // Filter
                float keytrack = ((v.note - 60) / 12.0f) * (p[pKeytrack]/100.0f);
                float baseCut = clampf(p[pCutoff] * std::pow(2.0f, keytrack), 20.0f, 19000.0f);
                const float velAmt = 0.35f + 0.65f * clampf(v.vel, 0.0f, 1.0f); // velocity sensitivity
                float envAmt = (p[pFilterEnvAmt]/100.0f) * 7000.0f * (0.55f + 0.45f * velAmt);
                float fenv = v.filt.tick(p[pFiltA], p[pFiltD], p[pFiltS], p[pFiltR], sr);
                float cut = baseCut + envAmt * fenv;
                if (p[pLfoEnabled] > 0.5f && (int)p[pLfoDest] == 0) cut += lfo * lfoAmt * 2500.0f;
                // Per-voice cutoff character + slow analog drift
                cut = clampf(cut * v.voiceCutoffMul * (1.0f + driftSemis1 * 0.008f), 25.0f, 19500.0f);
                float res = clampf(p[pResonance]/100.0f, 0.0f, 0.98f);
                float drive = 1.0f + (p[pDrive]/100.0f) * 3.0f;
                if (p[pLfoEnabled] > 0.5f && (int)p[pLfoDest] == 3) drive *= (1.0f + lfo * lfoAmt * 0.8f);

                const int mode = (int)p[pFilterMode];
                const bool slope24 = (int)p[pFilterSlope] == 1;
                // More accurate multimode ladder topology/calibration (LP/BP/HP, 12/24 dB).
                // Optional oversampling for nonlinear drive+filter path (aliasing reduction).
                const int osMode = (int) clampf(p[pOversample], 0.0f, 2.0f);
                const int osFactor = (osMode == 2 ? 4 : (osMode == 1 ? 2 : 1));
                const float driveAmt = clampf((drive - 1.0f) / 3.0f, 0.0f, 1.0f);
                float filtered = 0.0f;
                if (osFactor == 1) {
                    v.mmLadder.set(cut, res, driveAmt, sr);
                    filtered = v.mmLadder.process(osc, mode, slope24);
                } else {
                    v.mmLadder.set(cut, res, driveAmt, sr * (float)osFactor);
                    // Linear upsample + averaged decimation (cheap 2x/4x anti-alias).
                    const float in0 = v.osPrevIn;
                    const float step = 1.0f / (float)osFactor;
                    float acc = 0.0f;
                    for (int s = 0; s < osFactor; ++s) {
                        const float t = (float)(s + 1) * step;
                        const float xin = in0 + (osc - in0) * t;
                        const float y = v.mmLadder.process(xin, mode, slope24);
                        // simple halfband-ish weighting: emphasize later samples slightly
                        const float w = (s == osFactor - 1) ? 0.6f : (0.4f / (float)jmax(1, osFactor - 1));
                        acc += y * w;
                    }
                    // one-pole smoothing on downsampled output to tame residual aliasing
                    v.osDn1 += 0.55f * (acc - v.osDn1);
                    filtered = v.osDn1;
                    v.osPrevIn = osc;
                }

                float aenv = v.amp.tick(p[pAmpA], p[pAmpD], p[pAmpS], p[pAmpR], sr);
                const float velCurve = 0.25f + 0.75f * clampf(v.vel, 0.0f, 1.0f);
                float gain = aenv * velCurve;
                if (p[pLfoEnabled] > 0.5f && (int)p[pLfoDest] == 2) gain *= clampf(1.0f + lfo * lfoAmt * 0.6f, 0.0f, 2.0f);
                gain *= v.voiceGainMul * (1.0f + driftSemis2 * 0.01f);
                if (v.stealing) {
                    const float fadeStep = std::exp(-1.0f / (0.012f * sr)); // ~12ms soft steal
                    v.stealFade *= fadeStep;
                    gain *= v.stealFade;
                    if (v.stealFade < 0.0005f) { v.active = false; v.oneshot.active = false; v.stealing = false; v.stealFade = 1.0f; continue; }
                }
                const float spreadAmtPan = jlimit(0.0f, 100.0f, p[pSpread]) / 100.0f;
                const float pan = jlimit(-0.95f, 0.95f,
                    voiceSign * spreadAmtPan * (0.18f + 0.32f * spreadAmtPan) + v.voicePanOffset * (0.35f + spreadAmtPan * 0.65f)); // wider but controlled
                const float gL = 0.5f * (1.0f - pan);
                const float gR = 0.5f * (1.0f + pan);
                mixOutL += filtered * gain * gL * 2.0f;
                mixOutR += filtered * gain * gR * 2.0f;

                if (v.oneshot.active) {
                    float os = v.oneshot.tick(sr);
                    if (p[pOsVinylBypass] > 0.5f) oneShotOut += os;
                    else { mixOutL += os; mixOutR += os; }
                }

                if (!v.amp.active() && !v.oneshot.active) v.active = false;
            }

            // Fast idle path: no active voices/one-shots and no FX tail to process.
            if (!anyVoiceActive && !fxAudio.enabled) {
                channels[0][i] = 0.0f;
                if (ch > 1 && channels[1] != nullptr) channels[1][i] = 0.0f;
                // Keep wow/flutter state continuous so re-entry is click-free.
                const bool wowActiveIdle = (p[pVinylBypass] < 0.5f && p[pWowEnabled] > 0.5f && delaySize > 4);
                const float wowTargetIdle = wowActiveIdle ? 1.0f : 0.0f;
                wowMix += (wowTargetIdle - wowMix) * (1.0f - std::exp(-1.0f / (0.02f * sr)));
                if (delaySize > 4) {
                    wowPhase += 0.55f / sr; if (wowPhase>=1.0f) wowPhase-=1.0f;
                    flutterPhase += clampf(p[pFlutterRate],0.1f,20.0f) / sr; if (flutterPhase>=1.0f) flutterPhase-=1.0f;
                    const float wow = std::sin(6.2831853f*wowPhase) * (p[pWowDepth]/100.0f) * 0.0025f;
                    const float flt = std::sin(6.2831853f*flutterPhase) * (p[pFlutterDepth]/100.0f) * 0.0006f;
                    const float base = 0.012f;
                    const float dL = (base + wow + flt);
                    const float dR = (base + wow * 0.92f - flt * 0.35f);
                    const float slew = 1.0f - std::exp(-1.0f / (0.01f * sr));
                    wowDelaySmL += (dL - wowDelaySmL) * slew;
                    wowDelaySmR += (dR - wowDelaySmR) * slew;
                    delayL[(size_t)delayWrite] = 0.0f;
                    delayR[(size_t)delayWrite] = 0.0f;
                    delayWrite++; if (delayWrite >= delaySize) delayWrite = 0;
                }
                continue;
            }

            // vinyl/crackle noise (sample loop if loaded, else procedural)
            // Gated to active voices/tails to avoid idle noise (audit: note-silence probe).
            float crackle = 0.0f;
            const bool crackleActive = anyVoiceActive;
            if (crackleActive && p[pVinylBypass] < 0.5f && p[pCrackleEnabled] > 0.5f) {
                if (crSample->valid()) {
                    double cpos = cracklePos.load(std::memory_order_relaxed);
                    const int i0 = (int)cpos;
                    const int i1 = (i0 + 1) % (int)crSample->data.size();
                    const float frac = (float)(cpos - (double)i0);
                    crackle = crSample->data[(size_t)i0] + (crSample->data[(size_t)i1] - crSample->data[(size_t)i0]) * frac;
                    crackle *= (p[pCrackleGain]/100.0f) * 0.5f;
                    const double step = crSample->sampleRate > 0 ? (crSample->sampleRate / sr) : 1.0;
                    cpos += step;
                    if (cpos >= (double)crSample->data.size() - 1.0) cpos = 0.0;
                    cracklePos.store(cpos, std::memory_order_relaxed);
                } else {
                    float nse = rand01()*2.0f-1.0f;
                    float pop = (rand01() < 0.0008f) ? ((rand01()*2.0f-1.0f) * 0.8f) : 0.0f;
                    crackle = (nse * 0.035f + pop) * (p[pCrackleGain]/100.0f) * 0.35f;
                }
            }

            float left = mixOutL + crackle;
            float right = mixOutR + crackle * 0.9f;

            // wow/flutter as modulated delay (real tape-style wobble)
            const bool wowActive = (p[pVinylBypass] < 0.5f && p[pWowEnabled] > 0.5f && delaySize > 4);
            const float wowTarget = wowActive ? 1.0f : 0.0f;
            wowMix += (wowTarget - wowMix) * (1.0f - std::exp(-1.0f / (0.02f * sr))); // 20ms smoothing
            if (delaySize > 4) {
                wowPhase += 0.55f / sr; if (wowPhase>=1.0f) wowPhase-=1.0f;
                flutterPhase += clampf(p[pFlutterRate],0.1f,20.0f) / sr; if (flutterPhase>=1.0f) flutterPhase-=1.0f;
                float wow = std::sin(6.2831853f*wowPhase) * (p[pWowDepth]/100.0f) * 0.0025f;     // seconds
                float flt = std::sin(6.2831853f*flutterPhase) * (p[pFlutterDepth]/100.0f) * 0.0006f;
                float base = 0.012f; // 12ms base
                float dL = (base + wow + flt);
                float dR = (base + wow * 0.92f - flt * 0.35f);
                // smooth delay-time changes to avoid zipper noise
                const float slew = 1.0f - std::exp(-1.0f / (0.01f * sr));
                wowDelaySmL += (dL - wowDelaySmL) * slew;
                wowDelaySmR += (dR - wowDelaySmR) * slew;

                delayL[(size_t)delayWrite] = left;
                delayR[(size_t)delayWrite] = right;
                float wetL = readDelay(delayL, delaySize, delayWrite, wowDelaySmL * sr);
                float wetR = readDelay(delayR, delaySize, delayWrite, wowDelaySmR * sr);
                left = left * (1.0f - wowMix) + wetL * wowMix;
                right = right * (1.0f - wowMix) + wetR * wowMix;
                delayWrite++;
                if (delayWrite >= delaySize) delayWrite = 0;
            }

            // saturation (skip when idle to avoid bias DC offset on silence)
            if (anyVoiceActive && p[pVinylBypass] < 0.5f && p[pSatEnabled] > 0.5f) {
                float sDrive = 1.0f + (p[pSatDrive]/100.0f) * 6.0f;
                float bias = (p[pSatBias]/100.0f) * 0.2f;
                left = analog::fastTanh((left + bias) * sDrive) / analog::fastTanh(sDrive);
                right = analog::fastTanh((right + bias) * sDrive) / analog::fastTanh(sDrive);
            }

            // vinyl filter
            if (p[pVinylBypass] < 0.5f && p[pVinylFilterEnabled] > 0.5f) {
                left = highCutL.process(lowCutL.process(left));
                right = highCutR.process(lowCutR.process(right));
            }

            // add bypassed oneshot after vinyl
            left += oneShotOut;
            right += oneShotOut;

            // Overlay-inspired FX rack (macro + drive/filter/chorus/delay/reverb)
            processFxSample(left, right);

            // master out stage (AnalogCore)
            float driveAmt = clampf(p[pSatDrive]/100.0f * 0.25f + p[pDrive]/100.0f * 0.15f, 0.0f, 1.0f);
            left = outL.process(left * master * 1.2f, driveAmt, sr);
            right = outR.process(right * master * 1.2f, driveAmt, sr);

            // Final safety net: never emit NaN/Inf to the host.
            if (!std::isfinite(left)) left = 0.0f;
            if (!std::isfinite(right)) right = 0.0f;

            channels[0][i] = left;
            if (ch > 1 && channels[1] != nullptr) channels[1][i] = right;
        }
        // copy mono to any extra channels
        for (int c = 2; c < ch; ++c)
            if (channels[c] != nullptr) std::memcpy(channels[c], channels[0], sizeof(float) * (size_t)n);
    }
};

} // namespace perry




