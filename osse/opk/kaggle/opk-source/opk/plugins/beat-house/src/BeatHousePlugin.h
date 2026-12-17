#pragma once

// Beat House on OPK.
//
// BeatHouse (E:\VST PLUGINS\BeatHouse) is a JUCE desktop DAW/host with a
// drum system: `packages/drum-engine` is the JUCE-free drum engine and
// `apps/desktop/Source/Core/DrumScheduler.cpp` turns its 16th-note grid into
// sample-accurate pad hits. OPK has no VST hosting, so this port wraps the
// drum engine as an OPK instrument with its own procedural percussion voices
// (`BeatHouseKit.h`) and the real-time glue in `BeatHouseRt.h`.
//
// JUCE-free engine code is vendored verbatim in `src/beathouse` and used on
// the message thread: Pads, GrooveEngine, StepSequencer, DrumSessionPlayer,
// DrumClip, ChopSlicer (MuteGroup/MpcPadBank are exercised by the tests and
// mirrored by the allocation-free BhPadBank).

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <thread>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>
#include <synth_foundation/SmoothedValue.h>

#include "opk_params.generated.h"

#include "BeatHouseKit.h"
#include "BeatHouseRt.h"
#include "beathouse/ChopSlicer.h"
#include "beathouse/DrumClip.h"
#include "beathouse/DrumSessionPlayer.h"
#include "beathouse/GrooveEngine.h"
#include "beathouse/StepSequencer.h"

namespace opk::plugins {

class BeatHousePlugin final : public Plugin {
  public:
    // params.json order (codegen emits the same order). Permanent.
    enum Param : int {
        kKitLevel = 0,
        kKitTune,
        kKitDecay,
        kKitTone,
        kKitPunch,
        kKitWidth,
        kGrooveVelocityLayers,
        kGrooveRoundRobin,
        kGrooveMicroTiming,
        kSeqEnabled,
        kSeqBars,
        kPlayerKey,
        kPlayerBars,
        kPlayerDensity,
        kPlayerSeed,
        kClipBars,
        kClipLoop,
        kChopSlicesPerBar,
        kChopPad,
        kChokeHats,
        kChokeCymbals,
        kPadsBaseNote,
        kPadsWrap,
        kPadMuteFirst, // pad.01.mute .. pad.24.mute
        kPadMuteLast = kPadMuteFirst + bh::kPads - 1,
        kNumParams,
    };

    static constexpr int kKitParamCount = 6;

    BeatHousePlugin() noexcept {
        static_assert(opk::generated::kBeatHouseParams.size() ==
                          static_cast<std::size_t>(kNumParams),
                      "params.json and the Param enum are out of sync");
        opk::generated::registerBeatHouseParams(params_);
        opk::generated::registerBeatHouseMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        meterVoices_ = meters_.find("voices");
        meterStep_ = meters_.find("seq.step");
        meterHits_ = meters_.find("hits");

        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                       std::memory_order_relaxed);
        }
        for (auto& muted : padMuted_) muted.store(false, std::memory_order_relaxed);
    }

    const PluginInfo& info() const noexcept override {
        static const PluginInfo kInfo{opk::generated::kPluginName,
                                      opk::generated::kPluginVendor,
                                      opk::generated::kPluginVersion,
                                      opk::generated::kPluginUniqueId,
                                      true};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        voices_.prepare(sampleRate_);
        scheduler_.prepare(sampleRate_);

        for (int i = 0; i < kKitParamCount; ++i) {
            kitSmooth_[static_cast<std::size_t>(i)].setSampleRate(sampleRate_);
            kitSmooth_[static_cast<std::size_t>(i)].setSmoothTimeMs(
                params_.info(i).smoothMs);
        }

        syncFromTargets();
        rebuildPattern();
        reset();
    }

    void reset() override {
        voices_.reset();
        scheduler_.reset();
        padBank_.releaseAll();
        controlCounter_ = 0;
        for (int i = 0; i < kKitParamCount; ++i) {
            kitSmooth_[static_cast<std::size_t>(i)].setImmediate(
                raw(i));
        }
        updateKit();
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        meters_.setValue(meterHits_, static_cast<float>(scheduler_.numHits()));
        scope_.clear();
    }

    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;
        const int frames = audio.numFrames;
        if (frames <= 0) return;

        float* left = audio.channels[0];
        if (left == nullptr) return;
        float* right = audio.numChannels > 1 ? audio.channels[1] : nullptr;

        for (int channel = 0; channel < audio.numChannels; ++channel) {
            if (audio.channels[channel] != nullptr) {
                std::fill_n(audio.channels[channel], frames, 0.0f);
            }
        }

        // 1. Host parameter automation (normalised -> plain targets).
        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            }
        }

        // 2. Pick up a pattern built on the message thread, if one is pending.
        bh::BhPattern pattern;
        if (patternQueue_.consumeNewest(pattern)) {
            scheduler_.loadPattern(pattern);
            padBank_.configure(pattern);
            meters_.setValue(meterHits_, static_cast<float>(pattern.hitCount));
        }

        // 2b. Live parameters the audio thread owns: transport-synced
        //     scheduler controls and choke groups are applied from the atomic
        //     targets every block, so automation works without a rebuild.
        {
            const int bars =
                std::clamp(static_cast<int>(std::lround(raw(kSeqBars))), 1, 64);
            if (bars != scheduler_.bars()) scheduler_.setBars(bars);
            const bool enabled = raw(kSeqEnabled) >= 0.5f;
            if (enabled != scheduler_.isEnabled()) scheduler_.setEnabled(enabled);
            for (int pad = 0; pad < bh::kPads; ++pad) {
                padBank_.assignGroup(pad, chokeGroupForPad(pad));
            }
        }

        // 3. Sequencer events for this block (transport-synced 16th grid).
        const double bpm = context.transport.bpm > 0.0 ? context.transport.bpm : 120.0;
        const int seqCount = scheduler_.renderBlock(
            context.samplePosition, bpm, context.transport.playing, frames,
            seqEvents_.data(), bh::kMaxEventsPerBlock);

        // Deterministic order for the merged stream: hits sorted by offset.
        for (int i = 1; i < seqCount; ++i) {
            const bh::BhEvent event = seqEvents_[static_cast<std::size_t>(i)];
            int j = i - 1;
            while (j >= 0 && seqEvents_[static_cast<std::size_t>(j)].offsetSamples >
                                event.offsetSamples) {
                seqEvents_[static_cast<std::size_t>(j + 1)] =
                    seqEvents_[static_cast<std::size_t>(j)];
                --j;
            }
            seqEvents_[static_cast<std::size_t>(j + 1)] = event;
        }

        // 4. Render in segments around every note/sequencer event.
        int position = 0;
        int seqIndex = 0;
        std::size_t eventIndex = 0;

        for (;;) {
            while (eventIndex < events.size() && events[eventIndex].type != EventType::NoteOn &&
                   events[eventIndex].type != EventType::NoteOff) {
                ++eventIndex;
            }

            const bool haveSeq = seqIndex < seqCount;
            const bool haveMidi = eventIndex < events.size();
            if (!haveSeq && !haveMidi) break;

            int offset = 0;
            bool seqNext = false;
            if (haveSeq && (!haveMidi ||
                            seqEvents_[static_cast<std::size_t>(seqIndex)].offsetSamples <=
                                static_cast<int>(events[eventIndex].sampleOffset))) {
                offset = seqEvents_[static_cast<std::size_t>(seqIndex)].offsetSamples;
                seqNext = true;
            } else {
                offset = static_cast<int>(events[eventIndex].sampleOffset);
            }

            offset = std::clamp(offset, position, frames);
            if (offset > position) {
                renderSegment(left, right, position, offset - position);
                position = offset;
            }

            if (seqNext) {
                handleSeqEvent(seqEvents_[static_cast<std::size_t>(seqIndex)]);
                ++seqIndex;
            } else {
                handleMidiEvent(events[eventIndex]);
                ++eventIndex;
            }
        }

        if (position < frames) renderSegment(left, right, position, frames - position);

        // 5. Meters and scope.
        float peakL = 0.0f;
        float peakR = 0.0f;
        for (int i = 0; i < frames; ++i) {
            peakL = std::max(peakL, std::fabs(left[i]));
            peakR = std::max(peakR, std::fabs(right != nullptr ? right[i] : left[i]));
        }
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1.0e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1.0e-6f)));
        meters_.setValue(meterVoices_, static_cast<float>(voices_.activeVoices()));
        meters_.setValue(meterStep_, static_cast<float>(std::max(0, scheduler_.lastStep())));
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        const float clamped = params_.info(index).clamp(plainValue);
        targets_[static_cast<std::size_t>(index)].store(clamped, std::memory_order_relaxed);

        if (index >= kPadMuteFirst && index <= kPadMuteLast) {
            padMuted_[static_cast<std::size_t>(index - kPadMuteFirst)].store(
                clamped >= 0.5f, std::memory_order_relaxed);
            return;
        }
        if (index == kSeqEnabled) {
            scheduler_.setEnabled(clamped >= 0.5f);
            return;
        }
        if (index == kSeqBars) {
            scheduler_.setBars(static_cast<int>(std::lround(clamped)));
            return;
        }
        if (isPatternParam(index)) rebuildPattern();
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // Payload v1: u32 magic "BH01" | u32 count | count x (u64 stableId, f32 plain).
    void saveState(StateWriter& writer) const override {
        writer.writeU32(kStateMagic);
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t magic = 0;
        if (!reader.readU32(magic) || magic != kStateMagic) return false;
        std::uint32_t count = 0;
        if (!reader.readU32(count)) return false;
        if (count > static_cast<std::uint32_t>(kMaxParams)) return false;

        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float value = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(value)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam) {
                targets_[static_cast<std::size_t>(index)].store(
                    params_.info(index).clamp(value), std::memory_order_relaxed);
            }
        }

        syncFromTargets();
        rebuildPattern();
        return true;
    }

  private:
    static constexpr std::uint32_t kStateMagic = 0x31304842u; // "BH01"

    float raw(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // Parameters whose value feeds the generated pattern; they are marked
    // non-automatable in params.json so hosts deliver them on the message
    // thread (paramChanged) where the pattern can be rebuilt.
    static bool isPatternParam(int index) noexcept {
        return (index >= kGrooveVelocityLayers && index <= kGrooveMicroTiming) ||
               (index >= kPlayerKey && index <= kPlayerSeed) ||
               (index >= kClipBars && index <= kClipLoop) ||
               (index >= kChopSlicesPerBar && index <= kChopPad) ||
               (index >= kChokeHats && index <= kChokeCymbals);
    }

    void syncFromTargets() noexcept {
        for (int i = kPadMuteFirst; i <= kPadMuteLast; ++i) {
            padMuted_[static_cast<std::size_t>(i - kPadMuteFirst)].store(
                raw(i) >= 0.5f, std::memory_order_relaxed);
        }
        scheduler_.setEnabled(raw(kSeqEnabled) >= 0.5f);
        scheduler_.setBars(static_cast<int>(std::lround(raw(kSeqBars))));
        for (int i = 0; i < kKitParamCount; ++i) {
            kitSmooth_[static_cast<std::size_t>(i)].setImmediate(raw(i));
        }
        updateKit();
    }

    void updateKit() noexcept {
        for (int i = 0; i < kKitParamCount; ++i) {
            kitSmooth_[static_cast<std::size_t>(i)].setTarget(raw(i));
            kitValues_[static_cast<std::size_t>(i)] =
                kitSmooth_[static_cast<std::size_t>(i)].next();
        }
        kitLevel_ = std::pow(10.0f, kitValues_[0] * 0.05f);
        kitTune_ = kitValues_[1];
        kitDecay_ = kitValues_[2];
        kitTone_ = kitValues_[3];
        kitPunch_ = kitValues_[4];
        kitWidth_ = kitValues_[5];
    }

    static std::string_view rootName(int root) noexcept {
        static constexpr std::array<std::string_view, 12> kNames = {
            "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
        return kNames[static_cast<std::size_t>(((root % 12) + 12) % 12)];
    }

    std::string keyName() const {
        const int index = static_cast<int>(std::lround(raw(kPlayerKey)));
        const int root = index / 2;
        const bool minor = (index % 2) != 0;
        std::string key(rootName(root));
        key += minor ? " minor" : " major";
        return key;
    }

    int slicesPerBar() const noexcept {
        const int index = std::clamp(static_cast<int>(std::lround(raw(kChopSlicesPerBar))), 0, 3);
        return 1 << (index + 1); // 2, 4, 8, 16
    }

    int chokeGroupForPad(int pad) const noexcept {
        const bool hats = raw(kChokeHats) >= 0.5f;
        const bool cymbals = raw(kChokeCymbals) >= 0.5f;
        if (pad >= 9 && pad <= 15) return hats ? 0 : -1;
        if (pad == 18 || pad == 19) return cymbals ? 1 : -1;
        return -1;
    }

    // Message thread. Regenerates the pattern from the session player, applies
    // the groove engine, folds it into the DrumClip and publishes a snapshot.
    void rebuildPattern() {
        beathouse::DrumSessionPlayer player;
        beathouse::DrumSessionPlayer::Options options;
        options.key = keyName();
        options.bars = std::clamp(static_cast<int>(std::lround(raw(kPlayerBars))), 1, 8);
        options.density = std::clamp(static_cast<int>(std::lround(raw(kPlayerDensity))), 0, 2);
        options.seed = static_cast<std::uint64_t>(
            std::max(1, static_cast<int>(std::lround(raw(kPlayerSeed)))));
        const beathouse::StepSequencer generated = player.generate(options);

        beathouse::GrooveEngine groove;
        beathouse::GrooveEngine::Options grooveOptions;
        grooveOptions.velocityLayers =
            std::clamp(static_cast<int>(std::lround(raw(kGrooveVelocityLayers))), 1, 3);
        grooveOptions.roundRobin =
            std::clamp(static_cast<int>(std::lround(raw(kGrooveRoundRobin))), 1, 8);
        grooveOptions.microTimingMs = raw(kGrooveMicroTiming);
        groove.prepare(grooveOptions);

        beathouse::DrumClip clip;
        clip.setBars(std::clamp(static_cast<int>(std::lround(raw(kClipBars))), 1, 64));
        clip.setLoop(raw(kClipLoop) >= 0.5f);
        const int clipSteps = clip.durationInSteps();

        bh::BhPattern pattern;
        int count = 0;

        for (const beathouse::Hit& source : generated.hits()) {
            if (count >= bh::kMaxPatternHits) break;

            beathouse::Hit hit = source;
            if (clip.loops() && clipSteps > 0) {
                hit.step = ((hit.step % clipSteps) + clipSteps) % clipSteps;
            }

            const std::uint64_t hitSeed =
                options.seed * 0x9E3779B97F4A7C15ull ^
                static_cast<std::uint64_t>(hit.step + 1) * 0xC2B2AE3D27D4EB4Full ^
                static_cast<std::uint64_t>(hit.padIndex + 1) * 0x165667B19E3779F9ull;

            hit.velocity = groove.velocityFor(hit.padIndex, hit.step, hitSeed);
            hit.timeOffsetMs += groove.timingOffsetMs(hit.step, hitSeed);

            bh::BhHit& out = pattern.hits[static_cast<std::size_t>(count++)];
            out.pad = static_cast<std::uint8_t>(std::clamp(hit.padIndex, 0, bh::kPads - 1));
            out.step = static_cast<std::uint16_t>(std::clamp(hit.step, 0, 65535));
            out.velocity = static_cast<std::uint8_t>(std::clamp(hit.velocity, 1, 127));
            out.variation = static_cast<std::uint8_t>(
                std::clamp(groove.roundRobinFor(hit.padIndex, hit.step, hitSeed), 0, 7));
            out.timeOffsetMs = static_cast<float>(hit.timeOffsetMs);

            clip.grid().addHit(hit);
        }
        pattern.hitCount = count;

        // Chop: the slice layout of the clip becomes the round-robin table of
        // the chop pad (MPC-style slice cycling on every trigger).
        beathouse::ChopSlicer slicer;
        const auto slices = slicer.slice(clip, slicesPerBar());

        for (int pad = 0; pad < bh::kPads; ++pad) {
            bh::BhPadConfig& config = pattern.pads[static_cast<std::size_t>(pad)];
            config.sliceStart = 0;
            config.sliceCount = 1;
            config.group = static_cast<std::int16_t>(chokeGroupForPad(pad));
        }
        const int chopPad = std::clamp(static_cast<int>(std::lround(raw(kChopPad))), 0, bh::kPads - 1);
        pattern.pads[static_cast<std::size_t>(chopPad)].sliceCount =
            static_cast<std::int16_t>(std::min<int>(static_cast<int>(slices.size()), 64));

        // Publish. If the ring is momentarily full, yield until the audio
        // thread drains it (bounded in practice: one consume per block).
        for (int attempt = 0; attempt < 10000; ++attempt) {
            if (patternQueue_.push(pattern)) return;
            std::this_thread::yield();
        }
    }

    void renderSegment(float* left, float* right, int start, int count) noexcept {
        int done = 0;
        while (done < count) {
            const int chunk = std::min(count - done, 16 - (controlCounter_ & 15));
            updateKit();
            voices_.render(left + start + done, right != nullptr ? right + start + done : nullptr,
                           chunk, kitWidth_);
            const float gain = kitLevel_;
            for (int i = 0; i < chunk; ++i) {
                const int index = start + done + i;
                left[index] = bh::softClip(left[index] * gain);
                if (right != nullptr) right[index] = bh::softClip(right[index] * gain);
            }
            done += chunk;
            controlCounter_ += chunk;
        }
    }

    void triggerPad(int pad, int velocity, int variation) noexcept {
        if (pad < 0 || pad >= bh::kPads) return;
        if (padMuted_[static_cast<std::size_t>(pad)].load(std::memory_order_relaxed)) return;

        const bh::BhPadBank::Trigger result = padBank_.triggerWithChoke(pad);
        for (int released = 0; released < bh::kPads; ++released) {
            if ((result.released & (1u << static_cast<unsigned>(released))) != 0) {
                voices_.releasePad(released, true);
            }
        }

        const int slice = result.slice >= 0 ? result.slice : 0;
        const int variant = slice + variation;
        const float detune = static_cast<float>(variant % 8) * 3.0f - 10.5f;
        const float decayScale = 1.0f + static_cast<float>((variant % 5) - 2) * 0.02f;

        voices_.trigger(pad, static_cast<float>(velocity) / 127.0f, detune, decayScale,
                        padBank_.groupOf(pad), kitTune_, kitDecay_, kitTone_, kitPunch_);
    }

    void handleSeqEvent(const bh::BhEvent& event) noexcept {
        // Drum one-shots ignore the scheduler's 25 % gate note-off, exactly like
        // the Percussion VST the JUCE app feeds.
        if (event.noteOff) return;
        triggerPad(event.padIndex, event.velocity, event.variation);
    }

    int padForNote(int note) const noexcept {
        const int base = static_cast<int>(std::lround(raw(kPadsBaseNote)));
        int relative = note - base;
        if (raw(kPadsWrap) >= 0.5f) {
            relative %= bh::kPads;
            if (relative < 0) relative += bh::kPads;
            return relative;
        }
        return (relative >= 0 && relative < bh::kPads) ? relative : -1;
    }

    void handleMidiEvent(const Event& event) noexcept {
        if (event.type == EventType::NoteOn) {
            if (event.value <= 0.0f) {
                handleNoteOff(event.note);
                return;
            }
            const int pad = padForNote(event.note);
            if (pad < 0) return;
            const int velocity =
                std::clamp(static_cast<int>(std::lround(event.value * 127.0f)), 1, 127);
            triggerPad(pad, velocity, 0);
        } else if (event.type == EventType::NoteOff) {
            handleNoteOff(event.note);
        }
    }

    void handleNoteOff(int note) noexcept {
        const int pad = padForNote(note);
        if (pad >= 0) voices_.releasePad(pad, false);
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    MeterIndex meterVoices_ = kInvalidMeter;
    MeterIndex meterStep_ = kInvalidMeter;
    MeterIndex meterHits_ = kInvalidMeter;
    Scope scope_;

    std::array<std::atomic<float>, kNumParams> targets_{};
    std::array<std::atomic<bool>, bh::kPads> padMuted_{};

    bh::VoiceBank voices_;
    bh::BhScheduler scheduler_;
    bh::BhPadBank padBank_;
    bh::BhPatternQueue patternQueue_;
    std::array<bh::BhEvent, bh::kMaxEventsPerBlock> seqEvents_{};

    std::array<synth_foundation::SmoothedValue, kKitParamCount> kitSmooth_{};
    std::array<float, kKitParamCount> kitValues_{};
    float kitLevel_ = 0.5f;
    float kitTune_ = 0.0f;
    float kitDecay_ = 1.0f;
    float kitTone_ = 0.5f;
    float kitPunch_ = 0.4f;
    float kitWidth_ = 1.0f;

    double sampleRate_ = kDefaultSampleRate;
    int controlCounter_ = 0;
};

} // namespace opk::plugins
