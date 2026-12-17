// Harmonizer.h - polyphonic harmony on top of PitchShifterCore.
//
//  Midi mode     : every held note is a voice; shift = note - referenceNote (optionally snapped to the
//                  scale), with per-voice gain envelope, velocity, stereo spread and glide on steal.
//  Diatonic mode : a YIN tracker follows the (monophonic) input; each enabled voice sits N scale steps
//                  away from the sung note ("3rd above" = +2, "5th above" = +4, "3rd below" = -2 ...).
//                  With snapDiatonicToScale the harmony lands exactly on scale notes even if the
//                  input is out of tune. Voices gate with the voiced/unvoiced decision.
//
// Timing: everything is aligned to the phase-vocoder latency. The dry signal is delayed to match, and a
// voice that starts is "primed" with the recent input history so it sounds immediately on note-on
// instead of N samples later.
//
// Real-time safe: all memory is allocated in prepare(). MIDI events must be sorted by sample offset.
#pragma once
#include "PitchDetector.h"
#include "PitchShifterCore.h"
#include "Scale.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace pitcho {

struct MidiEvent {
    enum class Type { NoteOn, NoteOff, AllNotesOff };
    int sample = 0; Type type = Type::NoteOn; int note = 60; float velocity = 1.f;
};

enum class HarmonizerMode { Midi, Diatonic };

struct DiatonicVoice { bool enabled = false; int degreeOffset = 2; float detuneCents = 0.f; float level = 1.f; float pan = 0.f; };

struct HarmonizerConfig { int channels = 2; int maxBlock = 1024; int maxVoices = 4; int fftSize = 0; int overlap = 4; };

struct HarmonizerParams {
    static constexpr int kMaxVoices = 8;
    HarmonizerMode mode = HarmonizerMode::Midi;
    bool primeCap = true;                // bound voice priming per block (see process())
    int rootPitchClass = 0; ScaleType scale = ScaleType::Major;
    int referenceNote = 60;               // MIDI note that means "no shift"
    bool snapMidiToScale = false;
    bool snapDiatonicToScale = true;
    float dryLevel = 1.f, wetLevel = 1.f;
    bool preserveFormants = true;
    float glide = 0.3f;                   // 0 = fast, 1 = slow pitch glide of voices
    float stereoSpread = 0.6f;            // 0..1
    float pitchBendSemitones = 0.f;       // global bend applied to all voices
    float attackMs = 8.f, releaseMs = 120.f;
    DiatonicVoice diatonic[kMaxVoices];
};

class Harmonizer {
public:
    void prepare(double sampleRate, const HarmonizerConfig& cfg)
    {
        sr_ = sampleRate; nch_ = std::clamp(cfg.channels, 1, 2); maxBlock_ = cfg.maxBlock;
        nv_ = std::clamp(cfg.maxVoices, 1, HarmonizerParams::kMaxVoices);
        CoreConfig cc; cc.channels = nch_; cc.maxBlock = cfg.maxBlock; cc.fftSize = cfg.fftSize; cc.overlap = cfg.overlap;
        for (int v = 0; v < nv_; ++v) { voices_[v].core.prepare(sampleRate, cc); }
        latency_ = voices_[0].core.getLatencySamples();
        primeLen_ = latency_ + latency_ / 2;
        int hr = 1; while (hr < primeLen_ + latency_ + cfg.maxBlock + 16) hr <<= 1;
        hmask_ = hr - 1;
        for (int c = 0; c < 2; ++c) {
            hist_[c].assign((size_t) hr, 0.f); inBuf_[c].assign((size_t) cfg.maxBlock, 0.f);
            vbuf_[c].assign((size_t) cfg.maxBlock, 0.f); wet_[c].assign((size_t) cfg.maxBlock, 0.f);
            primeBuf_[c].assign((size_t) primeLen_, 0.f);
        }
        mono_.assign((size_t) cfg.maxBlock, 0.f);
        det_.prepare(sampleRate);
        normCoef_ = 1.f - std::exp(-1.f / (0.02f * (float) sampleRate));
        reset();
    }

    void reset()
    {
        for (int v = 0; v < nv_; ++v) { voices_[v].core.reset(); voices_[v].running = false; voices_[v].pendingPrime = false; voices_[v].env = 0.f; voices_[v].target = 0.f; voices_[v].note = -1; }
        for (int c = 0; c < 2; ++c) std::fill(hist_[c].begin(), hist_[c].end(), 0.f);
        histCount_ = 0; age_ = 0; norm_ = 1.f; det_.reset(); havePitch_ = false; unvoicedSamples_ = 0; lastEst_ = 0;
    }

    void setParams(const HarmonizerParams& p)
    {
        if (p.mode != p_.mode) {                       // leaving a mode: release its voices
            for (int v = 0; v < nv_; ++v) voices_[v].target = 0.f;
            havePitch_ = false; unvoicedSamples_ = 1 << 30;
        }
        p_ = p; scale_.set(p.rootPitchClass, p.scale);
    }

    int  getLatencySamples() const { return latency_; }
    int  activeVoices() const { int n = 0; for (int v = 0; v < nv_; ++v) if (voices_[v].running && voices_[v].target > 0.f) ++n; return n; }
    float detectedMidi() const { return det_.midi(); }
    bool  inputVoiced() const { return det_.voiced(); }

    // MPE-style per-note bend in semitones (Midi mode).
    void setNoteBend(int note, float semitones) { for (int v = 0; v < nv_; ++v) if (voices_[v].note == note) voices_[v].bend = semitones; }

    void process(float* const* io, int n, const MidiEvent* ev = nullptr, int nev = 0)
    {
        // Priming a voice costs ~1.5 x latency samples of processing, so cap how many
        // voices may prime per block: a big chord then spreads over the next blocks
        // instead of spiking past the block budget. Voices queued here play one or more
        // blocks late (bounded by voice count / kPrimesPerBlock), but with a full prime.
        // p_.primeCap = false restores priming every starting voice in the onset block.
        primeBudget_ = p_.primeCap ? kPrimesPerBlock : nv_;
        servicePendingPrimes();

        int pos = 0, ei = 0;
        while (pos < n) {
            while (ei < nev && ev[ei].sample <= pos) apply(ev[ei++]);
            int end = std::min(n, pos + maxBlock_);
            if (ei < nev) end = std::min(end, std::max(pos + 1, ev[ei].sample));
            segment(io, pos, end - pos);
            pos = end;
        }
        while (ei < nev) apply(ev[ei++]);
    }

private:
    struct Voice {
        PitchShifterCore core; bool running = false, pendingPrime = false; float env = 0.f, target = 0.f, vel = 1.f;
        int note = -1; std::int64_t age = 0; float shift = 0.f, bend = 0.f, pan = 0.f;
    };

    float pitchFor(const Voice& v) const { return std::clamp(v.shift + v.bend + p_.pitchBendSemitones, -24.f, 24.f); }

    void pushParams(Voice& v)
    {
        CoreParams cp; cp.pitchSemitones = pitchFor(v); cp.preserveFormants = p_.preserveFormants;
        cp.engine = EngineType::PhaseVocoder; cp.granularPathEnabled = false;   // harmonizer voices are PV-only
        cp.stereo = StereoMode::Linked; cp.gestureEnabled = true;
        cp.spring = 1.f - 0.45f * p_.glide; cp.mass = 0.15f; cp.damping = 0.9f;
        v.core.setParams(cp);
    }

    // Feed the last primeLen_ input samples (ending at absolute index endAbs) through a fresh voice so its
    // engines are in the same state as if they had been running all along. The output is discarded, so
    // core.prime() runs only the audible engine (the phase vocoder) instead of the dual-engine path.
    void prime(Voice& v, std::int64_t endAbs)
    {
        pushParams(v); v.core.reset(); v.core.snapPitch(pitchFor(v));
        for (int c = 0; c < nch_; ++c)
            for (int i = 0; i < primeLen_; ++i) {
                const std::int64_t a = endAbs - primeLen_ + i;
                primeBuf_[c][(size_t) i] = a < 0 ? 0.f : hist_[c][(size_t) (a & hmask_)];
            }
        float* ptr[2] = { primeBuf_[0].data(), nch_ > 1 ? primeBuf_[1].data() : nullptr };
        v.core.prime(ptr, primeLen_);
        v.running = true; v.env = 0.f;
    }

    float panFor(int slot) const { return nv_ > 1 ? p_.stereoSpread * (2.f * (float) slot / (float) (nv_ - 1) - 1.f) : 0.f; }

    void apply(const MidiEvent& e)
    {
        if (e.type == MidiEvent::Type::AllNotesOff) { for (int v = 0; v < nv_; ++v) if (p_.mode == HarmonizerMode::Midi) voices_[v].target = 0.f; return; }
        if (p_.mode != HarmonizerMode::Midi) return;
        if (e.type == MidiEvent::Type::NoteOff) {
            for (int v = 0; v < nv_; ++v) if (voices_[v].note == e.note && voices_[v].target > 0.f) voices_[v].target = 0.f;
            return;
        }
        int slot = -1;
        for (int v = 0; v < nv_; ++v) if (voices_[v].note == e.note) { slot = v; break; }          // retrigger
        if (slot < 0) for (int v = 0; v < nv_; ++v) if (!voices_[v].running && !voices_[v].pendingPrime) { slot = v; break; }   // free voice
        if (slot < 0) {                                                                            // steal: oldest releasing, else oldest
            std::int64_t best = std::numeric_limits<std::int64_t>::max();
            for (int v = 0; v < nv_; ++v) { const std::int64_t k = voices_[v].age + (voices_[v].target > 0.f ? (std::int64_t{ 1 } << 40) : 0); if (k < best) { best = k; slot = v; } }
        }
        Voice& vo = voices_[slot];
        const int nn = p_.snapMidiToScale ? scale_.snap((float) e.note) : e.note;
        vo.note = e.note; vo.shift = (float) (nn - p_.referenceNote); vo.bend = 0.f; vo.vel = std::clamp(e.velocity, 0.f, 1.f);
        vo.target = vo.vel; vo.age = ++age_; vo.pan = panFor(slot);
        if (!vo.running) startVoice(vo, histCount_); else pushParams(vo);   // stolen/retriggered voices just glide
    }

    // Start a not-yet-running voice if this block's priming budget allows it, otherwise
    // queue it: servicePendingPrimes() primes it at the start of a later block.
    void startVoice(Voice& v, std::int64_t endAbs)
    {
        if (primeBudget_ > 0) { --primeBudget_; v.pendingPrime = false; prime(v, endAbs); }
        else                   v.pendingPrime = true;
    }

    void servicePendingPrimes()
    {
        for (int v = 0; v < nv_ && primeBudget_ > 0; ++v)
        {
            Voice& vo = voices_[v];
            if (!vo.pendingPrime) continue;
            if (vo.target <= 0.f) { vo.pendingPrime = false; continue; }   // released before it started
            --primeBudget_;
            prime(vo, histCount_);
            vo.pendingPrime = false;
        }
    }

    void updateDiatonic(int len, std::int64_t segStartAbs)
    {
        const long ec = det_.estimateCount();
        if (ec != lastEst_) {
            lastEst_ = ec;
            if (det_.voiced()) {
                const float m = det_.midi();
                if (!havePitch_ || std::fabs(m - mSm_) > 1.5f) { mSm_ = m; base_ = scale_.snap(m); }
                else { mSm_ += 0.4f * (m - mSm_); if (std::fabs(mSm_ - (float) base_) > 0.65f) base_ = scale_.snap(mSm_); }
                havePitch_ = true; unvoicedSamples_ = 0;
            } else unvoicedSamples_ = std::min(unvoicedSamples_ + det_.hopInputSamples(), 1 << 30);
        } else if (!det_.voiced()) unvoicedSamples_ = std::min(unvoicedSamples_ + len, 1 << 30);
        const bool gate = havePitch_ && unvoicedSamples_ < (int) (0.08 * sr_);
        for (int v = 0; v < nv_; ++v) {
            Voice& vo = voices_[v]; const DiatonicVoice& dv = p_.diatonic[v];
            if (!dv.enabled) { vo.target = 0.f; continue; }
            if (havePitch_) {
                const int t = scale_.step(base_, dv.degreeOffset);
                vo.shift = (p_.snapDiatonicToScale ? (float) t - mSm_ : (float) (t - base_)) + dv.detuneCents * 0.01f;
            }
            vo.pan = std::clamp (panFor (v) + dv.pan, -1.f, 1.f); vo.note = -1; vo.vel = 1.f;
            vo.target = gate ? dv.level : 0.f;
            if (!vo.running && havePitch_ && vo.target > 0.f) startVoice(vo, segStartAbs);
        }
    }

    void segment(float* const* io, int pos, int len)
    {
        const std::int64_t base = histCount_;
        for (int c = 0; c < nch_; ++c)
            for (int i = 0; i < len; ++i) { const float x = io[c][pos + i]; inBuf_[c][(size_t) i] = x; hist_[c][(size_t) ((base + i) & hmask_)] = x; }
        histCount_ += len;

        if (p_.mode == HarmonizerMode::Diatonic) {
            for (int i = 0; i < len; ++i) mono_[(size_t) i] = nch_ > 1 ? 0.5f * (inBuf_[0][(size_t) i] + inBuf_[1][(size_t) i]) : inBuf_[0][(size_t) i];
            det_.push(mono_.data(), len);
            updateDiatonic(len, base);
        }

        for (int c = 0; c < nch_; ++c) std::fill(wet_[c].begin(), wet_[c].begin() + len, 0.f);
        int audible = 0;
        const float upStep = 1.f / std::max(1.f, p_.attackMs * 0.001f * (float) sr_), dnStep = 1.f / std::max(1.f, p_.releaseMs * 0.001f * (float) sr_);
        for (int v = 0; v < nv_; ++v) {
            Voice& vo = voices_[v]; if (!vo.running) continue;
            if (vo.target > 0.f) ++audible;
            pushParams(vo);
            for (int c = 0; c < nch_; ++c) std::copy(inBuf_[c].begin(), inBuf_[c].begin() + len, vbuf_[c].begin());
            float* ptr[2] = { vbuf_[0].data(), nch_ > 1 ? vbuf_[1].data() : nullptr };
            vo.core.process(ptr, len);
            const float ang = (vo.pan + 1.f) * 0.78539816f;
            const float gl = nch_ > 1 ? std::cos(ang) * 1.41421356f : 1.f, gr = nch_ > 1 ? std::sin(ang) * 1.41421356f : 1.f;
            for (int i = 0; i < len; ++i) {
                vo.env += std::clamp(vo.target - vo.env, -dnStep, upStep);
                wet_[0][(size_t) i] += vbuf_[0][(size_t) i] * vo.env * gl;
                if (nch_ > 1) wet_[1][(size_t) i] += vbuf_[1][(size_t) i] * vo.env * gr;
            }
            if (vo.target <= 0.f && vo.env <= 1e-5f) { vo.running = false; vo.note = -1; vo.env = 0.f; }
        }
        const float normTarget = 1.f / std::sqrt((float) std::max(1, audible));
        for (int i = 0; i < len; ++i) {
            norm_ += normCoef_ * (normTarget - norm_);
            const std::int64_t a = base + i - latency_;
            for (int c = 0; c < nch_; ++c) {
                const float dry = a < 0 ? 0.f : hist_[c][(size_t) (a & hmask_)];
                io[c][pos + i] = dry * p_.dryLevel + wet_[c][(size_t) i] * p_.wetLevel * norm_;
            }
        }
    }

    static constexpr int kPrimesPerBlock = 2;   // bound the priming spike on chord onsets
    double sr_ = 48000.0; int nch_ = 2, maxBlock_ = 1024, nv_ = 4, latency_ = 2048, primeLen_ = 3072, hmask_ = 0, primeBudget_ = 0;
    HarmonizerParams p_; Scale scale_; Voice voices_[HarmonizerParams::kMaxVoices];
    std::vector<float> hist_[2], inBuf_[2], vbuf_[2], wet_[2], primeBuf_[2], mono_;
    std::int64_t histCount_ = 0, age_ = 0, lastEst_ = 0; float norm_ = 1.f, normCoef_ = 0.001f;
    PitchDetector det_; bool havePitch_ = false; float mSm_ = 60.f; int base_ = 60; int unvoicedSamples_ = 1 << 30;
};

} // namespace pitcho
