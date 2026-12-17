#pragma once

// Overlay Delay on OPK. The JUCE processor (Overlay-Delay) is re-expressed
// against opk::Plugin with the same parameter ranges, defaults and DSP:
//
//   input -> entry line -> two-stage echo loop (A/B) -> stage character ->
//   width -> output gain -> dry/wet -> output
//
// Styles: Single, Dual, PingPong, Ratio, Rhythm. Modes: Digital, Tape, BBD,
// Pitch, Reverse, Ghost. Groove, feel, accent, ducking, freeze and diffusion
// are the original's. The shared vst-unified layer is dropped (OPK owns the
// standard layer); ChordSync is replaced by the host tempo from the process
// context.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>
#include <synth_foundation/SmoothedValue.h>

#include "OverlayDelayParams.h"
#include "dsp/Biquad.h"
#include "dsp/DelayDsp.h"
#include "dsp/EchoEngine.h"
#include "dsp/Lfo.h"
#include "dsp/VstUnified.h"

// Temporal-Delay's tape engine (vendored). Its JUCE surface is satisfied by
// src/dsp/Csdsp.h.
#include "dsp/TemporalDelayEngine.h"
#include "opk_params.generated.h"
#include "sync/ChordSync.h"

namespace ddsp = ::overlay::delay::dsp;

namespace opk::plugins {

class OverlayDelayPlugin final : public Plugin {
  public:
    OverlayDelayPlugin() noexcept {
        static_assert(opk::generated::kOverlayDelayParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerOverlayDelayParams(params_);
        opk::generated::registerOverlayDelayMeters(meters_);
        meterOutL_ = meters_.find("out.l");
        meterOutR_ = meters_.find("out.r");
        for (int i = 0; i < kNumParams; ++i)
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
    }

    const PluginInfo& info() const noexcept override {
        static const PluginInfo kInfo{opk::generated::kDelayPluginName,
                                      opk::generated::kDelayPluginVendor,
                                      opk::generated::kDelayPluginVersion,
                                      opk::generated::kDelayPluginUniqueId,
                                      false};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }

    void prepare(const PrepareContext& context) override {
        sr = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        blockSize = std::max(1, context.maxBlockSize);

        ringSize = static_cast<int>(kMaxStageMs * 0.001 * sr) + 32;
        for (int c = 0; c < 2; ++c) {
            ringE[c].prepare(ringSize);
            ringA[c].prepare(ringSize);
            ringB[c].prepare(ringSize);
            tapE[c].reset();
            tapA[c].reset();
            tapB[c].reset();
            rhythmReturn[c].reset();
            for (auto& t : rhythmTap) t[c].reset();
        }

        stageA.prepare(sr, blockSize);
        stageB.prepare(sr, blockSize);
        temporalEngine_.prepare(sr, blockSize);
        rng.seed(0x0ec4b0e5u);

        wowL.prepare(sr);
        wowR.prepare(sr);
        flutterL.prepare(sr);
        flutterR.prepare(sr);
        modLfoL.prepare(sr);
        modLfoR.prepare(sr);
        modLfoR.setPhase(0.25);

        wetL.assign(static_cast<std::size_t>(blockSize), 0.0f);
        wetR.assign(static_cast<std::size_t>(blockSize), 0.0f);

        duckEnv = 0.0f;
        inGainSm.setSampleRate(sr);
        inGainSm.setSmoothTimeMs(20.0f);
        inGainSm.setImmediate(gainFromDb(p(kInputGain)));
        outGainSm.setSampleRate(sr);
        outGainSm.setSmoothTimeMs(20.0f);
        outGainSm.setImmediate(gainFromDb(p(kOutput)));

        // Snap the smoothed controls to their current values before the first
        // stage configuration.
        fbSm_ = p(kFeedback);
        mixSm_ = p(kMix);
        widthSm_ = p(kWidth);
        lowCutSm_ = p(kLowCut);
        highCutSm_ = p(kHighCut);
        diffSm_ = p(kDiffusion);

        // Prime the stage configuration.
        ddsp::EchoStage::Settings st;
        buildStageCfg(st);
        stageA.configure(st);
        stageB.configure(st);

        // ChordSync: no group attached until the first process block.
        syncClock_.prepare(sr, std::clamp(static_cast<int>(p(kSyncGroup)), 0, 8) - 1);

        // Shared unified standard layer (present-but-dry: the stock node
        // library is not part of this workspace).
        uniGain.prepare(sr);
        uniGain.reset();
        for (int ch = 0; ch < 2; ++ch) {
            uniOver[ch].setFactor(1);
            uniOver[ch].reset();
            uniDc[ch].prepare(sr);
            uniDry[ch].assign(static_cast<std::size_t>(blockSize), 0.0f);
            uniHot[ch].assign(static_cast<std::size_t>(blockSize * 4 + 64), 0.0f);
        }
        buildUniChain();

        scope_.clear();
        prepared_ = true;
    }

    void reset() override {
        if (!prepared_) return;
        for (int c = 0; c < 2; ++c) {
            ringE[c].reset();
            ringA[c].reset();
            ringB[c].reset();
            tapE[c].reset();
            tapA[c].reset();
            tapB[c].reset();
            rhythmReturn[c].reset();
            for (auto& t : rhythmTap) t[c].reset();
        }
        stageA.reset();
        stageB.reset();
        temporalEngine_.reset();
        duckEnv = 0.0f;
        styleLp_[0] = styleLp_[1] = 0.0f;
        styleHpX_[0] = styleHpX_[1] = 0.0f;
        styleHpY_[0] = styleHpY_[1] = 0.0f;
        modOffsets_ = ModOffsets{};
        lfoPhase_[0] = lfoPhase_[1] = 0.0;
        lfoRandom_[0] = lfoRandom_[1] = 0.0f;
        lfoRandomTarget_[0] = lfoRandomTarget_[1] = 0.0f;
        fbSm_ = p(kFeedback);
        mixSm_ = p(kMix);
        widthSm_ = p(kWidth);
        lowCutSm_ = p(kLowCut);
        highCutSm_ = p(kHighCut);
        diffSm_ = p(kDiffusion);
        scope_.clear();
    }

    // ------------------------------------------------------------ UI extras --
    std::string uiStateJson() override {
        std::vector<Echo> left, right;
        echoPattern(left, right, 8);
        std::string json = "{\"echo\":{\"left\":[";
        appendEchoes(json, left);
        json += "],\"right\":[";
        appendEchoes(json, right);
        json += "]}}";
        return json;
    }

    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        (void)payload;
        if (actionId == "tapTempo") tapTempo();
        else if (actionId == "halveTime") halveTime();
        else if (actionId == "doubleTime") doubleTime();
        else if (actionId != "echoPattern") return {};
        return uiStateJson();
    }

    // -------------------------------------------------------------- process --
    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid() || !prepared_) return;

        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams)
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value),
                    std::memory_order_relaxed);
        }

        const int n = audio.numFrames;
        const int numCh = audio.numChannels;
        if (n == 0 || numCh == 0) return;

        updateModulation(n);

        // Block-rate one-pole smoothing (~20 ms) so automation and preset
        // moves don't step at block boundaries on the controls the echo loop
        // treats as constants.
        {
            const float smoothK =
                1.0f - std::exp(-static_cast<float>(n) / (0.020f * static_cast<float>(sr)));
            const auto smoothTo = [smoothK](float& value, float target) {
                value += (target - value) * smoothK;
            };
            smoothTo(fbSm_, std::clamp(p(kFeedback) + modOffsets_.feedback * 0.5f, 0.0f, 1.2f));
            smoothTo(mixSm_, std::clamp(p(kMix) + modOffsets_.mix * 0.5f, 0.0f, 1.0f));
            smoothTo(widthSm_, std::clamp(p(kWidth), 0.0f, 2.0f));
            smoothTo(lowCutSm_, p(kLowCut) * std::pow(2.0f, modOffsets_.lowCutOct * 3.0f));
            smoothTo(highCutSm_, std::min(20000.0f,
                                         p(kHighCut) * std::pow(2.0f, modOffsets_.highCutOct * 3.0f)));
            smoothTo(diffSm_, std::clamp(p(kDiffusion) + modOffsets_.diffusion * 0.5f, 0.0f, 1.0f));
        }

        const int modeIdx = static_cast<int>(p(kMode));
        const int styleIdx = static_cast<int>(p(kStyle));
        const float ageValue = p(kAge);
        const float pModDepth = p(kModDepth);
        const bool frozen = b(kFreeze);
        const float fb = fbSm_;
        const float duckValue = p(kDuck);
        const float duckThrDb = p(kDuckThreshold);
        const float duckCoeff = std::exp(-1.0f / (p(kDuckRelease) * 0.001f * static_cast<float>(sr)));
        const float widthValue = widthSm_;
        const float mixValue = mixSm_;
        const float grooveAmt = std::clamp(p(kGroove) * 0.01f, -0.5f, 0.5f);
        const float feelSamples = p(kFeel) * 0.001f * static_cast<float>(sr);
        const float accentAmt = std::clamp(p(kAccent) * 0.01f, -1.0f, 1.0f);
        const float gOdd = gainFromDb(6.0f * accentAmt);
        const float gEven = gainFromDb(-6.0f * accentAmt);
        const float rtio = kRatioValues[std::clamp(static_cast<int>(p(kRatio)), 0, 8)];
        inGainSm.setTarget(gainFromDb(p(kInputGain)));
        outGainSm.setTarget(gainFromDb(p(kOutput)));

        // Stage configuration is audio-thread owned.
        ddsp::EchoStage::Settings st;
        buildStageCfg(st);
        stageA.configure(st);
        stageB.configure(st);

        const float rate = p(kModRate);
        style_ = styleProfile();
        styleActive_ = style_.drive > 0.0f || style_.toneHz < 19900.0f ||
                       style_.highPassHz > 21.0f || style_.bitDepth > 0.0f;
        styleLpCoeff_ = 1.0f - std::exp(-2.0f * 3.14159265358979323846f *
                                       std::clamp(style_.toneHz, 200.0f, 20000.0f) /
                                       static_cast<float>(sr));
        styleHpCoeff_ = 1.0f / (1.0f + 2.0f * 3.14159265358979323846f *
                                            std::clamp(style_.highPassHz, 20.0f, 2000.0f) /
                                            static_cast<float>(sr));
        modLfoL.setRate(rate);
        modLfoR.setRate(rate);
        wowL.setRate((0.6f + rate * 0.4f) * style_.wowMul);
        wowR.setRate((0.53f + rate * 0.4f) * style_.wowMul);
        flutterL.setRate((5.5f + rate) * style_.flutterMul);
        flutterR.setRate((6.1f + rate) * style_.flutterMul);

        // One clock for the suite: the host playhead by default, the group
        // leader when Sync Source is "Linked", or a fixed tempo.
        //
        // The sync bus is attached/detached in paramChanged() (message
        // thread), never here: attach maps shared memory and may wait. That
        // thread waits for syncBusInUse_ before unmapping, so the audio side
        // skips the bus for one block while a swap is pending instead of
        // touching a retired mapping.
        bool syncHeld = false;
        {
            const int syncSourceIdx = static_cast<int>(p(kSyncSource));
            chordsync::Transport hostT;
            hostT.sampleRate = sr;
            hostT.bpm = context.transport.bpm > 1.0 ? context.transport.bpm : 120.0;
            hostT.ppq = context.transport.ppqPosition;
            hostT.playing = context.transport.playing;
            hostT.timeSigNum = context.transport.timeSigNumerator;
            hostT.timeSigDen = context.transport.timeSigDenominator;
            hostT.valid = context.transport.bpm > 1.0;
            // Dekker-style hand-off: claim the bus first, then check whether
            // the message thread wants to swap. With seq_cst, either we see
            // the swap (and back off) or it sees our claim (and waits), so the
            // mapping can never be unmapped under a heartbeat.
            syncHeld = true;
            syncBusInUse_.store(true, std::memory_order_seq_cst);
            if (syncBusSwap_.load(std::memory_order_seq_cst)) {
                syncBusInUse_.store(false, std::memory_order_seq_cst);
                syncHeld = false;
            }
            if (syncHeld) {
                syncClock_.update(
                    hostT,
                    syncSourceIdx == 1 ? chordsync::Source::shared
                                       : syncSourceIdx == 2 ? chordsync::Source::internal
                                                            : chordsync::Source::host,
                    static_cast<double>(p(kSyncTempo)));
            }
        }
        const double bpm =
            syncHeld ? syncClock_.bpm() : lastBpm_.load(std::memory_order_relaxed);
        lastBpm_.store(bpm, std::memory_order_relaxed);

        // Echo period and per-stage times (samples). Time modulation is a
        // half-octave swing at full amount; the tap smoothers absorb the steps.
        const float timeScale = std::pow(2.0f, modOffsets_.timeOct * 0.5f);
        const float base =
            static_cast<float>(baseDelayMs(bpm) * 0.001 * sr) * timeScale;
        const bool pingPong = styleIdx == 2;
        const float rScale = (styleIdx == 1 || styleIdx == 3) ? rtio : 1.0f;
        const float dA[2] = {base * (1.0f + grooveAmt), base * rScale * (1.0f + grooveAmt)};
        const float dB[2] = {base * (pingPong ? rtio : 1.0f) * (1.0f - grooveAmt),
                            base * rScale * (1.0f - grooveAmt)};
        const float maxDelay = static_cast<float>(ringSize - 4);

        // Rhythm Echo: taps read the entry line; the pattern recirculates
        // through stage B once per pattern length.
        const bool rhythm = styleIdx == 4;
        RhythmTap rTaps[rhythmMaxTaps];
        const int rCount = rhythm ? rhythmPattern(rTaps) : 0;
        const float rLen = rhythm ? static_cast<float>(rhythmLengthMs(bpm) * 0.001 * sr) : 0.0f;
        const float rOne = p(kRhythmOne);

        using Kind = ddsp::SmoothTap::Kind;
        const Kind kind = modeIdx == 4 ? Kind::snap
                                      : (modeIdx == 1 || modeIdx == 2) ? Kind::glide
                                                                       : Kind::crossfade;
        const float glideK = 1.0f - std::exp(-1.0f / (0.15f * static_cast<float>(sr)));
        const float fadeStep = 1.0f / (0.03f * static_cast<float>(sr));

        const bool bbd = modeIdx == 2, reverse = modeIdx == 4;
        auto readRing = [&](ddsp::SmoothTap& tap, const ddsp::RingDelay& ring, float target,
                            float modFrac) {
            target = std::clamp(target, 1.0f, maxDelay);
            const float v = reverse ? ring.readReverse(static_cast<int>(target))
                                   : tap.read(ring, target, modFrac, kind, glideK, fadeStep);
            return bbd ? expandSample(v) : v;
        };
        auto writeRing = [&](ddsp::RingDelay& ring, float v) {
            v = ddsp::softLimit(v);
            ring.write(bbd ? compressSample(std::clamp(v, -1.0f, 1.0f)) : v);
        };

        // Never resize on the audio thread.
        const int wetCap = static_cast<int>(wetL.size());
        const int nWet = std::min(n, wetCap);

        float* l = audio.channels[0];
        float* r = numCh > 1 ? audio.channels[1] : l;

        float peakL = 0.0f, peakR = 0.0f, peakIn = 0.0f, duckGain = 1.0f;

        // Engine 0 is Overlay's two-stage echo loop; engine 1 hands the block to
        // Temporal-Delay's tape engine (shared time/tone/mix params are mapped
        // in processTemporal).
        const bool temporalEngine = static_cast<int>(p(kEngine)) == 1;
        if (temporalEngine)
            processTemporal(l, r, numCh, nWet, bpm, peakL, peakR);

        const int loopSamples = temporalEngine ? 0 : nWet;
        for (int i = 0; i < loopSamples; ++i) {
            float xL = std::isfinite(l[i]) ? l[i] : 0.0f;
            float xR = std::isfinite(r[i]) ? r[i] : 0.0f;

            // Ducking: instantaneous attack, set release.
            const float lvl = std::max(std::abs(xL), std::abs(xR));
            peakIn = std::max(peakIn, lvl);
            duckEnv = lvl > duckEnv ? lvl : lvl + duckCoeff * (duckEnv - lvl);
            const float over = std::clamp(
                (gainToDb(duckEnv, -120.0f) - duckThrDb) / 20.0f, 0.0f, 1.0f);
            duckGain = frozen ? 1.0f : 1.0f - duckValue * over;

            // Wow / flutter (tape family) + loop LFO.
            float wowLv = 0.0f, wowRv = 0.0f, flL = 0.0f, flR = 0.0f;
            if (modeIdx == 1 || modeIdx == 2) {
                wowLv = wowL.process() * ageValue;
                wowRv = wowR.process() * ageValue;
                flL = flutterL.process() * ageValue;
                flR = flutterR.process() * ageValue;
            }
            const float modFrac[2] = {
                0.004f * modLfoL.process() * pModDepth + 0.006f * (wowLv + flL),
                0.004f * modLfoR.process() * pModDepth + 0.006f * (wowRv + flR)};

            const float gIn = inGainSm.next();
            const float loop = frozen ? 1.0f : fb * duckGain;
            float y1[2] = {0.0f, 0.0f}, y2[2] = {0.0f, 0.0f};

            if (rhythm) {
                float ret[2], sum[2] = {0.0f, 0.0f};
                for (int c = 0; c < 2; ++c)
                    ret[c] = readRing(rhythmReturn[c], ringE[c], rLen, modFrac[c]);

                for (int k = 0; k < rCount; ++k) {
                    const auto& t = rTaps[k];
                    const float d = t.pos * rLen + feelSamples;
                    const float gl = t.gain * (t.pan > 0.0f ? 1.0f - t.pan : 1.0f);
                    const float gr = t.gain * (t.pan < 0.0f ? 1.0f + t.pan : 1.0f);
                    sum[0] += gl * readRing(rhythmTap[k][0], ringE[0], d, modFrac[0]);
                    sum[1] += gr * readRing(rhythmTap[k][1], ringE[1], d, modFrac[1]);
                }

                if (!frozen) {
                    stageA.process(sum[0], sum[1], rng);
                    stageB.process(ret[0], ret[1], rng);
                }

                const float xin[2] = {xL, xR};
                for (int c = 0; c < 2; ++c) {
                    writeRing(ringE[c], (frozen ? 0.0f : xin[c] * gIn) + loop * ret[c]);
                    y1[c] = sum[c] + rOne * loop * ret[c];
                }
            } else if (pingPong) {
                float a = readRing(tapA[0], ringA[0], dA[0], modFrac[0]) +
                          readRing(tapE[0], ringE[0], dA[0] + feelSamples, modFrac[0]);
                float bb = readRing(tapB[0], ringB[0], dB[0], modFrac[1]);
                float zA = 0.0f, zB = 0.0f;
                if (!frozen) {
                    stageA.process(a, zA, rng);
                    stageB.process(bb, zB, rng);
                }
                y1[0] = a;
                y2[1] = bb;

                writeRing(ringE[0], frozen ? 0.0f : 0.5f * (xL + xR) * gIn);
                writeRing(ringB[0], loop * a);
                writeRing(ringA[0], loop * bb);
            } else {
                float a[2], bb[2];
                for (int c = 0; c < 2; ++c) {
                    a[c] = readRing(tapA[c], ringA[c], dA[c], modFrac[c]) +
                           readRing(tapE[c], ringE[c], dA[c] + feelSamples, modFrac[c]);
                    bb[c] = readRing(tapB[c], ringB[c], dB[c], modFrac[c]);
                }
                if (!frozen) {
                    stageA.process(a[0], a[1], rng);
                    stageB.process(bb[0], bb[1], rng);
                }

                float toB[2] = {a[0], a[1]}, toA[2] = {bb[0], bb[1]};
                if (styleIdx == 3) {
                    constexpr float cs = 0.70710678f;
                    toB[0] = cs * (a[0] - a[1]);
                    toB[1] = cs * (a[0] + a[1]);
                    toA[0] = cs * (bb[0] - bb[1]);
                    toA[1] = cs * (bb[0] + bb[1]);
                }

                writeRing(ringE[0], frozen ? 0.0f : xL * gIn);
                writeRing(ringE[1], frozen ? 0.0f : xR * gIn);
                for (int c = 0; c < 2; ++c) {
                    writeRing(ringB[c], loop * toB[c]);
                    writeRing(ringA[c], loop * toA[c]);
                    y1[c] = a[c];
                    y2[c] = bb[c];
                }
            }

            const float g1 = rhythm ? 1.0f : gOdd;
            float oL = (g1 * y1[0] + gEven * y2[0]) * duckGain;
            float oR = (g1 * y1[1] + gEven * y2[1]) * duckGain;

            // EchoBoy-style character: the style colours the wet repeats.
            if (styleActive_) {
                oL = styleSample(oL, 0);
                oR = styleSample(oR, 1);
            }

            if (std::abs(widthValue - 1.0f) > 1.0e-4f) {
                const float m = (oL + oR) * 0.5f;
                const float sd = (oL - oR) * 0.5f * widthValue;
                oL = m + sd;
                oR = m - sd;
            }

            const float gOut = outGainSm.next();
            oL = std::clamp(oL * gOut, -6.0f, 6.0f);
            oR = std::clamp(oR * gOut, -6.0f, 6.0f);

            const float outL = xL * (1.0f - mixValue) + oL * mixValue;
            const float outR = xR * (1.0f - mixValue) + oR * mixValue;
            const float safeL = std::isfinite(outL) ? outL : 0.0f;
            const float safeR = std::isfinite(outR) ? outR : 0.0f;

            l[i] = safeL;
            if (r != l) r[i] = safeR;

            wetL[static_cast<std::size_t>(i)] = std::isfinite(oL) ? oL : 0.0f;
            wetR[static_cast<std::size_t>(i)] = std::isfinite(oR) ? oR : 0.0f;
            peakL = std::max(peakL, std::abs(safeL));
            peakR = std::max(peakR, std::abs(safeR));
            scope_.write(safeL, safeR);
        }

        // Shared unified standard layer: present-but-dry in this workspace
        // (no stock node library), but mix / oversample / auto-gain are wired.
        if (nWet > 0 && uniHasNodes_) {
            const int osIdx = std::clamp(static_cast<int>(p(kUniOversample)), 0, 2);
            const int factor = osIdx == 2 ? 4 : osIdx == 1 ? 2 : 1;
            const float uniMix = std::clamp(p(kUniMix) * 0.01f, 0.0f, 1.0f);
            uniGain.enabled = b(kUniAutogain);

            for (int ch = 0; ch < 2; ++ch) {
                float* d = ch == 0 ? l : r;
                float* dry = uniDry[ch].data();
                std::copy(d, d + nWet, dry);

                double sum = 0.0;
                for (int i = 0; i < nWet; ++i) sum += static_cast<double>(d[i]) * d[i];
                const float refRms =
                    static_cast<float>(std::sqrt(sum / static_cast<double>(nWet)));

                uniOver[ch].setFactor(factor);
                if (factor > 1) {
                    const std::size_t hiN =
                        uniOver[ch].upsample(d, static_cast<std::size_t>(nWet),
                                            uniHot[ch].data());
                    uniChain[ch].process(uniHot[ch].data(), hiN,
                                         sr * static_cast<double>(factor));
                    uniOver[ch].downsample(uniHot[ch].data(), hiN, d,
                                           static_cast<std::size_t>(nWet));
                } else {
                    uniChain[ch].process(d, static_cast<std::size_t>(nWet), sr);
                }

                uniGain.processBlock(d, static_cast<std::size_t>(nWet), refRms);
                for (int i = 0; i < nWet; ++i) {
                    const float wet = uniDc[ch].processSample(d[i]);
                    d[i] = dry[i] + (wet - dry[i]) * uniMix;
                }
            }
        }

        meters_.setValue(meterOutL_, gainToDb(peakL));
        meters_.setValue(meterOutR_, gainToDb(peakR));
        if (syncHeld) {
            syncClock_.advance(nWet);
            syncBusInUse_.store(false, std::memory_order_seq_cst);
        }
    }

    // --------------------------------------------------------- modulation --
    // A compact mod matrix: two block-rate LFOs into four source->target
    // slots. Offsets accumulate once per block and are applied to the values
    // the echo loop reads. Block-rate is enough for a delay's time/feedback/
    // filter movement, and the engine's own smoothers absorb the steps.
    struct ModOffsets {
        float timeOct = 0.0f;
        float feedback = 0.0f;
        float lowCutOct = 0.0f;
        float highCutOct = 0.0f;
        float diffusion = 0.0f;
        float mix = 0.0f;
    };

    static float lfoShape(int shape, float phase) noexcept {
        switch (shape) {
            case 1: return 1.0f - 4.0f * std::abs(phase - 0.5f); // triangle
            case 2: return 2.0f * phase - 1.0f;                   // saw up
            case 3: return 1.0f - 2.0f * phase;                   // saw down
            case 4: return phase < 0.5f ? 1.0f : -1.0f;           // square
            default: return std::sin(2.0f * 3.14159265358979323846f * phase);
        }
    }

    float nextLfoRandom() noexcept {
        lfoRng_ = lfoRng_ * 1664525u + 1013904223u;
        return static_cast<float>((lfoRng_ >> 8) & 0xFFFFu) / 32768.0f - 1.0f;
    }

    float lfoValue(int index, int shape, int frames) noexcept {
        const float rate = std::clamp(
            p(static_cast<Param>(index == 0 ? kLfo1Rate : kLfo2Rate)), 0.01f, 20.0f);
        lfoPhase_[index] += static_cast<double>(rate) * frames / sr;
        if (lfoPhase_[index] >= 1.0) {
            lfoPhase_[index] -= std::floor(lfoPhase_[index]);
            lfoRandomTarget_[index] = nextLfoRandom();
        }
        if (shape == 5) {
            lfoRandom_[index] += (lfoRandomTarget_[index] - lfoRandom_[index]) * 0.25f;
            return lfoRandom_[index];
        }
        return lfoShape(shape, static_cast<float>(lfoPhase_[index]));
    }

    void updateModulation(int frames) noexcept {
        modOffsets_ = ModOffsets{};
        bool anyRoute = false;
        for (int slot = 0; slot < 4 && !anyRoute; ++slot) {
            const auto first = static_cast<Param>(kMod1Source + slot * 3);
            anyRoute = p(first) > 0.5f && p(static_cast<Param>(first + 1)) > 0.5f &&
                       std::abs(p(static_cast<Param>(first + 2))) > 1.0e-4f;
        }
        if (!anyRoute) return;

        const int shape1 = std::clamp(static_cast<int>(p(kLfo1Shape)), 0, 5);
        const int shape2 = std::clamp(static_cast<int>(p(kLfo2Shape)), 0, 5);
        const float sources[2] = {lfoValue(0, shape1, frames), lfoValue(1, shape2, frames)};

        for (int slot = 0; slot < 4; ++slot) {
            const auto first = static_cast<Param>(kMod1Source + slot * 3);
            const int source = std::clamp(static_cast<int>(p(first)), 0, 2);
            if (source == 0) continue;
            const int target =
                std::clamp(static_cast<int>(p(static_cast<Param>(first + 1))), 0, 6);
            const float amount =
                std::clamp(p(static_cast<Param>(first + 2)), -100.0f, 100.0f) * 0.01f;
            const float value = sources[source - 1] * amount;
            switch (target) {
                case 1: modOffsets_.timeOct += value; break;
                case 2: modOffsets_.feedback += value; break;
                case 3: modOffsets_.lowCutOct += value; break;
                case 4: modOffsets_.highCutOct += value; break;
                case 5: modOffsets_.diffusion += value; break;
                case 6: modOffsets_.mix += value; break;
                default: break;
            }
        }
    }

    // ------------------------------------------------------- style colour --
    struct StyleProfile {
        float drive = 0.0f;      // saturation amount
        float toneHz = 20000.0f; // one-pole low-pass
        float highPassHz = 20.0f;
        float wowMul = 1.0f;
        float flutterMul = 1.0f;
        float bitDepth = 0.0f; // 0 = off
    };

    // Tweak 1 and Tweak 2 mean different things per style, as on a hardware
    // delay's two "tweak" controls.
    StyleProfile styleProfile() const noexcept {
        const int style = std::clamp(static_cast<int>(p(kCharStyle)), 0, 7);
        const float t1 = std::clamp(p(kTweak1) * 0.01f, 0.0f, 1.0f);
        const float t2 = std::clamp(p(kTweak2) * 0.01f, 0.0f, 1.0f);
        StyleProfile s;
        switch (style) {
            case 1: // Studio Tape
                s.drive = 0.25f + 0.50f * t1;
                s.toneHz = 14000.0f - 5000.0f * t2;
                s.wowMul = 1.2f;
                break;
            case 2: // Analog
                s.drive = 0.35f + 0.40f * t1;
                s.toneHz = 10000.0f + 4000.0f * t2;
                s.wowMul = 0.6f;
                s.flutterMul = 0.8f;
                break;
            case 3: // BBD
                s.drive = 0.20f + 0.30f * t1;
                s.toneHz = 5200.0f + 3000.0f * t2;
                s.highPassHz = 120.0f;
                break;
            case 4: // Digital
                s.drive = 0.05f * t1;
                break;
            case 5: // Tube
                s.drive = 0.50f + 0.45f * t1;
                s.toneHz = 9000.0f - 3000.0f * t2;
                break;
            case 6: // Telephone
                s.drive = 0.40f + 0.30f * t2;
                s.toneHz = 3200.0f;
                s.highPassHz = 300.0f;
                break;
            case 7: // Dirty
                s.drive = 0.70f + 0.30f * t1;
                s.toneHz = 7000.0f - 3000.0f * t2;
                s.bitDepth = 6.0f + 6.0f * (1.0f - t2);
                break;
            default: // Clean
                break;
        }
        return s;
    }

    float styleSample(float x, int channel) noexcept {
        if (style_.drive > 0.0f) x += style_.drive * (std::tanh(x * 2.5f) - x);
        if (style_.toneHz < 19900.0f) {
            styleLp_[channel] += styleLpCoeff_ * (x - styleLp_[channel]);
            x = styleLp_[channel];
        }
        if (style_.highPassHz > 21.0f) {
            const float hp = styleHpCoeff_ * (styleHpY_[channel] + x - styleHpX_[channel]);
            styleHpX_[channel] = x;
            styleHpY_[channel] = hp;
            x = hp;
        }
        if (style_.bitDepth > 0.0f) {
            const float levels = std::pow(2.0f, style_.bitDepth);
            x = std::round(x * levels) / levels;
        }
        return x;
    }

    // --------------------------------------------------------------- params --
    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(plainValue,
                                                        std::memory_order_relaxed);
        // Group changes attach/detach the shared-memory sync bus: heap work
        // and kernel calls, so only ever from the message thread. A group
        // change delivered purely as an audio-thread automation event is
        // deferred until the next message-thread parameter write.
        if (index == kSyncGroup) pendingSyncGroup_ = std::clamp(static_cast<int>(plainValue), 0, 8) - 1;
        if (prepared_) applyPendingSyncGroup();
    }

    // Message thread. Waits (bounded) for the audio thread to leave the bus
    // before unmapping the old shared-memory view, then attaches the new group.
    void applyPendingSyncGroup() noexcept {
        if (pendingSyncGroup_ == kNoPendingSyncGroup) return;
        const int group = pendingSyncGroup_;
        pendingSyncGroup_ = kNoPendingSyncGroup;

        syncBusSwap_.store(true, std::memory_order_seq_cst);
        for (int i = 0; i < 500 && syncBusInUse_.load(std::memory_order_seq_cst); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (syncBusInUse_.load(std::memory_order_seq_cst)) {
            // Keep the request for the next message-thread write rather than
            // racing an unmap against a heartbeat.
            pendingSyncGroup_ = group;
            syncBusSwap_.store(false, std::memory_order_seq_cst);
            return;
        }
        syncClock_.prepare(sr, group);
        syncBusSwap_.store(false, std::memory_order_seq_cst);
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // ---------------------------------------------------------------- state --
    void saveState(StateWriter& writer) const override {
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(params_.normalise(
                i, targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
        }
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t count = 0;
        if (!reader.readU32(count)) return false;
        if (count > static_cast<std::uint32_t>(kNumParams)) return false;

        bool hasNoteDiv = false;
        float divisionValue = -1.0f;
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float normalised = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(normalised)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam) {
                const float plain = params_.denormalise(index, normalised);
                targets_[static_cast<std::size_t>(index)].store(
                    plain, std::memory_order_relaxed);
                if (index == kNoteDiv) hasNoteDiv = true;
                if (index == kDivision) divisionValue = plain;
            }
        }

        // Legacy `division` -> noteDiv, only when the session never stored
        // noteDiv (the JUCE plugin did the same on XML restore).
        if (!hasNoteDiv && divisionValue >= 0.0f) {
            static constexpr int kLegacyToNoteDiv[9] = {2, 4, 5, 7, 8, 10, 11, 14, 17};
            const int idx = std::clamp(static_cast<int>(std::lround(divisionValue)), 0, 8);
            targets_[static_cast<std::size_t>(kNoteDiv)].store(
                static_cast<float>(kLegacyToNoteDiv[idx]), std::memory_order_relaxed);
        }
        return true;
    }

  private:
    static constexpr double kMaxBaseMs = 3000.0;
    static constexpr double kMaxStageMs = kMaxBaseMs * 1.5 * 2.0 + 60.0;
    static constexpr int rhythmMaxTaps = 8;

    struct RhythmTap {
        float pos, gain, pan;
    };

    float p(Param param) const noexcept {
        return targets_[static_cast<std::size_t>(param)].load(std::memory_order_relaxed);
    }
    bool b(Param param) const noexcept { return p(param) > 0.5f; }

    static float gainFromDb(float db) noexcept { return std::pow(10.0f, db * 0.05f); }
    static float gainToDb(float gain, float floor = -120.0f) noexcept {
        return std::max(floor, 20.0f * std::log10(std::max(gain, 1.0e-6f)));
    }

    static float compressSample(float x) noexcept {
        constexpr float mu = 255.0f;
        return std::copysign(std::log1p(mu * std::abs(x)) / std::log1p(mu), x);
    }
    static float expandSample(float x) noexcept {
        constexpr float mu = 255.0f;
        return std::copysign((std::exp(std::abs(x) * std::log1p(mu)) - 1.0f) / mu, x);
    }

    static double noteBeats(int index) {
        static const double straight[] = {1.0 / 16.0, 1.0 / 8.0, 1.0 / 4.0, 1.0 / 2.0,
                                          1.0,        2.0,       4.0,       8.0};
        index = std::clamp(index, 0, 19);
        if (index == 0) return straight[0];
        if (index == 19) return straight[7];
        const int group = (index - 1) / 3;
        const int kind = (index - 1) % 3; // T, straight, D
        const double base = straight[group + 1];
        return kind == 0 ? base * 2.0 / 3.0 : kind == 2 ? base * 1.5 : base;
    }

    double baseDelayMs(double bpm) const {
        if (b(kSync)) {
            const double safeBpm = bpm > 1.0 ? bpm : 120.0;
            return std::clamp(noteBeats(static_cast<int>(p(kNoteDiv))) * 60000.0 / safeBpm,
                              0.05, kMaxBaseMs);
        }
        return std::clamp(static_cast<double>(p(kTimeMs)), 0.05, kMaxBaseMs);
    }

    // One beat = a quarter note at the host tempo (Sync) or the Time knob (free).
    double rhythmLengthMs(double bpm) const {
        const double beatMs = b(kSync) ? 60000.0 / (bpm > 1.0 ? bpm : 120.0)
                                       : static_cast<double>(p(kTimeMs));
        const double beats = 1.0 + std::clamp(static_cast<int>(p(kRhythmLength)), 0, 7);
        return std::clamp(beatMs * beats, 1.0, kMaxStageMs - 60.0);
    }

    int rhythmPattern(RhythmTap* out) const {
        const int count = 1 + std::clamp(static_cast<int>(p(kRhythmTaps)), 0,
                                        rhythmMaxTaps - 1);
        int order[rhythmMaxTaps];
        for (int k = 0; k < count; ++k) order[k] = k;

        auto posOf = [this](int k) {
            return p(static_cast<Param>(kRhythmPos1 + k));
        };
        std::stable_sort(order, order + count,
                         [&](int a, int c) { return posOf(a) < posOf(c); });

        const int shape = static_cast<int>(p(kRhythmShape));
        const int pan = static_cast<int>(p(kRhythmPan));
        const float acc = std::clamp(p(kAccent) * 0.01f, -1.0f, 1.0f);

        for (int i = 0; i < count; ++i) {
            const int k = order[i];
            const float u = count > 1 ? static_cast<float>(i) / static_cast<float>(count - 1)
                                      : 0.0f;
            float sh = 1.0f;
            switch (shape) {
                case 1: sh = 1.0f - 0.75f * u; break;
                case 2: sh = 0.25f + 0.75f * u; break;
                case 3:
                    sh = 0.25f + 0.75f * std::sin(u * 3.14159265358979323846f);
                    break;
                case 4:
                    sh = 1.0f - 0.75f * std::sin(u * 3.14159265358979323846f);
                    break;
                default: break;
            }
            float pn = 0.0f;
            switch (pan) {
                case 1: pn = (i % 2 == 0) ? -0.7f : 0.7f; break;
                case 2: pn = count > 1 ? 1.0f - 2.0f * u : 0.0f; break;
                case 3: pn = count > 1 ? -1.0f + 2.0f * u : 0.0f; break;
                default: break;
            }
            const float accentGain = gainFromDb((i % 2 == 0 ? 6.0f : -6.0f) * acc);
            out[i] = {std::clamp(posOf(k), 0.0f, 1.0f),
                      p(static_cast<Param>(kRhythmLvl1 + k)) * sh * accentGain, pn};
        }
        return count;
    }

    void buildStageCfg(ddsp::EchoStage::Settings& st) const noexcept {
        st.mode = static_cast<int>(p(kMode));
        st.age = p(kAge);
        st.lowCutHz = lowCutSm_;
        st.highCutHz = highCutSm_;
        st.driveDb = p(kDrive);
        st.satMode = static_cast<fx::Saturator::Mode>(
            std::clamp(static_cast<int>(p(kSatType)), 0, 2));
        st.pitchRatio = std::pow(2.0f, p(kPitchSemis) / 12.0f);
        st.ghostHz = p(kGhostShift);
        st.diffusion = diffSm_;

        static constexpr float diffTimes[4] = {0.0071f, 0.0113f, 0.0173f, 0.0231f};
        const float sizeScale = 0.3f + 0.7f * p(kDiffusionSize);
        for (int k = 0; k < 4; ++k)
            st.diffDelays[k] = std::max(1.0f, diffTimes[k] * sizeScale * static_cast<float>(sr));
    }

    // Temporal-Delay engine path. Shared Overlay controls map onto the
    // Temporal settings: time (sync/free) -> timeMs, feedback, diffusion,
    // low/high cut, drive (dB 0..24 -> 0..1), width, duck + duck release, mix
    // and output. Wow/flutter and the continuous ping-pong are Temporal-only
    // params added by the fusion.
    void processTemporal(float* left, float* right, int numCh, int numSamples, double bpm,
                         float& peakL, float& peakR) noexcept {
        temporal::Settings s;
        s.timeMs = static_cast<float>(baseDelayMs(bpm)) *
                   std::pow(2.0f, modOffsets_.timeOct * 0.5f);
        s.feedback = fbSm_;
        s.diffusion = diffSm_;
        s.pingPong = p(kTemporalPingPong);
        s.lowCut = lowCutSm_;
        s.highCut = highCutSm_;
        s.drive = std::clamp(p(kDrive) / 24.0f, 0.0f, 1.0f);
        s.wow = p(kWow);
        s.flutter = p(kFlutter);
        s.width = p(kWidth);
        s.ducking = p(kDuck);
        s.duckSpeed = p(kDuckRelease);
        s.mix = mixSm_;
        s.outputDb = p(kOutput);
        s.bpm = bpm;
        s.synced = false; // baseDelayMs() already resolved host sync.

        float* channels[2] = {left, right != nullptr ? right : left};
        juce::AudioBuffer<float> buffer(channels, std::min(numCh, 2), numSamples);
        temporalEngine_.process(buffer, s);

        for (int i = 0; i < numSamples; ++i) {
            const float l = left[i];
            const float r = right != nullptr ? right[i] : l;
            peakL = std::max(peakL, std::abs(l));
            peakR = std::max(peakR, std::abs(r));
            scope_.write(l, r);
        }
    }

    static constexpr float kRatioValues[9] = {2.0f, 1.5f, 4.0f / 3.0f, 1.25f, 1.0f,
                                              0.8f, 0.75f, 2.0f / 3.0f, 0.5f};

    struct Echo {
        float ms, level;
    };

    static void appendEchoes(std::string& json, const std::vector<Echo>& echoes) {
        char number[64];
        for (std::size_t i = 0; i < echoes.size(); ++i) {
            std::snprintf(number, sizeof(number), "%s{\"ms\":%.2f,\"level\":%.4f}",
                          i == 0 ? "" : ",",
                          static_cast<double>(echoes[i].ms),
                          static_cast<double>(echoes[i].level));
            json += number;
        }
    }

    // Message-thread one-shot actions, mirroring the JUCE editor helpers.
    void tapTempo() {
        using Clock = std::chrono::steady_clock;
        const double now =
            std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch())
                .count();
        if (!tapTimes_.empty() && now - tapTimes_.back() > 2000.0) tapTimes_.clear();
        tapTimes_.push_back(now);
        while (tapTimes_.size() > 5) tapTimes_.erase(tapTimes_.begin());
        if (tapTimes_.size() < 2) return;

        const double interval =
            (tapTimes_.back() - tapTimes_.front()) /
            static_cast<double>(tapTimes_.size() - 1);
        targets_[static_cast<std::size_t>(kSync)].store(0.0f,
                                                       std::memory_order_relaxed);
        targets_[static_cast<std::size_t>(kTimeMs)].store(
            static_cast<float>(std::clamp(interval, 1.0, 2000.0)),
            std::memory_order_relaxed);
    }

    void halveTime() {
        if (b(kSync)) {
            const double t = noteBeats(static_cast<int>(p(kNoteDiv))) * 0.5;
            for (int k = 0; k < 20; ++k)
                if (std::abs(noteBeats(k) - t) < 1.0e-9) {
                    targets_[static_cast<std::size_t>(kNoteDiv)].store(
                        static_cast<float>(k), std::memory_order_relaxed);
                    return;
                }
        } else {
            targets_[static_cast<std::size_t>(kTimeMs)].store(
                std::clamp(p(kTimeMs) * 0.5f, 1.0f, 2000.0f),
                std::memory_order_relaxed);
        }
    }

    void doubleTime() {
        if (b(kSync)) {
            const double t = noteBeats(static_cast<int>(p(kNoteDiv))) * 2.0;
            for (int k = 0; k < 20; ++k)
                if (std::abs(noteBeats(k) - t) < 1.0e-9) {
                    targets_[static_cast<std::size_t>(kNoteDiv)].store(
                        static_cast<float>(k), std::memory_order_relaxed);
                    return;
                }
        } else {
            targets_[static_cast<std::size_t>(kTimeMs)].store(
                std::clamp(p(kTimeMs) * 2.0f, 1.0f, 2000.0f),
                std::memory_order_relaxed);
        }
    }

    // Echo train implied by the current settings (time and level per repeat).
    void echoPattern(std::vector<Echo>& left, std::vector<Echo>& right,
                     int max) const {
        left.clear();
        right.clear();
        const double bpm = lastBpm_.load(std::memory_order_relaxed);
        const auto baseMs = baseDelayMs(bpm);
        const int styleIdx = static_cast<int>(p(kStyle));
        const auto g = std::clamp(static_cast<double>(p(kGroove)) * 0.01, -0.5, 0.5);
        const auto rtio =
            static_cast<double>(kRatioValues[std::clamp(static_cast<int>(p(kRatio)), 0, 8)]);
        const auto fb = static_cast<double>(std::clamp(p(kFeedback), 0.0f, 1.1f));
        const auto acc = std::clamp(static_cast<double>(p(kAccent)) * 0.01, -1.0, 1.0);
        const auto gOdd = std::pow(10.0, 6.0 * acc / 20.0);
        const auto gEven = std::pow(10.0, -6.0 * acc / 20.0);
        const auto feelMs = static_cast<double>(p(kFeel));
        const bool frozen = b(kFreeze);

        auto train = [&](double scaleA, double scaleB, std::vector<Echo>* odd,
                         std::vector<Echo>* even) {
            double t = feelMs, level = 1.0;
            for (int k = 1; k <= max; ++k) {
                const bool isOdd = (k % 2) == 1;
                t += baseMs * (isOdd ? scaleA * (1.0 + g) : scaleB * (1.0 - g));
                auto* dst = isOdd ? odd : even;
                if (dst != nullptr)
                    dst->push_back({static_cast<float>(t),
                                    static_cast<float>(
                                        std::min(2.0, level * (isOdd ? gOdd : gEven)))});
                level *= frozen ? 1.0 : fb;
                if (level < 1.0e-3) break;
            }
        };

        if (styleIdx == 4) {
            RhythmTap taps[rhythmMaxTaps];
            const int count = rhythmPattern(taps);
            const auto lenMs = rhythmLengthMs(bpm);
            const auto one = static_cast<double>(p(kRhythmOne));
            double cyc = 1.0;
            for (int n = 0; n < 4 && cyc >= 1.0e-3; ++n, cyc *= frozen ? 1.0 : fb) {
                if (n > 0) {
                    left.push_back({static_cast<float>(n * lenMs + feelMs),
                                    static_cast<float>(one * cyc)});
                    right.push_back({static_cast<float>(n * lenMs + feelMs),
                                     static_cast<float>(one * cyc)});
                }
                for (int i = 0; i < count; ++i) {
                    const auto& t = taps[i];
                    const Echo e{static_cast<float>(n * lenMs + t.pos * lenMs + feelMs),
                                 static_cast<float>(t.gain * cyc)};
                    if (t.pan < 0.2f)
                        left.push_back({e.ms, e.level * (t.pan > 0.0f ? 1.0f - t.pan : 1.0f)});
                    if (t.pan > -0.2f)
                        right.push_back({e.ms, e.level * (t.pan < 0.0f ? 1.0f + t.pan : 1.0f)});
                }
            }
            return;
        }

        if (styleIdx == 2) {
            train(1.0, rtio, &left, &right);
        } else {
            const double r = (styleIdx == 1 || styleIdx == 3) ? rtio : 1.0;
            train(1.0, 1.0, &left, &left);
            train(r, r, &right, &right);
        }
    }

    void buildUniChain() noexcept {
        uniHasNodes_ = false;
        for (int ch = 0; ch < 2; ++ch) {
            uniChain[ch].clear();
            auto reg = vstunified::stockFxRegistry();
            for (auto& node : reg) {
                node->enabled = !std::strcmp(node->id(), "stock.delay") ||
                                !std::strcmp(node->id(), "stock.tape");
                uniHasNodes_ = true;
                uniChain[ch].add(std::move(node));
            }
        }
    }

    // -------------------------------------------------------------- members --
    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterOutL_ = kInvalidMeter;
    MeterIndex meterOutR_ = kInvalidMeter;
    Scope scope_;

    std::array<std::atomic<float>, kNumParams> targets_ {};

    // Two-stage loop per channel: E (entry), A and B (loop).
    ddsp::RingDelay ringE[2], ringA[2], ringB[2];
    ddsp::SmoothTap tapE[2], tapA[2], tapB[2];
    ddsp::SmoothTap rhythmTap[8][2], rhythmReturn[2];
    ddsp::EchoStage stageA, stageB;
    temporal::Engine temporalEngine_;
    ddsp::Rng rng;

    fx::Lfo wowL, wowR, flutterL, flutterR, modLfoL, modLfoR;

    std::vector<float> wetL, wetR;
    float duckEnv {0.0f};
    synth_foundation::SmoothedValue inGainSm, outGainSm;

    // ChordSync clock and the message-thread action helpers.
    ModOffsets modOffsets_{};
    double lfoPhase_[2] {};
    float lfoRandom_[2] {};
    float lfoRandomTarget_[2] {};
    std::uint32_t lfoRng_ = 0x2545F491u;

    StyleProfile style_{};
    bool styleActive_ = false;
    // Block-rate smoothed copies of the controls the loop treats as constants.
    float fbSm_ = 0.0f, mixSm_ = 0.0f, widthSm_ = 1.0f;
    float lowCutSm_ = 20.0f, highCutSm_ = 20000.0f, diffSm_ = 0.0f;
    float styleLpCoeff_ = 1.0f;
    float styleHpCoeff_ = 1.0f;
    float styleLp_[2] {};
    float styleHpX_[2] {};
    float styleHpY_[2] {};

    chordsync::Clock syncClock_;
    // Hand-off between the message thread (attach/detach) and the audio
    // thread (heartbeat/read): the audio side never blocks.
    std::atomic<bool> syncBusInUse_{false};
    std::atomic<bool> syncBusSwap_{false};
    static constexpr int kNoPendingSyncGroup = -2;
    int pendingSyncGroup_ = kNoPendingSyncGroup;
    std::atomic<double> lastBpm_ {120.0};
    std::vector<double> tapTimes_;

    // Shared unified standard layer.
    vstunified::FxChain uniChain[2];
    vstunified::AutoGain uniGain;
    vstunified::Oversampler uniOver[2];
    vstunified::DcBlocker uniDc[2];
    std::vector<float> uniDry[2], uniHot[2];
    bool uniHasNodes_ {false};

    double sr {48000.0};
    int blockSize {512};
    int ringSize {0};
    bool prepared_ {false};
};

} // namespace opk::plugins
