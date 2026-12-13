#pragma once

// Effecto perform engine, ported to OPK.
//
// Provenance: `E:\VST PLUGINS\Effecto\Source\Engine.h` (the JUCE plugin's
// allocation-free perform engine). The DSP is reused verbatim; only the JUCE
// substrate was replaced:
//
//   juce::String / juce::StringArray   -> fixed-size char arrays + module bitset
//   juce::AudioBuffer<float> ring     -> two std::vector<float> channels
//   juce::SpinLock (routing)          -> seqlock snapshot, no locks on audio
//   std::atomic<std::shared_ptr> bank -> seqlock transfer into an engine-owned
//                                       Bank (no refcounts or frees on audio)
//   juce::MathConstants / jlimit etc  -> local constants and helpers
//
// The audio thread never allocates, locks or frees: bank and routing updates
// are published by the message thread under a seqlock and copied into
// audio-owned storage at block start; the active gesture is copied into its
// own fixed-size slot when it starts, so a later bank edit cannot invalidate it.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace effecto {

constexpr int kSlots = 24;
constexpr int kMaxModules = 16;
// The original UI's own limits (src/lib/gestureDoc.ts): 4 lanes, 8 points per
// lane, 18-character names, 3 stages per pad. Fixed capacities keep the bank a
// small POD so it can be snapshotted on the audio thread.
constexpr int kMaxLanes = 4;
constexpr int kMaxPoints = 8;
constexpr int kIdLen = 24;
constexpr int kNameLen = 24;

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kHalfPi = 1.57079632679489661923f;
constexpr double kTwoPiD = 6.28318530717958647692;

inline float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
inline float clampValue(float lo, float hi, float v) { return v < lo ? lo : v > hi ? hi : v; }
inline double clampValue(double lo, double hi, double v) { return v < lo ? lo : v > hi ? hi : v; }

inline float dbToGain(float db) { return std::pow(10.0f, db * 0.05f); }
inline float gainToDb(float gain, float floorDb = -60.0f) {
    return gain <= 0.0f ? floorDb
                       : clampValue(floorDb, 6.0f, 20.0f * std::log10(std::max(gain, 1.0e-6f)));
}

// ---- modules ---------------------------------------------------------------

enum ModuleBit : std::uint32_t {
    kModStutter = 1u << 0,
    kModGlitch = 1u << 1,
    kModVarispeed = 1u << 2,
    kModTape = 1u << 3,
    kModFilter = 1u << 4,
    kModDegrade = 1u << 5,
    kModRing = 1u << 6,
    kModGate = 1u << 7,
    kModSlicer = 1u << 8,
    kModPhaser = 1u << 9,
    kModFlutter = 1u << 10,
    kModComb = 1u << 11,
    kModShaper = 1u << 12,
    kModSpace = 1u << 13,
    kModDrop = 1u << 14,
};

constexpr int kModuleCount = 15;

inline const char* moduleId(int index) {
    static const char* const kIds[kModuleCount] = {
        "stutter", "glitch", "varispeed", "tape",   "filter", "degrade", "ring", "gate",
        "slicer",  "phaser", "flutter",   "comb",   "shaper", "space",   "drop",
    };
    return index >= 0 && index < kModuleCount ? kIds[index] : "";
}

inline std::uint32_t moduleBit(std::string_view id) {
    for (int i = 0; i < kModuleCount; ++i) {
        if (id == moduleId(i)) return 1u << i;
    }
    return 0u;
}

// ---- gesture bank ----------------------------------------------------------

// Plain aggregates: no default member initialisers, so `Bank` stays trivially
// constructible (value-initialisation is a memset) and MSVC Debug does not
// generate thousands of tiny constructor calls for the 24-slot bank.
struct LanePoint {
    float t, v, curve;
};

struct Lane {
    char paramId[kIdLen];
    int shape; // 0 linear, 1 hold, 2 stairs, 3 pulse, 4 halfSine
    int pointCount;
    LanePoint points[kMaxPoints];
};

struct GestureData {
    int slot;
    char name[kNameLen];
    std::uint32_t modules;
    float lengthBeats;
    int release; // 0 cut, 1 finish, 2 hold, 3 grid
    int laneCount;
    Lane lanes[kMaxLanes];
};

struct Bank {
    GestureData gestures[kSlots];
    bool present[kSlots];
};

// ---- routing snapshot ------------------------------------------------------

struct RoutingEntry {
    std::uint32_t bit = 0;
    bool bypassed = false;
};

struct RoutingTable {
    int count = 0;
    RoutingEntry entries[kMaxModules] {};
};

// ---- seqlock transfer (single writer: message thread) ----------------------

template <typename T> class SeqTransfer {
  public:
    // Message thread only.
    void publish(const T& value) noexcept {
        const std::uint32_t s = seq_.load(std::memory_order_relaxed);
        seq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        pending_ = value;
        std::atomic_thread_fence(std::memory_order_release);
        seq_.store(s + 2, std::memory_order_release);
    }

    // Audio thread only. Copies a consistent snapshot into `out`. The copy is
    // validated in a private scratch first: `out` is never written from a
    // torn snapshot.
    bool consume(T& out) noexcept {
        const std::uint32_t s1 = seq_.load(std::memory_order_acquire);
        if ((s1 & 1u) != 0u || s1 == consumed_) return false;
        scratch_ = pending_;
        std::atomic_thread_fence(std::memory_order_acquire);
        const std::uint32_t s2 = seq_.load(std::memory_order_acquire);
        if (s1 != s2) return false;
        consumed_ = s1;
        out = scratch_;
        return true;
    }

  private:
    T pending_;
    T scratch_;
    std::atomic<std::uint32_t> seq_ { 0 };
    std::uint32_t consumed_ = 0;
};

// ---- lanes -----------------------------------------------------------------

inline float evalLane(const Lane& lane, float t) {
    if (lane.pointCount <= 0) return 0.0f;

    const float x = clamp01(t);
    const LanePoint* a = &lane.points[0];

    if (x <= a->t) return a->v;

    for (int i = 1; i < lane.pointCount; ++i) {
        const auto& b = lane.points[i];

        if (x <= b.t) {
            const float span = b.t - a->t;
            const float u = span <= 0.0f ? 1.0f : (x - a->t) / span;
            const float curve = b.curve > 0.0f ? b.curve : 1.0f;

            switch (lane.shape) {
            case 1: return a->v;
            case 2: return a->v + (b.v - a->v) * (std::floor(u * 4.0f) / 4.0f);
            case 3: return u < 0.5f ? a->v : b.v;
            case 4: return a->v + (b.v - a->v) * std::sin(kHalfPi * u);
            default: return a->v + (b.v - a->v) * std::pow(u, curve);
            }
        }

        a = &b;
    }

    return lane.points[lane.pointCount - 1].v;
}

// ---- parameters ------------------------------------------------------------

enum Param : int {
    sDiv, sFeel, sGate, sRev,
    gChop, gSkip, gRev, gSeed,
    vRate, vCurve, vMix,
    rFreq, rFM, rRes,
    cutoff, resonance, drive,
    bits, rate, noise,
    dropLen, dropDepth, dropCurve,
    tRate, tCurve, tMix,
    gtDiv, gtLen, gtMix,
    phRate, phDepth, phFb,
    slDiv, slDepth, slMix,
    fRate, fDepth, fMix,
    cFreq, cFb, cMix,
    shDrive, shTone, shMix,
    spSize, spDamp, spMix,
    triggerQuantize, mix, intensity, macroRate, sync, midiThru, output,
    numParams
};

// Permanent OPK string IDs (lowercase). Index == Param.
inline const std::array<const char*, numParams>& paramIds() {
    static const std::array<const char*, numParams> ids {
        "sdiv", "sfeel", "sgate", "srev",
        "gchop", "gskip", "grev", "gseed",
        "vrate", "vcurve", "vmix",
        "rfreq", "rfm", "rres",
        "cutoff", "resonance", "drive",
        "bits", "rate", "noise",
        "droplen", "dropdepth", "dropcurve",
        "trate", "tcurve", "tmix",
        "gtdiv", "gtlen", "gtmix",
        "phrate", "phdepth", "phfb",
        "sldiv", "sldepth", "slmix",
        "frate", "fdepth", "fmix",
        "cfreq", "cfb", "cmix",
        "shdrive", "shtone", "shmix",
        "spsize", "spdamp", "spmix",
        "triggerquantize", "mix", "intensity", "macrorate", "sync", "midithru", "output"
    };
    return ids;
}

inline const char* paramId(Param p) { return paramIds()[(std::size_t) p]; }

// ---- DSP building blocks ---------------------------------------------------

struct SVF {
    float ic1 = 0.0f, ic2 = 0.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;

    void set(float fc, float q, double sampleRate) {
        fc = clampValue(20.0f, (float) sampleRate * 0.45f, fc);
        const float g = std::tan(kPi * fc / (float) sampleRate);
        const float k = 1.0f / std::max(0.5f, q);
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    float lp(float x) {
        const float v3 = x - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        return v2;
    }
};

struct DelayLine {
    std::vector<float> buf;
    int idx = 0;

    void prepare(int n) {
        buf.assign((std::size_t) std::max(2, n), 0.0f);
        idx = 0;
    }

    float read(int delay) const {
        const int n = (int) buf.size();
        int i = idx - std::clamp(delay, 1, n - 1);
        while (i < 0) i += n;
        return buf[(std::size_t) i];
    }

    float readFrac(float delay) const {
        const int n = (int) buf.size();
        if (n <= 2) return 0.0f;

        const float d = clampValue(1.0f, (float) n - 2.0f, delay);
        double pos = (double) idx - (double) d;
        while (pos < 0.0) pos += (double) n;

        const int i0 = (int) pos;
        const int i1 = (i0 + 1) % n;
        const float f = (float) (pos - i0);
        return buf[(std::size_t) i0] + (buf[(std::size_t) i1] - buf[(std::size_t) i0]) * f;
    }

    void write(float v) {
        if (! buf.empty()) {
            buf[(std::size_t) idx] = v;
            idx = (idx + 1) % (int) buf.size();
        }
    }
};

// ---- engine ----------------------------------------------------------------

/**
 * Allocation-free perform engine. It owns the ring buffer, evaluates gesture
 * lanes, and applies the routed effect modules to live input.
 *
 * Message-thread entry points (trigger/release/stop/setBank/setRouting) are
 * lock-free: events go through an SPSC queue and the bank/routing are published
 * through seqlocks the audio thread copies at block start.
 */
class Engine {
  public:
    using NormFn = std::function<float(int)>;
    using ConvertFn = std::function<float(int, float)>;

    void prepare(double sampleRate, int maxBlockSize) {
        sr = sampleRate;
        (void) maxBlockSize;

        std::memset(&bank_, 0, sizeof(bank_));
        std::memset(&activeGestureData, 0, sizeof(activeGestureData));

        ringLen = std::max(1024, (int) std::ceil(4.0 * sr));
        for (auto& channel : ringData) channel.assign((std::size_t) ringLen, 0.0f);
        ringChannels = 2;
        writePos = 0;

        // Output protection: peaks are caught on the sample they appear, so the
        // release is the only coefficient needed.
        limRelease = std::exp(-1.0f / (0.08f * (float) std::max(1.0, sr)));
        limGain = 1.0f;

        for (auto& d : combDelay) d.prepare((int) (sr * 0.25));
        for (auto& d : flutterDelay) d.prepare((int) (sr * 0.06));

        // Fixed comb/all-pass lengths at this sample rate.
        for (int i = 0; i < 4; ++i)
            revCombLen[i] = std::max(2, (int) (revCombLens[i] * (sr / 44100.0)));
        for (int i = 0; i < 2; ++i)
            revApLen[i] = std::max(2, (int) (revApLens[i] * (sr / 44100.0)));
        for (int ch = 0; ch < 2; ++ch) {
            for (int i = 0; i < 4; ++i)
                revComb[ch][i].prepare((int) (revCombLens[i] * (sr / 44100.0)));
            for (int i = 0; i < 2; ++i)
                revAp[ch][i].prepare((int) (revApLens[i] * (sr / 44100.0)));
        }

        reset();
    }

    void reset() {
        for (auto& channel : ringData) std::fill(channel.begin(), channel.end(), 0.0f);
        writePos = 0;
        perfMode = 0;
        perfWet = 0.0f;
        activeSlot = -1;
        activeGesture = nullptr;
        phase = 0.0f;
        elapsed = 0.0;
        holding = false;
        pendingSlot = -1;
        pendingDelay = 0.0;
        heldNote = -1;
        perfLfo = 0.0;
        phLfo = 0.0;
        varOffA = 2.0;
        varOffB = 2.0;
        varFade = 0.0;
        releasing = false;
        fadingOut = false;
        chainFade = 0.0f;
        capturedSamples = 0;
        for (auto& d : combDelay) d.idx = 0;
        for (auto& d : flutterDelay) d.idx = 0;
        resetGestureState();
    }

    // Clears every per-gesture stateful value so a trigger always starts from a
    // known state instead of inheriting gain ramps, deglitch holds or slice
    // timing from the previous gesture (or from before the last stop).
    void resetGestureState() {
        stutterGain = 1.0f;
        gateGain = 1.0f;
        degHoldL = 0.0f;
        degHoldR = 0.0f;
        degPhase = 1.0; // capture on the very first degraded sample
        degMakeup = 1.0f;
        degLpL = 0.0f;
        degLpR = 0.0f;
        degPreEnv = 0.0f;
        degPostEnv = 0.0f;
        ringPrevL = 0.0f;
        ringPrevR = 0.0f;
        combLpL = 0.0f;
        combLpR = 0.0f;
        shEnv = 0.0f;
        shOutEnv = 0.0f;
        degSv1L = SVF {};
        degSv1R = SVF {};
        degSv2L = SVF {};
        degSv2R = SVF {};
        degFcCached = 0.0f;
        filtFcCached = -1.0f;
        filtQCached = -1.0f;
        spaceSizeCached = -1.0f;
        sliceTick = 0;
        varRateStart = -1.0f; // captured from the lane on the first processed sample
        rateTick = 0;
        varOffA = 2.0;
        varOffB = 2.0;
        varFade = 0.0;
        perfPos = 0.0;
        perfOffset = 2.0;
        perfSkip = false;
        perfReverse = false;
    }

    void setParamAccess(NormFn normIn, ConvertFn convertIn) {
        normFn = std::move(normIn);
        convertFn = std::move(convertIn);
    }

    // Message thread: snapshots for the next audio block.
    void setBank(const Bank& b) { bankTransfer_.publish(b); }

    void setRouting(const std::vector<std::string>& chain,
                    const std::vector<std::string>& bypassed) {
        RoutingTable next;
        for (const auto& id : chain) {
            const std::uint32_t bit = moduleBit(id);
            if (bit == 0u || next.count >= kMaxModules) continue;
            bool duplicate = false;
            for (int i = 0; i < next.count; ++i)
                if (next.entries[i].bit == bit) duplicate = true;
            if (duplicate) continue;
            bool off = false;
            for (const auto& b : bypassed)
                if (b == id) off = true;
            next.entries[next.count++] = RoutingEntry{bit, off};
        }
        routingTransfer_.publish(next);
    }

    void setDictator(float v) { dictator.store(clamp01(v)); }

    // Message thread -> audio thread event queue.
    void enqueueTrigger(int slot) { push(0, slot); }
    void enqueueRelease(int slot) { push(1, slot); }
    void enqueueStop(int slot) { push(2, slot); }

    void noteOn(int note) { pendingNoteOn.store(note); }
    void noteOff(int note) { pendingNoteOff.store(note); }

    void process(float* left, float* right, int numSamples, double bpmIn, double ppqIn,
                 bool hostPlayingIn) {
        bpm = clampValue(20.0, 300.0, bpmIn > 0.0 ? bpmIn : lastBpm.load());
        lastBpm.store(bpm);
        ppq = ppqIn;
        hostPlaying = hostPlayingIn;

        // Pick up bank/routing edits published since the last block.
        bankTransfer_.consume(bank_);
        routingTransfer_.consume(audioRouting_);

        readParams();

        if (left == nullptr || numSamples <= 0 || ringLen <= 0) return;

        // Resolve queued UI events with fresh parameter values.
        drainQueue();
        applyLaneValues();

        // MIDI from the processor for this block.
        const int noteOnNow = pendingNoteOn.exchange(-1);
        if (noteOnNow >= 0) {
            const int slot = noteOnNow - 24;
            if (slot >= 0 && slot < kSlots) {
                heldNote = noteOnNow;
                requestTrigger(slot);
            }
        }
        const int noteOffNow = pendingNoteOff.exchange(-1);
        if (noteOffNow >= 0) {
            const int slot = noteOffNow - 24;
            if (slot >= 0 && slot < kSlots) {
                if (heldNote == noteOffNow) heldNote = -1;
                releaseSlot(slot);
            }
        }

        const float dryMix = clamp01(mod[mix]);
        const float outGain = dbToGain(mod[output]);

        float peakIn = 0.0f, peakOut = 0.0f;
        const float* inL = left;
        const float* inR = right != nullptr ? right : left;
        float* outL = left;
        float* outR = right;

        for (int n = 0; n < numSamples; ++n) {
            // Pending quantised trigger.
            if (pendingSlot >= 0) {
                pendingDelay -= 1.0;
                if (pendingDelay <= 0.0) start(pendingSlot, gestureBeatSec());
            }

            const float dryL = inL[n];
            const float dryR = inR[n];
            peakIn = std::max(peakIn, std::max(std::abs(dryL), std::abs(dryR)));

            if (activeGesture != nullptr && (n & 31) == 0) applyLaneValues();

            // Buffer capture always runs so gestures can reach back in time.
            ringData[0][(std::size_t) writePos] = dryL;
            ringData[1][(std::size_t) writePos] = dryR;
            writePos = (writePos + 1) % ringLen;
            if (capturedSamples < ringLen) ++capturedSamples;
            bufferPos.store((float) writePos / (float) ringLen);

            float l = dryL, r = dryR;

            if (activeGesture != nullptr) advanceGesture(gestureBeatSec());

            // The chain keeps running through a short fade after the gesture
            // ends, otherwise filter/degrade/ring/space snap back to dry and
            // click. The gesture stays alive until the fade reaches zero.
            if (activeGesture != nullptr || fadingOut) {
                if (fadingOut)
                    chainFade = std::max(0.0f, chainFade - 1.0f / (float) (0.006 * sr));
                else
                    chainFade = std::min(1.0f, chainFade + 1.0f / (float) (0.004 * sr));

                processChain(l, r);

                l = dryL + (l - dryL) * chainFade;
                r = dryR + (r - dryR) * chainFade;

                if (fadingOut && chainFade <= 0.0f) clearGesture();
            }

            // Global dry/wet and output trim.
            l = dryL + (l - dryL) * dryMix;
            r = dryR + (r - dryR) * dryMix;
            l *= outGain;
            r *= outGain;

            // Output protection: a peak limiter at -0.1 dBFS. Without it a hot
            // chain plus 0 dB trim overshoots full scale and clips the host bus.
            // The gain drops on the same sample a peak appears, so the ceiling is
            // guaranteed with no look-ahead, and recovers over ~80 ms.
            const float peak = std::max(std::abs(l), std::abs(r));
            const float limitTarget = peak > kCeiling ? kCeiling / peak : 1.0f;
            limGain = limitTarget < limGain
                          ? limitTarget
                          : limGain + (limitTarget - limGain) * (1.0f - limRelease);
            l *= limGain;
            r *= limGain;

            outL[n] = l;
            if (outR != nullptr) outR[n] = r;

            peakOut = std::max(peakOut, std::max(std::abs(l), std::abs(r)));
        }

        updateMeters(peakIn, peakOut);
        phaseOut.store(activeGesture != nullptr ? phase : 0.0f);
        activeSlotAtomic.store(activeSlot);
        heldNoteAtomic.store(heldNote);
    }

    // ---- telemetry ---------------------------------------------------------
    float getInDb(int ch) const { return ch == 0 ? inDbL.load() : inDbR.load(); }
    float getOutDb(int ch) const { return ch == 0 ? outDbL.load() : outDbR.load(); }
    float getBufferPos() const { return bufferPos.load(); }
    int getActiveSlot() const { return activeSlotAtomic.load(); }
    float getPhase() const { return phaseOut.load(); }
    int getHeldNote() const { return heldNoteAtomic.load(); }
    double getTempo() const { return lastBpm.load(); }

    bool isActive() const { return activeSlotAtomic.load() >= 0; }

  private:
    void push(int type, int slot) {
        const int w = qWrite.load(std::memory_order_relaxed);
        const int r = qRead.load(std::memory_order_acquire);
        if (w - r >= (int) queue.size()) return;
        queue[(std::size_t) (w % (int) queue.size())] = {type, slot};
        qWrite.store(w + 1, std::memory_order_release);
    }

    void drainQueue() {
        int r = qRead.load(std::memory_order_relaxed);
        const int w = qWrite.load(std::memory_order_acquire);
        while (r != w) {
            const auto e = queue[(std::size_t) (r % (int) queue.size())];
            if (e.type == 0) requestTrigger(e.slot);
            else if (e.type == 1) releaseSlot(e.slot);
            else stopSlot(e.slot);
            ++r;
        }
        qRead.store(r, std::memory_order_release);
    }

    void readParams() {
        for (int i = 0; i < numParams; ++i) {
            baseNorm[i] = normFn ? clamp01(normFn(i)) : 0.0f;
            base[i] = convertFn ? convertFn(i, baseNorm[i]) : 0.0f;
            mod[i] = base[i];
        }
    }

    static int findParam(const char* id) {
        for (int i = 0; i < numParams; ++i)
            if (std::strcmp(id, paramId((Param) i)) == 0) return i;
        return -1;
    }

    float eff(Param p) const { return mod[(int) p]; }

    void applyLaneValues() {
        if (activeGesture == nullptr) return;

        for (int i = 0; i < numParams; ++i) mod[i] = base[i];

        const float depth = clampValue(0.0f, 2.0f, base[(int) intensity] * dictator.load());

        // Varispeed Curve and Tape Curve bend when the rate lanes' ramp arrives,
        // by warping the phase those two lanes are read at. 0.5 leaves the lane
        // exactly as written (k = 1), lower values hold the starting rate and
        // then snap, higher values move early. Warping time instead of blending
        // the rate keeps both ends on the lane's own values.
        const float curve = clamp01(eff(hasModule(kModTape) ? tCurve : vCurve));
        const float kCurve = clampValue(0.25f, 4.0f, std::pow(4.0f, 1.0f - 2.0f * curve));
        const float ratePhase = std::pow(clampValue(0.0f, 1.0f, phase), kCurve);

        for (int li = 0; li < activeGesture->laneCount; ++li) {
            const auto& lane = activeGesture->lanes[li];
            const int p = findParam(lane.paramId);
            if (p < 0) continue;

            const bool rateLane = std::strcmp(lane.paramId, "vrate") == 0 ||
                                  std::strcmp(lane.paramId, "trate") == 0;
            const float v = evalLane(lane, rateLane ? ratePhase : phase);
            const float n = clamp01(baseNorm[p] + (v - baseNorm[p]) * depth);
            mod[p] = convertFn ? convertFn(p, n) : n;
        }
    }

    float beatSecFor(double b) const {
        return (float) (60.0 / (eff(sync) >= 0.5f ? clampValue(20.0, 300.0, b) : 90.0));
    }

    // Macro Rate multiplies gesture speed: the same lanes and slice divisions
    // run at a different tempo without touching the host grid.
    float gestureBeatSec() const {
        const float rateScale = clampValue(0.25f, 4.0f, eff(macroRate));
        return beatSecFor(bpm) / rateScale;
    }

    float quantiseBeats() const {
        static const float options[5] = {0.0f, 0.25f, 0.5f, 1.0f, 2.0f};
        const int idx = std::clamp((int) std::lround(eff(triggerQuantize)), 0, 4);
        return options[idx];
    }

    void requestTrigger(int slot) {
        if (slot < 0 || slot >= kSlots) return;
        if (! bank_.present[(std::size_t) slot]) return;

        const float q = quantiseBeats();
        if (q > 0.0f && ! (pendingSlot >= 0 && pendingSlot == slot)) {
            pendingSlot = slot;
            const double beatSec = 60.0 / (eff(sync) >= 0.5f ? bpm : 90.0);
            double waitBeats = (double) q;

            if (hostPlaying && ppq >= 0.0) {
                const double next = std::ceil((ppq + 1.0e-9) / q) * q;
                waitBeats = std::max(0.0, next - ppq);
            }

            pendingDelay = waitBeats * beatSec * sr;
            return;
        }

        start(slot, gestureBeatSec());
    }

    void start(int slot, float beatSec) {
        if (slot < 0 || slot >= kSlots || ! bank_.present[(std::size_t) slot]) return;

        pendingSlot = -1;
        pendingDelay = 0.0;

        activeGestureData = bank_.gestures[(std::size_t) slot];
        activeGesture = &activeGestureData;
        activeSlot = slot;
        phase = 0.0f;
        elapsed = 0.0;
        beatsElapsed = 0.0;
        holding = false;
        releasing = false;
        endAt = -1.0;
        lengthSamples = std::max(1.0, (double) activeGesture->lengthBeats * beatSec * sr);
        releaseMode = activeGesture->release;
        // Glitch Seed: slot and seed together decide the take, so the same seed
        // always renders the same one.
        {
            const std::uint32_t seedBits =
                (std::uint32_t) std::lround(clampValue(0.0f, 999.0f, eff(gSeed)));
            perfRng = 0x9e3779b9u ^ ((std::uint32_t) (slot + 1) * 2654435761u) ^
                      ((seedBits + 1u) * 40503u);

            if (perfRng == 0u) perfRng = 0x9e3779b9u;
        }
        fadingOut = false; // chainFade is left alone so a retrigger ramps smoothly

        resetGestureState();
        setupPerformer(beatSec);
    }

    bool hasModule(std::uint32_t bit) const {
        return activeGesture != nullptr && (activeGesture->modules & bit) != 0u;
    }

    int sliceSamplesFor(float beatSec) const {
        static const float beatsPerDiv[5] = {1.0f, 0.5f, 0.25f, 0.125f, 0.0625f};
        const int divIdx = std::clamp((int) std::lround(eff(sDiv)), 0, 4);
        const int feel = std::clamp((int) std::lround(eff(sFeel)), 0, 2);
        const float feelMul = feel == 1 ? (2.0f / 3.0f) : feel == 2 ? 1.5f : 1.0f;
        const int samples = (int) (beatsPerDiv[divIdx] * feelMul * beatSec * (float) sr);
        return std::clamp(samples, 64, std::max(64, ringLen / 2));
    }

    void setupPerformer(float beatSec) {
        perfMode = 0;
        perfWet = 0.0f;
        perfPos = 0.0;
        perfOffset = 2.0;
        perfSkip = false;
        perfReverse = false;

        if (activeGesture == nullptr) return;

        const bool var = hasModule(kModVarispeed) || hasModule(kModTape);

        if (var) {
            perfMode = 3;
            const float r =
                clampValue(0.02f, 2.0f, hasModule(kModTape) ? eff(tRate) : eff(vRate));
            perfRate = r;

            // A head above unity needs material ahead of it, so start it back
            // by enough runway to play ~0.35 s before it reaches the write head.
            varOffA = r > 1.0f ? runwayFor(r) : 2.0;
            varOffB = varOffA;
            varFade = 0.0;
            return;
        }

        if (hasModule(kModStutter) || hasModule(kModGlitch)) {
            perfMode = hasModule(kModStutter) ? 1 : 2;
            perfLen = sliceSamplesFor(beatSec);
            perfLoopStart = writePos - perfLen;
            while (perfLoopStart < 0) perfLoopStart += ringLen;
            perfPos = perfLoopStart;
            perfReverse = eff(sRev) >= 0.5f;
        }
    }

    void onSliceBoundary() {
        if (perfMode != 2) return;

        auto rnd = [this]() {
            perfRng ^= perfRng << 13;
            perfRng ^= perfRng >> 17;
            perfRng ^= perfRng << 5;
            return (float) (perfRng & 0xffffff) / (float) 0xffffff;
        };

        perfSkip = rnd() < clamp01(eff(gSkip));
        perfReverse = rnd() < clamp01(eff(gRev));

        if (rnd() < clamp01(eff(gChop))) {
            const int span = std::max(perfLen, ringLen / 2);
            perfLoopStart =
                writePos - perfLen - (int) (rnd() * (float) std::max(1, span));
            while (perfLoopStart < 0) perfLoopStart += ringLen;
            perfPos = perfLoopStart;
        }
    }

    float readRing(int ch, double pos) const {
        const int n = ringLen;
        if (n <= 1) return 0.0f;

        while (pos < 0.0) pos += n;
        pos = std::fmod(pos, (double) n);

        const int i0 = (int) pos;
        const int i1 = (i0 + 1) % n;
        const float f = (float) (pos - i0);
        const float* d = ringData[(std::size_t) std::min(ch, ringChannels - 1)].data();
        return d[i0] + (d[i1] - d[i0]) * f;
    }

    void advanceGesture(float beatSec) {
        if (activeGesture == nullptr) return;

        const bool sampled = perfMode != 0;
        const bool bufferModule = hasModule(kModStutter) || hasModule(kModGlitch) ||
                                  hasModule(kModVarispeed) || hasModule(kModTape);

        perfLfo += kTwoPiD / sr;
        phLfo += kTwoPiD * (double) std::max(0.01f, eff(phRate)) / sr;

        // Follow the division lane while the gesture runs; without this, the
        // slice length would be frozen at the value read at trigger time.
        if ((perfMode == 1 || perfMode == 2) && (sliceTick++ & 31) == 0) {
            const int target = sliceSamplesFor(beatSec);
            const int behind = (((writePos - (int) perfPos) % ringLen) + ringLen) % ringLen;

            // A slice anchored into ring space that has not been written yet
            // (right after load) can only yield silence: pull it onto the audio
            // that has actually been captured.
            const bool stale = behind > std::min(capturedSamples, ringLen);

            if (std::abs(target - perfLen) > 16 || stale) {
                const double rel =
                    (perfPos - (double) perfLoopStart) / (double) std::max(1, perfLen);
                perfLen = target;
                perfLoopStart = writePos - perfLen;
                while (perfLoopStart < 0) perfLoopStart += ringLen;
                perfPos = (double) perfLoopStart +
                          clampValue(0.0, 0.999, rel) * (double) perfLen;
            }
        }

        if (! holding) {
            elapsed += 1.0;
            beatsElapsed += 1.0 / (beatSec * sr);

            if (endAt >= 0.0 && elapsed >= endAt) {
                stopNow();
                return;
            }

            if (! releasing && lengthSamples > 0.0) {
                phase = (float) clampValue(0.0, 1.0, elapsed / lengthSamples);

                if (elapsed >= lengthSamples && releaseMode != 2) {
                    stopNow();
                    return;
                }
            }
        }

        if (releasing) {
            perfWet = std::max(0.0f, perfWet - 1.0f / (float) (0.02 * sr));
            if (perfWet <= 0.0f) stopNow();
        } else if (sampled || bufferModule) {
            perfWet = std::min(1.0f, perfWet + 1.0f / (float) (0.004 * sr));
        }
    }

    void stopNow() {
        if (releasing) {
            // Do not tear the gesture down yet: the process loop fades the
            // chain out and calls clearGesture() when the fade lands.
            if (! fadingOut) {
                fadingOut = true;
                activeSlot = -1;
            }
        } else {
            releasing = true;
        }
    }

    void clearGesture() {
        activeSlot = -1;
        activeGesture = nullptr;
        perfMode = 0;
        perfWet = 0.0f;
        holding = false;
        releasing = false;
        fadingOut = false;
        chainFade = 0.0f;
        phase = 0.0f;
    }

    void releaseSlot(int slot) {
        if (pendingSlot == slot) {
            pendingSlot = -1;
            pendingDelay = 0.0;
            if (heldNote == 24 + slot) heldNote = -1;
            return;
        }

        if (slot < 0 || slot != activeSlot || activeGesture == nullptr) return;

        if (heldNote == 24 + slot) heldNote = -1;

        if (releaseMode == 0) {
            stopNow();
            return;
        }

        if (releaseMode == 2) {
            holding = true;
            return;
        }

        if (releaseMode == 3) {
            const float beatSec = (float) beatSecFor(bpm);
            const float q = std::max(0.25f, quantiseBeats());
            const double grid = q * beatSec * sr;
            const double pos = elapsed;
            endAt = std::ceil((pos + 1.0) / grid) * grid;
        }
    }

    void stopSlot(int slot) {
        if (pendingSlot == slot) {
            pendingSlot = -1;
            pendingDelay = 0.0;
            if (heldNote == 24 + slot) heldNote = -1;
            return;
        }

        if (slot == activeSlot) stopNow();
    }

    // ---- chain --------------------------------------------------------------

    // Samples of material a varispeed head needs behind it to play for ~0.35 s
    // at rates above unity.
    double runwayFor(float rate) const {
        return clampValue(16.0, std::min(sr * 0.25, (double) ringLen * 0.3),
                          (double) (rate - 1.0f) * sr * 0.35);
    }

    static float saturate(float x) { return std::tanh(clampValue(-4.0f, 4.0f, x)); }

    void processChain(float& l, float& r) {
        bool performDone = false;
        const RoutingTable& rt = audioRouting_;

        for (int i = 0; i < rt.count; ++i) {
            const std::uint32_t id = rt.entries[i].bit;
            if (rt.entries[i].bypassed) continue;

            if ((id & (kModStutter | kModGlitch | kModVarispeed | kModTape)) != 0u) {
                if (! performDone) {
                    performDone = true;
                    processPerform(l, r);
                }
                continue;
            }

            if (id == kModFilter && hasModule(kModFilter)) {
                const float fc = clampValue(20.0f, (float) sr * 0.45f, eff(cutoff));
                const float driveGain = 1.0f + eff(drive) * 12.0f;

                // RES is a Q: the parameter itself is ranged 0.71..8, which is
                // what a 24 dB cascade can honestly label.
                const float q = clampValue(0.71f, 8.0f, eff(resonance));

                // Coefficients depend only on cutoff and Q, both of which move a
                // lane step at a time, so they are recomputed only when needed.
                if (std::abs(fc - filtFcCached) > 0.5f || std::abs(q - filtQCached) > 1.0e-3f) {
                    filtFcCached = fc;
                    filtQCached = q;
                    svfL.set(fc, q, sr);
                    svfR.set(fc, q, sr);
                    svf2L.set(fc, 0.7071f, sr);
                    svf2R.set(fc, 0.7071f, sr);
                }

                // Two cascaded stages: 24 dB/oct instead of 12.
                l = svf2L.lp(svfL.lp(saturate(l * driveGain) / driveGain));
                r = svf2R.lp(svfR.lp(saturate(r * driveGain) / driveGain));
            } else if (id == kModDegrade && hasModule(kModDegrade)) {
                const float bitsNow = clampValue(2.0f, 16.0f, eff(bits));
                const float rateNow = clampValue(0.2f, 48.0f, eff(rate));
                const float levels = std::pow(2.0f, bitsNow - 1.0f);

                // Fractional sample-and-hold: at 48 kHz it updates per sample, at
                // 2 kHz it holds each value for ~22 samples.
                degPhase += (double) (rateNow * 1000.0f) / sr;

                if (degPhase >= 1.0) {
                    degPhase -= std::floor(degPhase);
                    degHoldL = std::round(l * levels) / levels;
                    degHoldR = std::round(r * levels) / levels;
                }

                // Reconstruct after the hold with a 24 dB/oct low-pass instead
                // of a single pole, so the sample-and-hold images stay out.
                const float fcPost = clampValue(400.0f, (float) sr * 0.45f, rateNow * 900.0f);

                if (std::abs(fcPost - degFcCached) > 2.0f) {
                    degFcCached = fcPost;
                    degSv1L.set(fcPost, 0.7071f, sr);
                    degSv1R.set(fcPost, 0.7071f, sr);
                    degSv2L.set(fcPost, 0.7071f, sr);
                    degSv2R.set(fcPost, 0.7071f, sr);
                }

                degLpL = degSv2L.lp(degSv1L.lp(degHoldL));
                degLpR = degSv2R.lp(degSv1R.lp(degHoldR));

                const float preMag = 0.5f * (std::abs(degHoldL) + std::abs(degHoldR));
                const float postMag = 0.5f * (std::abs(degLpL) + std::abs(degLpR));

                degPreEnv += (preMag - degPreEnv) * 0.01f;
                degPostEnv += (postMag - degPostEnv) * 0.01f;

                const float makeupTarget =
                    degPostEnv > 1.0e-5f ? clampValue(1.0f, 3.5f, degPreEnv / degPostEnv) : 1.0f;
                degMakeup += (makeupTarget - degMakeup) * 0.002f;

                l = degLpL * degMakeup;
                r = degLpR * degMakeup;

                if (eff(noise) > 0.0f) {
                    noiseRng ^= noiseRng << 13;
                    noiseRng ^= noiseRng >> 17;
                    noiseRng ^= noiseRng << 5;
                    const float n = ((float) (noiseRng & 0xffff) / 32768.0f - 1.0f) *
                                    eff(noise) * 0.35f;
                    noiseLpL += (n - noiseLpL) * 0.15f;
                    noiseLpR += (n - noiseLpR) * 0.15f;
                    l += noiseLpL;
                    r += noiseLpR;
                }
            } else if (id == kModRing && hasModule(kModRing)) {
                const float f = std::max(10.0f, eff(rFreq));
                const float fm = eff(rFM);

                ringPhaseL += (double) f * (1.0 + fm * std::sin(perfLfo)) / sr;
                ringPhaseR += (double) f * (1.0 + fm * std::sin(perfLfo + 1.7)) / sr;
                if (ringPhaseL > 1.0) ringPhaseL -= 1.0;
                if (ringPhaseR > 1.0) ringPhaseR -= 1.0;

                // RES is feedback around the modulator, the topology mda's
                // RingMod uses to give the tone a resonant, metallic tail.
                const float fb = clampValue(0.0f, 0.95f, (eff(rRes) - 0.5f) / 19.5f);

                ringPrevL = clampValue(
                    -4.0f, 4.0f,
                    (fb * ringPrevL + l) * std::sin((float) ringPhaseL * kTwoPi));
                ringPrevR = clampValue(
                    -4.0f, 4.0f,
                    (fb * ringPrevR + r) * std::sin((float) ringPhaseR * kTwoPi));

                l = ringPrevL;
                r = ringPrevR;
            } else if (id == kModGate && hasModule(kModGate)) {
                static const float divisions[4] = {1.0f, 0.5f, 0.25f, 0.125f};
                const int div = std::clamp((int) std::lround(eff(gtDiv)), 0, 3);
                const float gateLen = clamp01(eff(gtLen));
                const float beatsIn =
                    (float) (beatsElapsed / std::max(0.0001, (double) divisions[div]));
                const float frac = beatsIn - std::floor(beatsIn);
                const float target = frac < gateLen ? 1.0f : 0.0f;
                gateGain += (target - gateGain) * 0.008f;
                const float mixNow = clamp01(eff(gtMix));
                l = l * (1.0f - mixNow) + l * gateGain * mixNow;
                r = r * (1.0f - mixNow) + r * gateGain * mixNow;
            } else if (id == kModSlicer && hasModule(kModSlicer)) {
                static const float divisions[4] = {1.0f, 0.5f, 0.25f, 0.125f};
                const int div = std::clamp((int) std::lround(eff(slDiv)), 0, 3);
                const float beatsIn =
                    (float) (beatsElapsed / std::max(0.0001, (double) divisions[div]));
                const float frac = beatsIn - std::floor(beatsIn);
                const float depth = clamp01(eff(slDepth));
                const float g = frac < 0.5f ? 1.0f : 1.0f - depth;
                const float mixNow = clamp01(eff(slMix));
                l = l * (1.0f - mixNow) + l * g * mixNow;
                r = r * (1.0f - mixNow) + r * g * mixNow;
            } else if (id == kModPhaser && hasModule(kModPhaser)) {
                const float lfo = 0.5f + 0.5f * std::sin((float) phLfo);
                const float freq = 180.0f + lfo * 2200.0f * clamp01(eff(phDepth));
                const float t = std::tan(kPi * std::min(freq, (float) sr * 0.45f) / (float) sr);
                const float a = (t - 1.0f) / (t + 1.0f);
                const float feedback = clamp01(eff(phFb)) * 0.75f;

                for (int ch = 0; ch < 2; ++ch) {
                    float& signal = ch == 0 ? l : r;
                    auto& z = phZ[ch];
                    float x = signal + phFeedback[ch] * feedback;

                    for (int s = 0; s < 4; ++s) {
                        const float y = -a * x + z[(std::size_t) s];
                        z[(std::size_t) s] = x + a * y;
                        x = y;
                    }

                    phFeedback[ch] = x;

                    // A phaser only produces notches when the all-pass output is
                    // summed with the dry signal; the sum sits +1.5 dB hot at
                    // 100% wet, so trim it back to unity.
                    signal = 0.42f * (signal + x);
                }
            } else if (id == kModFlutter && hasModule(kModFlutter)) {
                const float rateNow = std::max(0.01f, eff(fRate));
                const float depth = clamp01(eff(fDepth));
                const float wobble = std::sin((float) perfLfo * rateNow) * depth * 0.004f;
                // Fractional read: rounding the wobble to whole samples
                // quantised the pitch drift into a near-static delay.
                const float delay = std::max(1.0f, (0.006f + wobble) * (float) sr);
                const float mixNow = clamp01(eff(fMix));
                const float wetL = flutterDelay[0].readFrac(delay);
                const float wetR = flutterDelay[1].readFrac(delay);
                flutterDelay[0].write(l);
                flutterDelay[1].write(r);
                l = l * (1.0f - mixNow) + wetL * mixNow;
                r = r * (1.0f - mixNow) + wetR * mixNow;
            } else if (id == kModComb && hasModule(kModComb)) {
                const int delay = std::max(2, (int) ((float) sr / std::max(20.0f, eff(cFreq))));
                const float feedback = clampValue(0.0f, 0.95f, eff(cFb));
                const float mixNow = clamp01(eff(cMix));
                const float wetL = combDelay[0].read(delay);
                const float wetR = combDelay[1].read(delay);

                // Damp the feedback path, otherwise high feedback rings brittle
                // and metallic instead of tuned.
                combLpL += (wetL - combLpL) * 0.3f;
                combLpR += (wetR - combLpR) * 0.3f;

                combDelay[0].write(l + combLpL * feedback);
                combDelay[1].write(r + combLpR * feedback);
                l = l * (1.0f - mixNow) + wetL * mixNow;
                r = r * (1.0f - mixNow) + wetR * mixNow;
            } else if (id == kModShaper && hasModule(kModShaper)) {
                // Drive is normalised by the running input level, so the control
                // bends the signal into saturation instead of acting as volume.
                const float inMag = 0.5f * (std::abs(l) + std::abs(r));
                shEnv += (inMag - shEnv) * 0.0005f;

                const float env = std::max(1.0e-4f, shEnv);

                // 0.4 puts the useful range back on the dB dial.
                const float drive = dbToGain(eff(shDrive) * 0.4f);
                const float gain = clampValue(1.0f, 60.0f, (drive * 0.5f) / env);

                const float toneFreq = 300.0f + clamp01(eff(shTone)) * 14000.0f;
                const float coeff = 1.0f - std::exp(-kTwoPi * toneFreq / (float) sr);
                const float mixNow = clamp01(eff(shMix));

                shaperLpL += (std::tanh(l * gain) - shaperLpL) * coeff;
                shaperLpR += (std::tanh(r * gain) - shaperLpR) * coeff;

                // Drive changes texture, not level: the shaped envelope is
                // normalised back to the input envelope.
                shOutEnv += (0.5f * (std::abs(shaperLpL) + std::abs(shaperLpR)) - shOutEnv) *
                            0.0005f;
                const float autoGain = shEnv / std::max(1.0e-4f, shOutEnv);

                l = l * (1.0f - mixNow) + shaperLpL * autoGain * mixNow;
                r = r * (1.0f - mixNow) + shaperLpR * autoGain * mixNow;
            } else if (id == kModSpace && hasModule(kModSpace)) {
                const float size = clamp01(eff(spSize));
                const float damp = clamp01(eff(spDamp));
                const float mixNow = clamp01(eff(spMix));

                // Size is a decay-time control, not a raw feedback value: it maps
                // to an RT60 of 0.35 s (plate) .. 6 s (hall) and each comb's
                // feedback is derived from its own length. All of it depends on
                // size alone, so it is computed when size moves.
                if (std::abs(size - spaceSizeCached) > 1.0e-4f) {
                    spaceSizeCached = size;

                    const float rtSec = 0.35f + 5.65f * std::pow(size, 1.7f);

                    for (int c = 0; c < 4; ++c) {
                        const float combSec = (float) revCombLens[c] / 44100.0f;
                        spaceFb[c] = clampValue(0.0f, 0.97f, std::exp(-6.907755f * combSec / rtSec));
                    }

                    // A quarter power of the decay about the mid setting flattens
                    // the level across the range and still leaves long halls a
                    // little quieter than plates.
                    spaceWetGain = 1.5f * std::pow(2.03f / rtSec, 0.25f);
                }

                for (int ch = 0; ch < 2; ++ch) {
                    float& signal = ch == 0 ? l : r;
                    float wet = 0.0f;

                    for (int c = 0; c < 4; ++c) {
                        auto& line = revComb[ch][c];
                        float v = line.read(revCombLen[c]);
                        revDamp[ch][c] += (v - revDamp[ch][c]) * (1.0f - damp * 0.85f);
                        v = revDamp[ch][c];

                        line.write(signal * 0.25f + v * spaceFb[c]);
                        wet += v;
                    }

                    wet *= 0.25f;

                    for (int a = 0; a < 2; ++a) {
                        auto& ap = revAp[ch][a];
                        const float v = ap.read(revApLen[a]);
                        ap.write(wet + v * 0.5f);
                        wet = v - wet;
                    }

                    signal = signal * (1.0f - mixNow) + wet * spaceWetGain * mixNow;
                }
            } else if (id == kModDrop && hasModule(kModDrop)) {
                const float depth = clamp01(eff(dropDepth));
                const float curve = std::max(0.05f, eff(dropCurve));

                // Drop Length is the cut window in beats; the envelope closes
                // along the curve across dropLen beats and re-opens on that
                // boundary, so re-entry lands on the next downbeat.
                const double dropBeats = (double) clampValue(0.25f, 4.0f, eff(dropLen));
                const double x = beatsElapsed / std::max(0.25, dropBeats);
                const float closeEnv = (float) std::pow(clampValue(0.0, 1.0, x), curve);

                // One eighth of a beat of return, so the re-entry is a snap
                // rather than a click.
                const float reopen = (float) clampValue(0.0, 1.0, (x - 1.0) / 0.125);
                const float env = closeEnv * (1.0f - reopen);
                const float gain = std::pow(std::max(0.0f, 1.0f - depth * env), 1.6f);
                const float openness = std::max(0.02f, 1.0f - depth * env);
                const float fc = 60.0f + 14000.0f * std::pow(openness, 2.5f);

                dropSvL.set(fc, 0.8f, sr);
                dropSvR.set(fc, 0.8f, sr);

                l = dropSvL.lp(l) * gain;
                r = dropSvR.lp(r) * gain;
            }
        }
    }

    void processPerform(float& l, float& r) {
        if (perfMode == 0 || perfWet <= 0.0f) return;

        float wetL = l;
        float wetR = r;
        float warm = 1.0f;
        float mixAmt = perfWet;

        // After load the ring is short: reading past what has been captured
        // returns silence, so blend towards dry until the window is filled.
        const int filled = std::min(capturedSamples, ringLen);

        // Reads a ring position, substituting dry for the part of the window
        // that has not been captured yet.
        const float warmRamp = (float) std::max(1.0, 0.01 * sr);

        auto readHead = [&](int ch, double behind) {
            // Only trust the ring once the whole window is captured; until then
            // the read would be zeros, so stay on dry. The 10 ms ramp after that
            // keeps the switch from cracking.
            const float ready =
                clampValue(0.0f, 1.0f, (float) (filled - (int) behind) / warmRamp);
            const float s = readRing(ch, (double) writePos - behind);
            return s * ready + (ch == 0 ? l : r) * (1.0f - ready);
        };

        if (perfMode == 3) {
            // Varispeed / tape. The read head trails the write head by a
            // movable offset: below 1x that offset grows (the tape falls
            // behind), above 1x it shrinks and would run into the write head,
            // so a second head takes over with a short crossfade.
            const bool tape = hasModule(kModTape);
            const float rateNow =
                clampValue(0.02f, 2.0f, tape ? eff(tRate) : eff(vRate));

            // The rate the lane holds at the top of the gesture, read on the
            // first processed sample: start() runs before the lanes are
            // evaluated, so asking there would capture the dial, not the lane.
            if (rateTick++ == 0) {
                varRateStart = rateNow;

                // setupPerformer only saw the dial, not the lane's first value,
                // so a gesture that opens above unity gets its runway here.
                if (varRateStart > 1.0f && varOffA < 8.0) {
                    varOffA = runwayFor(varRateStart);
                    varOffB = varOffA;
                    varFade = 0.0;
                }
            }

            perfRate = rateNow;
            mixAmt = perfWet * clamp01(eff(tape ? tMix : vMix));

            const double step = 1.0 - (double) rateNow;
            const double maxOff = std::max(8.0, (double) ringLen - 64.0);

            varOffA = clampValue(2.0, maxOff, varOffA + step);

            if (varFade <= 0.0) {
                const bool caughtUp = rateNow > 1.0f && varOffA < 8.0;
                const bool tooLate = varOffA > maxOff - 1.0;

                if (caughtUp || tooLate) {
                    varOffB = runwayFor(rateNow);
                    varFadeTotal = std::max(2.0, 0.005 * sr);
                    varFade = varFadeTotal;
                }
            }

            if (varFade > 0.0) {
                varOffB = clampValue(2.0, maxOff, varOffB + step);
                const float m = (float) (1.0 - varFade / varFadeTotal);
                const float a = 1.0f - m;

                wetL = readHead(0, varOffA) * a + readHead(0, varOffB) * m;
                wetR = readHead(1, varOffA) * a + readHead(1, varOffB) * m;

                varFade -= 1.0;

                if (varFade <= 0.0) {
                    varFade = 0.0;
                    varOffA = varOffB;
                }
            } else {
                wetL = readHead(0, varOffA);
                wetR = readHead(1, varOffA);
            }

            if (tape) {
                wetL = saturate(wetL * 1.8f) / 1.8f;
                wetR = saturate(wetR * 1.8f) / 1.8f;
            }
        } else {
            const bool glitch = perfMode == 2;

            if (perfReverse) {
                perfPos -= 1.0;
                if (perfPos < (double) perfLoopStart) {
                    perfPos = (double) (perfLoopStart + perfLen - 1);
                    if (glitch) onSliceBoundary();
                }
            } else {
                perfPos += 1.0;
                if (perfPos >= (double) (perfLoopStart + perfLen)) {
                    perfPos = (double) perfLoopStart;
                    if (glitch) onSliceBoundary();
                }
            }

            if (glitch && perfSkip) {
                wetL = 0.0f;
                wetR = 0.0f;
            } else {
                wetL = readRing(0, perfPos);
                wetR = readRing(1, perfPos);
                const int behindNow = (((writePos - (int) perfPos) % ringLen) + ringLen) % ringLen;
                warm = clampValue(0.0f, 1.0f, (float) (filled - behindNow) / warmRamp);

                if (perfMode == 1) {
                    const float rel = (float) (perfPos - (double) perfLoopStart) /
                                      (float) std::max(1, perfLen);
                    const float gate = clamp01(eff(sGate));
                    const float target = rel < gate ? 1.0f : 0.0f;
                    stutterGain += (target - stutterGain) * 0.012f;
                    wetL *= stutterGain;
                    wetR *= stutterGain;
                }
            }
        }

        l = l * (1.0f - mixAmt) + (wetL * warm + l * (1.0f - warm)) * mixAmt;
        r = r * (1.0f - mixAmt) + (wetR * warm + r * (1.0f - warm)) * mixAmt;
    }

    void updateMeters(float peakIn, float peakOut) {
        const float inDb = gainToDb(peakIn);
        const float outDb = gainToDb(peakOut);

        auto glide = [](std::atomic<float>& target, float next) {
            const float prev = target.load();
            target.store(next > prev ? next : std::max(next, prev - 1.5f));
        };

        glide(inDbL, inDb);
        glide(inDbR, inDb);
        glide(outDbL, outDb);
        glide(outDbR, outDb);
    }

    double sr = 44100.0;
    double bpm = 128.0, ppq = 0.0;
    std::atomic<double> lastBpm { 128.0 };
    bool hostPlaying = false;

    std::array<std::vector<float>, 2> ringData;
    int ringChannels = 0;
    int ringLen = 1;
    int writePos = 0;

    NormFn normFn;
    ConvertFn convertFn;

    SeqTransfer<Bank> bankTransfer_;
    Bank bank_;
    GestureData activeGestureData;
    const GestureData* activeGesture = nullptr;

    SeqTransfer<RoutingTable> routingTransfer_;
    RoutingTable audioRouting_;

    float base[numParams] {}, mod[numParams] {}, baseNorm[numParams] {};
    std::atomic<float> dictator { 1.0f };

    struct Event {
        int type = 0;
        int slot = -1;
    };
    std::array<Event, 128> queue {};
    std::atomic<int> qWrite { 0 }, qRead { 0 };

    std::atomic<int> pendingNoteOn { -1 }, pendingNoteOff { -1 };

    int activeSlot = -1;
    int heldNote = -1;
    double elapsed = 0.0, lengthSamples = 0.0, endAt = -1.0;
    double beatsElapsed = 0.0;
    float phase = 0.0f;
    int releaseMode = 1;
    bool holding = false;
    bool releasing = false;
    int pendingSlot = -1;
    double pendingDelay = 0.0;

    // performer
    int perfMode = 0;
    double perfPos = 0.0, perfOffset = 2.0;
    double varOffA = 2.0, varOffB = 2.0, varFade = 0.0, varFadeTotal = 1.0;
    int perfLoopStart = 0, perfLen = 1;
    int sliceTick = 0;
    bool perfReverse = false, perfSkip = false;
    float perfWet = 0.0f, perfRate = 1.0f, varRateStart = 1.0f;
    int rateTick = 0;
    int capturedSamples = 0;
    float chainFade = 0.0f;
    bool fadingOut = false;
    std::uint32_t perfRng = 1;
    double perfLfo = 0.0;

    // modules
    SVF svfL, svfR, svf2L, svf2R, dropSvL, dropSvR;
    float degHoldL = 0.0f, degHoldR = 0.0f, degMakeup = 1.0f;
    double degPhase = 0.0;
    std::uint32_t noiseRng = 0x1234567u;
    float noiseLpL = 0.0f, noiseLpR = 0.0f;
    double ringPhaseL = 0.0, ringPhaseR = 0.0;
    float stutterGain = 1.0f;
    float gateGain = 1.0f;

    // Final safety stage, -0.1 dBFS (see the mix loop).
    static constexpr float kCeiling = 0.989f;
    float limGain = 1.0f;
    float limRelease = 0.999f;
    float ringPrevL = 0.0f, ringPrevR = 0.0f;
    float degLpL = 0.0f, degLpR = 0.0f;
    float degPreEnv = 0.0f, degPostEnv = 0.0f;
    float combLpL = 0.0f, combLpR = 0.0f;
    double phLfo = 0.0;
    float phZ[2][4] {};
    float phFeedback[2] {};
    DelayLine combDelay[2];
    DelayLine flutterDelay[2];
    float shaperLpL = 0.0f, shaperLpR = 0.0f;
    float shEnv = 0.0f, shOutEnv = 0.0f;
    SVF degSv1L, degSv1R, degSv2L, degSv2R;
    float degFcCached = 0.0f;
    float filtFcCached = -1.0f, filtQCached = -1.0f;
    float spaceSizeCached = -1.0f, spaceWetGain = 1.5f, spaceFb[4] {};
    int revCombLen[4] {};
    int revApLen[2] {};

    static constexpr int revCombLens[4] = {1557, 1617, 1491, 1422};
    static constexpr int revApLens[2] = {225, 556};
    DelayLine revComb[2][4];
    DelayLine revAp[2][2];
    float revDamp[2][4] {};

    std::atomic<float> inDbL { -60.0f }, inDbR { -60.0f }, outDbL { -60.0f }, outDbR { -60.0f };
    std::atomic<float> bufferPos { 0.0f }, phaseOut { 0.0f };
    std::atomic<int> activeSlotAtomic { -1 }, heldNoteAtomic { -1 };
};

} // namespace effecto
