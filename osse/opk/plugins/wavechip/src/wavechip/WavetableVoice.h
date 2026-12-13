#pragma once

// ============================================================================
//  VectorWaves â€” WavetableVoice (M0)
//  Pure C++20. No JUCE in this header.
//
//  Owns: Wavetable, Envelope, Filter, DriftState + the analog character layer
//  (component tolerance, power-supply sag, exponential VCA, output amplifier).
//  The render loop is allocation-free and I/O-free.
//
//  Control-rate boundary: every kControlPeriod (64) samples.
//    - LPF coefficient update
//    - Drift oscillator advance
//    - ADSR coefficient update if params changed
//    - Power-supply sag tick (pitch / cutoff / gain)
// ============================================================================

#include "Wavetable.h"
#include "Envelope.h"
#include "Filter.h"
#include "DriftState.h"
#include "Parameters.h"
#include "AnalogCore.hpp"
#include "synth_foundation/SynthFoundation.h"   // shared analog-circuit character primitives

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace VectorWaves {

// ---------------------------------------------------------------------------
//  Control-rate period (samples between coefficient updates)
// ---------------------------------------------------------------------------
inline constexpr int kControlPeriod = 64;

// ---------------------------------------------------------------------------
//  WavetableVoice
// ---------------------------------------------------------------------------
class WavetableVoice {
public:
    WavetableVoice();

    // -----------------------------------------------------------------------
    //  Lifecycle
    // -----------------------------------------------------------------------

    /// Must be called before process(). Not real-time safe (sets sr_).
    void prepare(double sampleRate) noexcept;

    // -----------------------------------------------------------------------
    //  MIDI triggers â€” real-time safe (no allocation, no I/O).
    // -----------------------------------------------------------------------

    /// Start a new note. midiNote in [0,127], velocity in [0,1].
    void noteOn(int midiNote, float velocity) noexcept;

    /// Begin release phase.
    void noteOff() noexcept;

    /// True while ADSR is not in Idle state.
    [[nodiscard]] bool isActive() const noexcept { return adsr_.isActive(); }
    [[nodiscard]] float envelopeLevel() const noexcept { return adsr_.level(); }

    void setWaveWarp (float warp) noexcept { pWaveWarp_.store (std::clamp (warp, -1.0f, 1.0f), std::memory_order_relaxed); }
    void setWaveBend (float bend) noexcept { pWaveBend_.store (std::clamp (bend, -1.0f, 1.0f), std::memory_order_relaxed); }
    void setVoiceFilterReso (float r) noexcept { pVoiceFilterReso_.store (std::clamp (r, 0.0f, 1.0f), std::memory_order_relaxed); }
    void setFilterEnvMod (float v) noexcept { pFilterEnvMod_.store (std::clamp (v, -1.0f, 1.0f), std::memory_order_relaxed); }
    void setUnison (int voices, float detuneCents, float spread) noexcept {
        pUnisonVoices_.store (static_cast<float>(std::clamp (voices, 1, kMaxUnison)), std::memory_order_relaxed);
        pUnisonDetune_.store (std::clamp (detuneCents, 0.0f, 100.0f), std::memory_order_relaxed);
        pUnisonSpread_.store (std::clamp (spread, 0.0f, 1.0f), std::memory_order_relaxed);
    }
    void setSubOsc (float level, int octave, int shape) noexcept {
        pSubLevel_.store (std::clamp (level, 0.0f, 1.0f), std::memory_order_relaxed);
        pSubOctave_.store (static_cast<float>(std::clamp (octave, -2, 0)), std::memory_order_relaxed);
        pSubShape_.store (static_cast<float>(std::clamp (shape, 0, 3)), std::memory_order_relaxed);
    }
    void setVoiceFilterExt (int mode, float drive, float keytrack) noexcept {
        pVoiceFilterMode_.store (static_cast<float>(std::clamp (mode, 0, 3)), std::memory_order_relaxed);
        pVoiceFilterDrive_.store (std::clamp (drive, 0.0f, 1.0f), std::memory_order_relaxed);
        pVoiceFilterKeytrack_.store (std::clamp (keytrack, 0.0f, 1.0f), std::memory_order_relaxed);
    }

    /// Reset voice state (e.g. on audio stream stop)
    void reset() noexcept {
        adsr_.reset();
        filter_.reset();
        filterR_.reset();
        phase_ = 0.0;
        phaseInc_ = 0.0;
        subPhase_ = 0.0;
        subInc_ = 0.0;
        for (auto& p : unisonPhases_) p = 0.0;
        vca_.reset();
        psu_.reset();
        rail_ = 1.0f;
        attackRamp_ = 0.0f;
        slewZ_ = 0.0f;
        servoZ_ = 0.0f;
        for (float& s : stereoDelayBuf_) s = 0.0f;
        stereoDelayIdx_ = 0;
        resetOutputStage();
    }

    // -----------------------------------------------------------------------
    //  Diagnostics (non-ABI; used by the native character tests)
    // -----------------------------------------------------------------------
    [[nodiscard]] float lastCutoffHz() const noexcept { return lastCutoff_; }
    [[nodiscard]] float lastRail()     const noexcept { return rail_; }
    [[nodiscard]] float lastResonance() const noexcept { return lastRes_; }
    [[nodiscard]] const analog::Tolerance& tolerance() const noexcept { return tol_; }

    /// Set pitch bend in range [-1.0, 1.0] (maps to +/- bendRange semitones)
    void setPitchBend(float bend) noexcept {
        pitchBendNorm_.store(std::clamp(bend, -1.0f, 1.0f), std::memory_order_relaxed);
    }
    void setGlideTime(float s) noexcept { glideTime_.store(std::max(0.0f, s), std::memory_order_relaxed); }
    void setLegato(bool on) noexcept { legato_.store(on, std::memory_order_relaxed); }
    void setBendRange(float semis) noexcept { bendRange_.store(std::clamp(semis, 1.0f, 24.0f), std::memory_order_relaxed); }

    /// Set modulation wheel in range [0.0, 1.0]
    void setModWheel(float mod) noexcept {
        modWheel_.store(mod, std::memory_order_relaxed);
    }

    // -----------------------------------------------------------------------
    //  Parameter update â€” real-time safe.
    //  id  : one of VectorWaves::ParamId (0-11)
    //  value : plain-unit value (NOT normalised)
    // -----------------------------------------------------------------------
    void setParam(int id, float value) noexcept;

    // -----------------------------------------------------------------------
    //  process â€” the render loop.
    //  Writes numFrames of stereo output to outL / outR.
    //  Accumulates (+=) so the caller can zero buffers and mix voices.
    //  ZERO allocation. ZERO I/O.
    // -----------------------------------------------------------------------
    void process(float* outL, float* outR, int numFrames) noexcept;

    // -----------------------------------------------------------------------
    //  loadTable â€” called from the message thread / JUCE background thread.
    //  Builds the mip pyramid for `cycle2048` and atomically publishes it.
    //  MUST NOT be called from the render callback.
    // -----------------------------------------------------------------------
    void loadTable(const float* cycle2048, int sr);

    /// Set deterministic drift seed (for testing and fixed voice personalities)
    void setDriftSeed(uint32_t seed) noexcept { drift_.seed(seed); }

private:
    // -----------------------------------------------------------------------
    //  Helpers
    // -----------------------------------------------------------------------
    static float midiToHz(int note, float tuneCents = 0.0f) noexcept {
        return 440.0f * std::pow(2.0f, (static_cast<float>(note) - 69.0f + tuneCents / 100.0f) / 12.0f);
    }

    /// Compute mip level from frequency.
    // BUG-2 fix: choose finest mip where tableSize covers >= 1 full cycle period.
    // level = floor(log2(kBaseTableSize * freq / sr_)), clamped to [0, kMipLevels-1].
    int selectMip(float freq) const noexcept {
        if (freq <= 0.0f || sr_ <= 0.0) return 0;
        const double ratio = static_cast<double>(kBaseTableSize) * static_cast<double>(freq) / sr_;
        if (ratio <= 1.0) return 0;
        const int level = static_cast<int>(std::floor(std::log2(ratio)));
        return std::max(0, std::min(level, kMipLevels - 1));
    }

    void applyControlRate() noexcept;

    /// Zero the analog output stage without touching its prepared coefficients.
    void resetOutputStage() noexcept;

    /// Seed the per-voice component-tolerance personality.
    void seedTolerance() noexcept;

    // -----------------------------------------------------------------------
    //  DSP modules (owned, no heap)
    // -----------------------------------------------------------------------
    Wavetable      mipMap_;   // M1: wavetable storage + mip pyramid
    AdsrEnvelope   adsr_;     // M1: ADSR state machine
    TwoPoleFilter  filter_;   // M1: 2-pole voice filter (L/mono)
    TwoPoleFilter  filterR_;  // 2-pole voice filter (R for stereo unison)
    DriftState     drift_;    // M1: seeded drift

    // ---- analog voice hardware ----
    // Component spread: every voice is the same board with parts that are a
    // few percent apart. Seeded per voice and scaled by drift * spread.
    analog::Tolerance    tol_;
    float                levelTrim_ { 1.0f };  // tol.levelPct
    float                envTrim_   { 1.0f };  // tol.envPct
    float                panTrimL_  { 1.0f };  // 1 +/- tol.panOffset
    float                panTrimR_  { 1.0f };

    // Shared supply: envelope current sags the rail and the whole voice
    // follows it down (pitch flat, cutoff dark, gain compressed).
    analog::PowerSupply  psu_;
    float                rail_ { 1.0f };

    // Exponential VCA in place of linear "env * sample".
    analog::AnalogVca    vca_;
    float                attackRamp_ { 0.0f }; // linear CV ramp during attack
    float                attackStep_ { 0.0f }; // 1 / (attack samples)

    // Voice-bus output amplifier: coupling cap, transformer core, hiss.
    analog::OutputStage  outStage_;

    // Non-ideal table playback: finite edge response + DC servo on the
    // interpolated sample, so the table never reads as a static lookup.
    float                slewZ_ { 0.0f };
    float                servoZ_ { 0.0f };
    float                edgeCoef_ { 1.0f };   // one-pole edge response
    float                servoCoef_ { 0.0f };  // table DC servo

    // Control-rate results (read per sample, never recomputed there).
    float                lastCutoff_ { 20000.0f };
    float                lastRes_ { 0.0f };
    float                voiceDrive_ { 0.1f };
    float                railGain_ { 1.0f };

    // -----------------------------------------------------------------------
    //  Render state (audio thread only)
    // -----------------------------------------------------------------------
    double sr_          = 44100.0;
    double phase_       = 0.0;      // normalised [0,1)
    double phaseInc_    = 0.0;      // per-sample phase increment
    float  velocity_    = 1.0f;
    int    midiNote_    = 69;
    float  currentMidiNote_ = 69.0f;
    float  targetMidiNote_  = 69.0f;
    int    controlCount_= 0;        // sample counter for control-rate boundary
    int    mipLvl_      = 0;        // resolved at control rate (no log2 per sample)
    float  levelMod_    = 0.0f;     // drift level mod (+/-0.1 at full amount)
    float  waveWarp_    = 0.0f;     // -1..1 phase warp
    float  waveBend_    = 0.0f;     // -1..1 asymmetric bend
    uint32_t lastSeed_  = 0xFFFFFFFFu; // drift seed dedupe (setParam is per-block)

    static constexpr int kMaxUnison = 7;
    std::array<double, kMaxUnison> unisonPhases_ {};
    std::array<double, kMaxUnison> unisonIncs_   {};
    std::array<float, kMaxUnison>  unisonPanL_   {};
    std::array<float, kMaxUnison>  unisonPanR_   {};
    int    unisonVoices_ { 1 };
    float  unisonNorm_   { 1.0f };

    double subPhase_     { 0.0 };
    double subInc_       { 0.0 };
    float  subLevel_     { 0.0f };
    int    subShape_     { 0 };
    int    filterMode_   { 0 };
    float  filterDrive_  { 0.0f };

    // Haas-effect stereo widener state (SR-aware, ~0.16 ms for stable width).
    static constexpr int kStereoDelayMax = 32;
    float stereoDelayBuf_[kStereoDelayMax] = {};
    int   stereoDelayIdx_  = 0;
    int   stereoDelaySamp_ = 7;

    // -----------------------------------------------------------------------
    //  Params (written by setParam, read at control-rate boundary)
    //  Use atomic for params shared between message thread and audio thread.
    // -----------------------------------------------------------------------
    std::atomic<float> pMasterGain_     {0.8f};
    std::atomic<float> pTuneCents_      {0.0f};
    std::atomic<float> pAttackSec_      {0.01f};
    std::atomic<float> pDecaySec_       {0.1f};
    std::atomic<float> pSustainLevel_   {0.7f};
    std::atomic<float> pReleaseSec_     {0.3f};
    std::atomic<float> pFilterCutoffHz_ {20000.0f};
    std::atomic<float> pDriftAmount_    {0.2f};
    std::atomic<float> pDriftRate_      {0.5f};
    std::atomic<float> pDriftSpread_    {0.5f};
    std::atomic<float> pDriftWarmup_    {2.0f};
    std::atomic<float> pDriftAge_       {0.0f};
    std::atomic<float> pDriftTempCorr_  {0.6f};
    std::atomic<float> pDriftSeed_      {4242.0f};
    std::atomic<float> pWaveWarp_       {0.0f};
    std::atomic<float> pWaveBend_       {0.0f};
    std::atomic<float> pVoiceFilterReso_{0.2f};
    std::atomic<float> pFilterEnvMod_   {0.0f};
    std::atomic<float> pUnisonVoices_   {1.0f};
    std::atomic<float> pUnisonDetune_   {18.0f};
    std::atomic<float> pUnisonSpread_   {0.7f};
    std::atomic<float> pSubLevel_       {0.0f};
    std::atomic<float> pSubOctave_      {-1.0f};
    std::atomic<float> pSubShape_       {0.0f};
    std::atomic<float> pVoiceFilterMode_{0.0f};
    std::atomic<float> pVoiceFilterDrive_{0.0f};
    std::atomic<float> pVoiceFilterKeytrack_{0.25f};
    std::atomic<float> pitchBendNorm_   {0.0f};
    std::atomic<float> bendRange_       {2.0f};
    std::atomic<float> glideTime_       {0.0f};
    std::atomic<bool>  legato_          {false};
    std::atomic<float> modWheel_        {0.0f};
};

} // namespace VectorWaves
