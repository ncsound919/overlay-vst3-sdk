// PitchShifterCore.h - glues gesture -> pitch ratio -> engines -> stereo/engine-switch mixing.
// Header-only and JUCE-free: call prepare() from prepareToPlay(), setParams() + process()
// from processBlock(). Parameter setters must be called from the audio thread (read your
// APVTS atomics at the top of the block).
//
// Latency (report with setLatencySamples(core.getLatencySamples())):
//   normal mode     : fftSize (phase vocoder), granular path is delay-compensated so engine
//                     switching is a seamless crossfade. Both engines always run.
//   lowLatency mode : granular only, ~grain/2 + search margin. Fixed at prepare().
#pragma once
#include "FFT.h"
#include "GestureProcessor.h"
#include "GranularEngine.h"
#include "PhaseVocoderEngine.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace pitcho {

enum class EngineType { PhaseVocoder, Granular };
enum class StereoMode { Linked, Independent };   // Linked = phase-locked image, Independent = separate L/R pitch

struct CoreConfig {
    int   channels = 2;
    int   maxBlock = 1024;
    int   fftSize = 0;             // 0 = auto: 2048 up to 64 kHz, 4096 above (keeps ~23 Hz bin spacing)
    int   overlap = 4;
    bool  lowLatency = false;      // granular only
    float grainMs = 12.f;
    float engineFadeMs = 30.f;
};

struct CoreParams {
    float pitchSemitones = 0.f;     // desired pitch (dial), +/-24
    float formantSemitones = 0.f;   // +/-12
    bool  preserveFormants = false;
    EngineType engine = EngineType::PhaseVocoder;
    // When false, process() runs only the phase vocoder and skips the granular path
    // entirely (harmonizer voices always use the PV, so the granular engine is wasted CPU).
    bool granularPathEnabled = true;
    StereoMode stereo = StereoMode::Linked;
    float rightOffsetSemitones = 0.f;       // only in Independent mode
    bool  granularAlign = true;
    bool  gestureEnabled = true;
    bool  pitchSnap = false;        // quantize the final semitone value (after LFO) to integers
    float glideMs = 10.f;           // smoothing time when the gesture model is off
    float spring = 0.6f, mass = 0.3f, damping = 0.7f;   // 0..1
    float lfoDepthSemitones = 0.f, lfoRateHz = 2.f, lfoSyncBeats = 0.f;
    TempoLFO::Shape lfoShape = TempoLFO::Shape::Sine;
};

class PitchShifterCore {
public:
    void prepare(double sampleRate, const CoreConfig& cfg)
    {
        cfg_ = cfg; sr_ = sampleRate; nch_ = std::clamp(cfg.channels, 1, 2);
        pv_.prepare(sampleRate, nch_, cfg.fftSize > 0 ? cfg.fftSize : (sampleRate > 64000.0 ? 4096 : 2048), cfg.overlap);
        gr_.prepare(sampleRate, nch_, cfg.grainMs);
        spring_.prepare(sampleRate); lfo_.prepare(sampleRate);
        const int pvLat = pv_.getLatencySamples(), grLat = gr_.getLatencySamples();
        comp_ = cfg.lowLatency ? 0 : std::max(0, pvLat - grLat);
        latency_ = cfg.lowLatency ? grLat : pvLat;
        int dsz = 1; while (dsz < comp_ + 2) dsz <<= 1;
        dmask_ = dsz - 1;
        for (int c = 0; c < 2; ++c) {
            ratio_[c].assign((size_t) cfg.maxBlock, 1.f);
            pvOut_[c].assign((size_t) cfg.maxBlock, 0.f);
            grOut_[c].assign((size_t) cfg.maxBlock, 0.f);
            dly_[c].assign((size_t) dsz, 0.f);
        }
        fadeStep_ = 1.f / std::max(1.f, cfg.engineFadeMs * 0.001f * (float) sampleRate);
        reset();
    }

    void reset()
    {
        pv_.reset(); gr_.reset(); spring_.reset(0.f); smooth_ = 0.f; actual_ = 0.f; dw_ = 0;
        for (int c = 0; c < 2; ++c) std::fill(dly_[c].begin(), dly_[c].end(), 0.f);
        mix_ = (p_.engine == EngineType::Granular || cfg_.lowLatency) ? 1.f : 0.f;
    }

    void setParams(const CoreParams& p) { p_ = p; }
    // Jump the gesture model straight to a pitch (no glide). Used when a harmonizer voice starts.
    void snapPitch(float st) { spring_.reset(st); smooth_ = st; actual_ = st; }
    void setTransport(double bpm, double ppq, bool playing) { lfo_.setTransport(bpm, ppq, playing); }
    void setTransportPlayState(double bpm, bool playing) { lfo_.setTransportPlayState(bpm, playing); }
    int  getLatencySamples() const { return latency_; }
    float getActualPitchSemitones() const { return actual_; }   // for the UI's "actual pitch" arc

    void process(float* const* io, int numSamples)
    {
        int done = 0;
        while (done < numSamples) {
            const int n = std::min(cfg_.maxBlock, numSamples - done);
            float* ptr[2] = { io[0] + done, nch_ > 1 ? io[1] + done : nullptr };
            chunk(ptr, n);
            done += n;
        }
    }

    // Warm the internal state from input history without producing audible output (the
    // caller discards it). Only the engine that will actually be heard is run: harmonizer
    // voices always use the phase vocoder, so priming skips the granular engine and the
    // engine mix. A chord onset therefore does not pay for the full dual-engine path
    // once per starting voice.
    void prime(float* const* io, int numSamples)
    {
        int done = 0;
        while (done < numSamples) {
            const int n = std::min(cfg_.maxBlock, numSamples - done);
            float* ptr[2] = { io[0] + done, nch_ > 1 ? io[1] + done : nullptr };
            primeChunk(ptr, n);
            done += n;
        }
    }

private:
    static float clampSt(float s, float lim) { return std::clamp(s, -lim, lim); }

    // Advance the gesture model and LFO and fill the per-sample pitch ratio buffers.
    // Shared by chunk() and primeChunk() so a primed voice has exactly the pitch state
    // it would have had after running those samples for real.
    void fillRatios(int n)
    {
        spring_.setNormalized(p_.spring, p_.mass, p_.damping);
        lfo_.setShape(p_.lfoShape); lfo_.setFreeRateHz(p_.lfoRateHz); lfo_.setSyncBeatsPerCycle(p_.lfoSyncBeats);
        const float rOff = (p_.stereo == StereoMode::Independent && nch_ > 1) ? p_.rightOffsetSemitones : 0.f;
        const float target = clampSt(p_.pitchSemitones, 24.f);
        const float smCoef = 1.f - std::exp (-1.f / (std::max (0.1f, p_.glideMs) * 0.001f * (float) sr_));
        for (int i = 0; i < n; ++i) {
            float x;
            if (p_.gestureEnabled) x = spring_.tick(target);
            else { smooth_ += smCoef * (target - smooth_); x = smooth_; }
            actual_ = x;
            float st = x + lfo_.tick() * p_.lfoDepthSemitones;
            if (p_.pitchSnap) st = std::round(st);
            ratio_[0][(size_t) i] = std::exp2(clampSt(st, 24.f) / 12.f);
            if (nch_ > 1) ratio_[1][(size_t) i] = std::exp2(clampSt(st + rOff, 24.f) / 12.f);
        }
    }

    void primeChunk(float* const* io, int n)
    {
        fillRatios(n);
        const float* rp[2] = { ratio_[0].data(), ratio_[1].data() };

        if (cfg_.lowLatency) {          // granular is the audible engine there
            gr_.setAlignment(p_.granularAlign);
            gr_.process(io, io, n, rp);
            return;
        }

        pv_.setLockChannels(p_.stereo == StereoMode::Linked);
        pv_.setPreserveFormants(p_.preserveFormants);
        pv_.setFormantRatio(std::exp2(std::clamp(p_.formantSemitones, -12.f, 12.f) / 12.f));
        pv_.process(io, io, n, rp);
    }

    void chunk(float* const* io, int n)
    {
        fillRatios(n);
        const float* rp[2] = { ratio_[0].data(), ratio_[1].data() };
        float* pvo[2] = { pvOut_[0].data(), pvOut_[1].data() };
        float* gro[2] = { grOut_[0].data(), grOut_[1].data() };

        if (cfg_.lowLatency) {          // granular is the audible engine there
            gr_.setAlignment(p_.granularAlign);
            gr_.process(io, gro, n, rp);
            for (int c = 0; c < nch_; ++c) std::copy(gro[c], gro[c] + n, io[c]);
            return;
        }

        if (p_.granularPathEnabled)
            gr_.process(io, gro, n, rp);

        pv_.setLockChannels(p_.stereo == StereoMode::Linked);
        pv_.setPreserveFormants(p_.preserveFormants);
        pv_.setFormantRatio(std::exp2(std::clamp(p_.formantSemitones, -12.f, 12.f) / 12.f));
        pv_.process(io, pvo, n, rp);

        if (! p_.granularPathEnabled) {   // PV-only: no engine mix, no delay compensation
            for (int c = 0; c < nch_; ++c) std::copy(pvo[c], pvo[c] + n, io[c]);
            return;
        }

        const float mixTarget = p_.engine == EngineType::Granular ? 1.f : 0.f;
        for (int i = 0; i < n; ++i) {
            mix_ += std::clamp(mixTarget - mix_, -fadeStep_, fadeStep_);
            for (int c = 0; c < nch_; ++c) {          // delay the granular path to line up with the PV
                float g = gro[c][i];
                if (comp_ > 0) {
                    float* d = dly_[c].data();
                    const float delayed = d[(dw_ - comp_) & dmask_];
                    d[dw_ & dmask_] = g; g = delayed;
                }
                io[c][i] = pvo[c][i] * (1.f - mix_) + g * mix_;
            }
            dw_ = (dw_ + 1) & dmask_;   // wrap inside the delay ring: a forever-growing int would overflow
        }
    }

    CoreConfig cfg_; CoreParams p_;
    double sr_ = 48000.0; int nch_ = 2, comp_ = 0, latency_ = 0, dmask_ = 0, dw_ = 0;
    float fadeStep_ = 0.001f, mix_ = 0.f, smooth_ = 0.f, actual_ = 0.f;
    PhaseVocoderEngine pv_; GranularEngine gr_; SpringMassDamper spring_; TempoLFO lfo_;
    std::vector<float> ratio_[2], pvOut_[2], grOut_[2], dly_[2];
};

} // namespace pitcho
