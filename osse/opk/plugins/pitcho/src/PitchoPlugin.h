#pragma once

// PitchO on OPK: real-time pitch shifter and harmonizer.
//
// Ported from the JUCE plugin at C:\Users\Asus\Downloads\pitch o\PitchO.
// The DSP core (dsp/) is the original JUCE-free engine, adopted unchanged.
// This shell replaces the JUCE processor: OPK parameters, events, state and
// meters in front of the same engine.
//
// Slice 1 covered the shifter and the harmonizer, host automation, note input,
// pitch bend, hold, versioned state and telemetry; slice 2 the embedded UI.
// Slice 3 adds cross-instance pitch sync, MIDI learn, A/B compare, factory
// programs and the UI actions behind them. MIDI channel filtering and MPE
// per-note bends still need channel information the current VST3 adapter drops
// for note events.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "PitchSync.h"

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>
#include <synth_foundation/SmoothedValue.h>

#include "dsp/Harmonizer.h"
#include "dsp/PitchDetector.h"
#include "dsp/PitchShifterCore.h"
#include "opk_params.generated.h"

namespace opk::plugins {

class PitchoPlugin final : public Plugin {
  public:
    // Order matches params.json exactly (the generated header is indexed by it).
    enum Param : int {
        kPitch = 0, kFormant, kPreserve, kEngine, kStereoMode, kRightOffset, kGranularAlign,
        kGesture, kSpring, kMass, kDamping, kLfoShape, kLfoRate, kLfoDepth, kLfoSyncBeats,
        kMix, kOutputGain, kSemitoneSnap, kGlideMs, kHold, kMpe, kBendRange, kTranspose,
        kSyncRole, kQuality, kMidiChannel,
        kMode, kHarmMode, kScaleRoot, kScaleType, kReferenceNote, kSnapMidi, kSnapDiatonic,
        kGlide, kSpread, kAttack, kRelease,
        kVoice0, // 8 voices x 5 fields: on, degree, detune, level, pan
        kPrimeCap = kVoice0 + 40,
        kNumParams,
    };

    enum VoiceField : int { kVoiceOn = 0, kVoiceDegree, kVoiceDetune, kVoiceLevel, kVoicePan };
    static constexpr int kVoiceStride = 5;
    static constexpr int kNumVoices = 8;
    static constexpr int voiceParam(int voice, VoiceField field) {
        return kVoice0 + voice * kVoiceStride + field;
    }

    PitchoPlugin() noexcept {
        static_assert(opk::generated::kPitchoParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerPitchoParams(params_);
        opk::generated::registerPitchoMeters(meters_);
        meterOutL_ = meters_.find("out.l");
        meterOutR_ = meters_.find("out.r");
        meterInL_ = meters_.find("in.l");
        meterInR_ = meters_.find("in.r");
        meterPitch_ = meters_.find("pitch.actual");
        meterNote_ = meters_.find("note.detected");
        meterSyncPitch_ = meters_.find("sync.pitch");
        meterSyncTranspose_ = meters_.find("sync.transpose");
        meterSyncKey_ = meters_.find("sync.key");
        meterSyncScale_ = meters_.find("sync.scale");
        meterVoices_ = meters_.find("voices.active");

        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
        for (auto& note : channelNote_) note = -1;
        for (auto& cc : midiCc_) cc.store(-1, std::memory_order_relaxed);
        abValid_.fill(false);
    }

    const PluginInfo& info() const noexcept override {
        static const PluginInfo kInfo{opk::generated::kPluginName,
                                      opk::generated::kPluginVendor,
                                      opk::generated::kPluginVersion,
                                      opk::generated::kPluginUniqueId,
                                      false};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }
    ParamChangeQueue* paramChanges() noexcept override { return &paramChanges_; }

    int latencySamples() const override { return latency_.load(std::memory_order_relaxed); }

    // Mono or stereo main in/out, matching the original plugin.
    int numBuses() const noexcept override { return 2; }
    BusInfo busInfo(int index) const noexcept override {
        switch (index) {
        case 0:
            return BusInfo{"main_in", "Main In", BusDirection::Input, BusKind::Main, 1, 2, false};
        case 1:
            return BusInfo{"main_out", "Main Out", BusDirection::Output, BusKind::Main, 1, 2,
                           false};
        default:
            return {};
        }
    }

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        blockSize_ = std::max(64, context.maxBlockSize);
        configure();

        mixSm_.setSampleRate(sampleRate_);
        mixSm_.setSmoothTimeMs(20.0f);
        gainSm_.setSampleRate(sampleRate_);
        gainSm_.setSmoothTimeMs(20.0f);
        mixSm_.setImmediate(raw(kMix));
        gainSm_.setImmediate(gainFromDb(raw(kOutputGain)));
        reset();
    }

    void reset() override {
        core_.reset();
        harmonizer_.reset();
        suggestDet_.reset();
        for (auto& ring : dryRing_)
            std::fill(ring.begin(), ring.end(), 0.0f);
        dryPos_ = 0;
        midiEvents_.clear();
        midiBendSemitones_ = 0.0f;
        for (auto& note : channelNote_) note = -1;
        for (auto& bend : channelBend_) bend = 0.0f;
        lastHarmMode_ = false;
        lastHold_ = false;
        lastMpe_ = false;
        syncedPitch_.store(0.0f, std::memory_order_relaxed);
        syncedTranspose_.store(0.0f, std::memory_order_relaxed);
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        const int frames = audio.numFrames;
        const int channels = std::min(audio.numChannels, 2);
        if (frames == 0 || channels == 0 || dryRing_[0].empty()) return;

        // ---- Events: parameter changes first (block-rate, like the original
        // APVTS reads), note/CC events into the harmonizer queue.
        midiEvents_.clear();
        const bool holdNotes = raw(kHold) > 0.5f;
        const bool mpeOn = raw(kMpe) > 0.5f;
        const int channelFilter = static_cast<int>(raw(kMidiChannel)); // 0 = all

        for (const Event& event : events) {
            switch (event.type) {
            case EventType::ParamValue:
                if (event.param >= 0 && event.param < kNumParams) {
                    targets_[static_cast<std::size_t>(event.param)].store(
                        plainFromNormalised(event.param, event.value), std::memory_order_relaxed);
                }
                break;

            case EventType::NoteOn:
            case EventType::NoteOff: {
                const int channel = event.channel + 1; // 1-based, like MIDI
                if (!mpeOn && channelFilter > 0 && channel != channelFilter) break;
                if (holdNotes && event.type == EventType::NoteOff) break;

                if (mpeOn) {
                    if (event.type == EventType::NoteOn) {
                        channelNote_[static_cast<std::size_t>(channel)] = event.note;
                        channelBend_[static_cast<std::size_t>(channel)] = 0.0f;
                    } else if (channelNote_[static_cast<std::size_t>(channel)] == event.note) {
                        channelNote_[static_cast<std::size_t>(channel)] = -1;
                    }
                }

                pushMidiEvent(event.sampleOffset,
                              event.type == EventType::NoteOn ? pitcho::MidiEvent::Type::NoteOn
                                                              : pitcho::MidiEvent::Type::NoteOff,
                              event.note, event.value);
                break;
            }

            case EventType::Midi: {
                const int status = event.midi[0] & 0xF0;
                const int channel = (event.midi[0] & 0x0F) + 1; // 1-based, like MIDI
                if (status == 0xE0) { // pitch bend: data1 LSB, data2 MSB
                    const float semis =
                        (static_cast<float>((event.midi[2] << 7) | event.midi[1]) - 8192.0f) /
                        8192.0f * raw(kBendRange);
                    // MPE: channels 2-16 bend their own note; the master
                    // channel (1) keeps the global bend, like the original.
                    if (mpeOn && channel > 1) channelBend_[static_cast<std::size_t>(channel)] = semis;
                    else midiBendSemitones_ = semis;
                } else if (status == 0xB0) {
                    const int cc = event.midi[1];
                    if (cc == 120 || cc == 123) { // all sound off / all notes off
                        midiBendSemitones_ = 0.0f;
                        for (auto& note : channelNote_) note = -1;
                        for (auto& bend : channelBend_) bend = 0.0f;
                        pushMidiEvent(event.sampleOffset, pitcho::MidiEvent::Type::AllNotesOff, 0,
                                      0.0f);
                    } else if (cc == 129) { // VST3 legacy pitch bend (MSB only)
                        midiBendSemitones_ =
                            (static_cast<float>(event.midi[2] << 7) - 8192.0f) / 8192.0f *
                            raw(kBendRange);
                    } else {
                        handleMidiCc(cc, event.midi[2]);
                    }
                }
                break;
            }

            case EventType::Transport:
                break;
            }
        }

        // Releasing hold must release the notes whose note-offs were swallowed.
        // Inserted at the front so it precedes any event at the same offset.
        if (lastHold_ && !holdNotes && midiEvents_.size() < midiEvents_.capacity()) {
            pitcho::MidiEvent e;
            e.sample = 0;
            e.type = pitcho::MidiEvent::Type::AllNotesOff;
            midiEvents_.insert(midiEvents_.begin(), e);
            // The release ends every held note: drop the per-channel MPE
            // tracking too, or later bends would target released voices.
            for (auto& note : channelNote_) note = -1;
        }
        lastHold_ = holdNotes;

        if (lastMpe_ && !mpeOn)
            for (auto& note : channelNote_) note = -1;
        lastMpe_ = mpeOn;

        // The harmonizer expects events ordered by sample offset.
        for (std::size_t i = 1; i < midiEvents_.size(); ++i) {
            const pitcho::MidiEvent e = midiEvents_[i];
            std::size_t j = i;
            while (j > 0 && midiEvents_[j - 1].sample > e.sample) {
                midiEvents_[j] = midiEvents_[j - 1];
                --j;
            }
            midiEvents_[j] = e;
        }

        // ---- Effective pitch / key / scale. A follower mirrors its master.
        float effPitch = raw(kPitch);
        float effTranspose = raw(kTranspose);
        int effKeyRoot = static_cast<int>(raw(kScaleRoot));
        int effScaleType = static_cast<int>(raw(kScaleType));

        const int syncRole = static_cast<int>(raw(kSyncRole));
        if (syncRole != 0 && !syncLock_.test_and_set(std::memory_order_acquire)) {
            if (syncHub_.isOpen()) {
                if (syncRole == 1) {
                    syncHub_.publish({raw(kPitch), raw(kTranspose), effKeyRoot, effScaleType,
                                      syncRevision_.fetch_add(1) + 1});
                } else {
                    pitcho::SyncSnapshot snapshot;
                    if (syncHub_.read(snapshot)) {
                        effPitch = snapshot.pitch;
                        effTranspose = snapshot.transpose;
                        effKeyRoot = snapshot.keyRoot;
                        effScaleType = snapshot.scaleType;
                        syncedPitch_.store(snapshot.pitch, std::memory_order_relaxed);
                        syncedTranspose_.store(snapshot.transpose, std::memory_order_relaxed);
                        meters_.setValue(meterSyncPitch_, snapshot.pitch);
                        meters_.setValue(meterSyncTranspose_, snapshot.transpose);
                        meters_.setValue(meterSyncKey_, static_cast<float>(snapshot.keyRoot));
                        meters_.setValue(meterSyncScale_, static_cast<float>(snapshot.scaleType));
                    }
                }
            }
            syncLock_.clear(std::memory_order_release);
        }

        const bool harmActive = raw(kMode) > 0.5f;
        if (harmActive != lastHarmMode_) {
            if (harmActive) harmonizer_.reset();
            else core_.reset();
            lastHarmMode_ = harmActive;
        }

        if (!harmActive) {
            pitcho::CoreParams p;
            p.pitchSemitones = effPitch + midiBendSemitones_ + effTranspose;
            p.formantSemitones = raw(kFormant);
            p.preserveFormants = raw(kPreserve) > 0.5f;
            p.engine = raw(kEngine) > 0.5f ? pitcho::EngineType::Granular
                                          : pitcho::EngineType::PhaseVocoder;
            p.stereo = raw(kStereoMode) > 0.5f ? pitcho::StereoMode::Independent
                                              : pitcho::StereoMode::Linked;
            p.rightOffsetSemitones = raw(kRightOffset);
            p.granularAlign = raw(kGranularAlign) > 0.5f;
            p.gestureEnabled = raw(kGesture) > 0.5f;
            p.spring = raw(kSpring);
            p.mass = raw(kMass);
            p.damping = raw(kDamping);
            p.lfoShape = static_cast<pitcho::TempoLFO::Shape>(static_cast<int>(raw(kLfoShape)));
            p.lfoRateHz = raw(kLfoRate);
            p.lfoDepthSemitones = raw(kLfoDepth);
            p.lfoSyncBeats = raw(kLfoSyncBeats);
            p.glideMs = raw(kGlideMs);
            p.pitchSnap = raw(kSemitoneSnap) > 0.5f;
            core_.setParams(p);
            core_.setTransport(context.transport.bpm, context.transport.ppqPosition,
                               context.transport.playing);
        } else {
            pitcho::HarmonizerParams hp;
            hp.mode = raw(kHarmMode) > 0.5f ? pitcho::HarmonizerMode::Diatonic
                                           : pitcho::HarmonizerMode::Midi;
            hp.rootPitchClass = effKeyRoot;
            hp.scale = static_cast<pitcho::ScaleType>(effScaleType);
            hp.referenceNote = static_cast<int>(raw(kReferenceNote));
            hp.snapMidiToScale = raw(kSnapMidi) > 0.5f;
            hp.snapDiatonicToScale = raw(kSnapDiatonic) > 0.5f;
            hp.dryLevel = 0.0f; // the mix stage below handles the dry signal
            hp.wetLevel = 1.0f;
            hp.preserveFormants = raw(kPreserve) > 0.5f;
            hp.glide = raw(kGlide);
            hp.stereoSpread = raw(kSpread);
            hp.pitchBendSemitones = midiBendSemitones_ + effTranspose;
            hp.attackMs = raw(kAttack);
            hp.releaseMs = raw(kRelease);
            hp.primeCap = raw(kPrimeCap) > 0.5f;
            for (int v = 0; v < kNumVoices; ++v) {
                auto& dv = hp.diatonic[v];
                dv.enabled = raw(voiceParam(v, kVoiceOn)) > 0.5f;
                dv.degreeOffset = static_cast<int>(raw(voiceParam(v, kVoiceDegree)));
                dv.detuneCents = raw(voiceParam(v, kVoiceDetune));
                dv.level = raw(voiceParam(v, kVoiceLevel));
                dv.pan = raw(voiceParam(v, kVoicePan));
            }
            harmonizer_.setParams(hp);
        }

        mixSm_.setTarget(raw(kMix));
        gainSm_.setTarget(gainFromDb(raw(kOutputGain)));

        // ---- Process in slices no larger than the prepared block size.
        const int maxChunk = std::max(1, blockSize_);
        const int latency = latency_.load(std::memory_order_relaxed);
        float inPeak[2] = {0.0f, 0.0f};
        float outPeak[2] = {0.0f, 0.0f};
        int eventIndex = 0;

        for (int start = 0; start < frames; start += maxChunk) {
            const int len = std::min(maxChunk, frames - start);
            float* chunkIo[2] = {audio.channels[0] + start,
                                 channels > 1 ? audio.channels[1] + start : nullptr};

            // Engines were prepared for two channels; a mono host block mirrors
            // channel 0 into the scratch channel instead of passing null.
            if (chunkIo[1] == nullptr) {
                std::copy_n(chunkIo[0], len, silenceChannel_.data());
                chunkIo[1] = silenceChannel_.data();
            }

            // Latency-aligned dry copy, non-finite input sanitised.
            for (int i = 0; i < len; ++i) {
                for (int c = 0; c < channels; ++c) {
                    float x = chunkIo[c][i];
                    if (!std::isfinite(x)) x = 0.0f;
                    chunkIo[c][i] = x;
                    inPeak[c] = std::max(inPeak[c], std::abs(x));
                    dryRing_[static_cast<std::size_t>(c)][static_cast<std::size_t>(dryPos_)] = x;
                    dryScratch_[static_cast<std::size_t>(c)][static_cast<std::size_t>(i)] =
                        dryRing_[static_cast<std::size_t>(c)]
                                [static_cast<std::size_t>((dryPos_ - latency) & dryMask_)];
                }
                dryPos_ = (dryPos_ + 1) & dryMask_;
            }

            // Input pitch tracking for the suggestion readout.
            for (int i = 0; i < len; ++i) {
                monoBuf_[static_cast<std::size_t>(i)] =
                    channels > 1 ? 0.5f * (dryScratch_[0][static_cast<std::size_t>(i)] +
                                          dryScratch_[1][static_cast<std::size_t>(i)])
                                 : dryScratch_[0][static_cast<std::size_t>(i)];
            }
            suggestDet_.push(monoBuf_.data(), len);

            if (harmActive) {
                int eventEnd = eventIndex;
                while (eventEnd < static_cast<int>(midiEvents_.size()) &&
                       midiEvents_[static_cast<std::size_t>(eventEnd)].sample < start + len) {
                    ++eventEnd;
                }
                for (int e = eventIndex; e < eventEnd; ++e)
                    midiEvents_[static_cast<std::size_t>(e)].sample -= start;

                harmonizer_.process(chunkIo, len,
                                    eventEnd > eventIndex
                                        ? midiEvents_.data() + eventIndex
                                        : nullptr,
                                    eventEnd - eventIndex);

                for (int e = eventIndex; e < eventEnd; ++e)
                    midiEvents_[static_cast<std::size_t>(e)].sample += start;
                eventIndex = eventEnd;

                // MPE: apply per-note bends to the voices after this slice's events.
                if (mpeOn) {
                    for (int ch = 2; ch <= 16; ++ch) {
                        if (channelNote_[static_cast<std::size_t>(ch)] >= 0) {
                            harmonizer_.setNoteBend(
                                channelNote_[static_cast<std::size_t>(ch)],
                                channelBend_[static_cast<std::size_t>(ch)]);
                        }
                    }
                }
                meters_.setValue(meterVoices_,
                                 static_cast<float>(harmonizer_.activeVoices()));
            } else {
                core_.process(chunkIo, len);
                meters_.setValue(meterPitch_, core_.getActualPitchSemitones());
            }

            for (int i = 0; i < len; ++i) {
                const float mix = mixSm_.next();
                const float gain = gainSm_.next();
                float frame[2] = {0.0f, 0.0f};
                for (int c = 0; c < channels; ++c) {
                    const float dry = dryScratch_[static_cast<std::size_t>(c)]
                                                  [static_cast<std::size_t>(i)];
                    const float wet = chunkIo[c][i];
                    const float y = (dry * (1.0f - mix) + wet * mix) * gain;
                    chunkIo[c][i] = y;
                    frame[c] = y;
                    outPeak[c] = std::max(outPeak[c], std::abs(y));
                }
                scope_.write(frame[0], channels > 1 ? frame[1] : frame[0]);
            }
        }

        meters_.setValue(meterInL_, levelDb(inPeak[0]));
        meters_.setValue(meterInR_, channels > 1 ? levelDb(inPeak[1]) : meters_.info(meterInR_).min);
        meters_.setValue(meterOutL_, levelDb(outPeak[0]));
        meters_.setValue(meterOutR_, channels > 1 ? levelDb(outPeak[1])
                                                 : meters_.info(meterOutR_).min);
        meters_.setValue(meterNote_, suggestDet_.voiced() ? suggestDet_.midi() : -1.0f);
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        recordUndoPoint();
        targets_[static_cast<std::size_t>(index)].store(plainValue, std::memory_order_relaxed);
        if (index == kSyncRole) updateSyncHub(static_cast<int>(plainValue));
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    void saveState(StateWriter& writer) const override {
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(params_.normalise(i, raw(i)));
        }
        // MIDI-learn map: trailing section, absent in presets written before it.
        std::uint32_t mapped = 0;
        for (const auto& cc : midiCc_) {
            if (cc.load(std::memory_order_relaxed) >= 0) ++mapped;
        }
        writer.writeU32(mapped);
        for (int i = 0; i < kNumParams; ++i) {
            const int cc = midiCc_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed);
            if (cc < 0) continue;
            writer.writeU64(params_.stableId(i));
            writer.writeU32(static_cast<std::uint32_t>(cc));
        }
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t count = 0;
        if (!reader.readU32(count)) return false;
        // A chunk with fewer parameters than this build (an older preset) keeps
        // defaults for the rest instead of the values of whatever loaded before.
        if (count < static_cast<std::uint32_t>(kNumParams)) applyDefaults();
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float normalised = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(normalised)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam) {
                targets_[static_cast<std::size_t>(index)].store(
                    params_.denormalise(index, normalised), std::memory_order_relaxed);
            }
        }
        // MIDI-learn bindings are part of the state: reset before applying the
        // incoming map so bindings from the previous state cannot survive a
        // preset load, and a preset without the trailing section clears them.
        learningParam_.store(-1, std::memory_order_relaxed);
        for (auto& cc : midiCc_) cc.store(-1, std::memory_order_relaxed);
        if (reader.remaining() >= 4) {
            std::uint32_t mapped = 0;
            if (!reader.readU32(mapped)) return false;
            for (std::uint32_t n = 0; n < mapped; ++n) {
                std::uint64_t id = 0;
                std::uint32_t cc = 0;
                if (!reader.readU64(id) || !reader.readU32(cc)) return false;
                const ParamIndex index = params_.find(id);
                if (index != kInvalidParam) {
                    midiCc_[static_cast<std::size_t>(index)].store(static_cast<int>(cc),
                                                                  std::memory_order_relaxed);
                }
            }
        }
        updateSyncHub(static_cast<int>(raw(kSyncRole)));
        return true;
    }

    // ---- Factory programs: the original factory preset bank.
    static constexpr int kNumPrograms = 6;

    int numPrograms() const override { return kNumPrograms; }

    const char* programName(int index) const override {
        static constexpr const char* kNames[kNumPrograms] = {
            "Whammy Octave", "Dive Bomb", "Vocal Formant",
            "Grain Cloud",   "Harmony Stack", "Detuned Choir",
        };
        return index >= 0 && index < kNumPrograms ? kNames[index] : nullptr;
    }

    int currentProgram() const override { return currentProgram_.load(std::memory_order_relaxed); }

    void setProgram(int index) override {
        if (index < 0 || index >= kNumPrograms) return;
        // Also reached from the audio thread (host program automation), so no
        // undo bookkeeping here: the undo stack is message-thread state.
        applyDefaults();
        auto set = [this](int param, float value) {
            targets_[static_cast<std::size_t>(param)].store(value, std::memory_order_relaxed);
        };
        switch (index) {
        case 0: // Whammy Octave
            set(kPitch, 12.0f); set(kSpring, 0.9f); set(kDamping, 0.45f);
            break;
        case 1: // Dive Bomb
            set(kPitch, -24.0f); set(kSpring, 0.35f); set(kMass, 0.7f); set(kDamping, 0.25f);
            break;
        case 2: // Vocal Formant
            set(kPitch, 5.0f); set(kPreserve, 1.0f); set(kFormant, -4.0f);
            break;
        case 3: // Grain Cloud
            set(kEngine, 1.0f); set(kPitch, -12.0f); set(kMix, 1.0f);
            break;
        case 4: // Harmony Stack
            set(kMode, 1.0f); set(kHarmMode, 0.0f);
            set(voiceParam(0, kVoiceDegree), 2.0f);
            set(voiceParam(1, kVoiceDegree), 4.0f);
            set(voiceParam(2, kVoiceOn), 1.0f);
            set(voiceParam(2, kVoiceDegree), -2.0f);
            break;
        case 5: // Detuned Choir
            set(kMode, 1.0f); set(kHarmMode, 1.0f); set(kSpread, 0.9f);
            set(voiceParam(0, kVoiceDetune), 8.0f);
            set(voiceParam(1, kVoiceDetune), -6.0f);
            set(voiceParam(2, kVoiceDetune), 5.0f);
            break;
        default:
            break;
        }
        currentProgram_.store(index, std::memory_order_relaxed);
    }

    // ---- UI protocol (message thread). The bridge resolves its native
    // functions with this JSON, and dispatches each key as a named event.
    std::string uiStateJson() override {
        std::string json = "{\"ab\":";
        json += std::to_string(abSlot_);

        json += ",\"learning\":";
        const int learning = learningParam_.load(std::memory_order_relaxed);
        if (learning >= 0 && learning < kNumParams) appendJsonString(json, params_.info(learning).id);
        else json += "null";

        json += ",\"midiMap\":{";
        bool first = true;
        for (int i = 0; i < kNumParams; ++i) {
            const int cc = midiCc_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed);
            if (cc < 0) continue;
            if (!first) json += ',';
            first = false;
            appendJsonString(json, params_.info(i).id);
            json += ':';
            json += std::to_string(cc);
        }
        json += "}}";
        return json;
    }

    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        if (actionId == "switchAB") {
            beginUndoableEdit();
            switchAB();
        } else if (actionId == "resetParameters") {
            beginUndoableEdit();
            applyDefaults();
        } else if (actionId == "undo") {
            undo();
        } else if (actionId == "redo") {
            redo();
        } else if (actionId == "startMidiLearn") {
            const ParamIndex index = params_.find(payload);
            if (index != kInvalidParam) learningParam_.store(index, std::memory_order_relaxed);
        } else if (actionId == "clearMidiLearn") {
            if (payload.empty()) {
                for (auto& cc : midiCc_) cc.store(-1, std::memory_order_relaxed);
            } else {
                const ParamIndex index = params_.find(payload);
                if (index != kInvalidParam)
                    midiCc_[static_cast<std::size_t>(index)].store(-1, std::memory_order_relaxed);
            }
        }
        // getAB / getMidiMap / getPresetList / getPresetTags / undo / redo just
        // return the state below; preset save/load is handled by the adapter.
        return uiStateJson();
    }

  private:
    using ParamSnapshot = std::array<float, static_cast<std::size_t>(kNumParams)>;

    float raw(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    float plainFromNormalised(ParamIndex index, float normalised) const noexcept {
        float plain = params_.denormalise(index, normalised);
        // Choice values are indices: a host's 0.4999 must land on 1, not 0.
        if (params_.info(index).kind == synth_foundation::ParamKind::Choice)
            plain = std::round(plain);
        return plain;
    }

    ParamSnapshot snapshot() const noexcept {
        ParamSnapshot values{};
        for (int i = 0; i < kNumParams; ++i) values[static_cast<std::size_t>(i)] = raw(i);
        return values;
    }

    void applySnapshot(const ParamSnapshot& values) noexcept {
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(values[static_cast<std::size_t>(i)],
                                                        std::memory_order_relaxed);
        }
    }

    void applyDefaults() noexcept {
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
    }

    // Undo/redo. OPK delivers no gesture boundaries, so a burst of changes
    // (one knob drag, a program recall's parameter storm) coalesces into one
    // undo point inside a time window.
    static constexpr int kUndoDepth = 32;

    void beginUndoableEdit() {
        pushUndoPoint();
        lastUndo_ = std::chrono::steady_clock::now();
    }

    void recordUndoPoint() {
        const auto now = std::chrono::steady_clock::now();
        if (now - lastUndo_ < std::chrono::milliseconds(600)) return;
        beginUndoableEdit();
    }

    void pushUndoPoint() {
        if (undoCount_ == kUndoDepth) {
            for (int i = 1; i < kUndoDepth; ++i)
                undoStack_[static_cast<std::size_t>(i - 1)] = undoStack_[static_cast<std::size_t>(i)];
            --undoCount_;
        }
        undoStack_[static_cast<std::size_t>(undoCount_++)] = snapshot();
        redoCount_ = 0;
    }

    void undo() {
        if (undoCount_ == 0) return;
        if (redoCount_ == kUndoDepth) {
            for (int i = 1; i < kUndoDepth; ++i)
                redoStack_[static_cast<std::size_t>(i - 1)] = redoStack_[static_cast<std::size_t>(i)];
            --redoCount_;
        }
        redoStack_[static_cast<std::size_t>(redoCount_++)] = snapshot();
        applySnapshot(undoStack_[static_cast<std::size_t>(--undoCount_)]);
        lastUndo_ = std::chrono::steady_clock::now();
    }

    void redo() {
        if (redoCount_ == 0) return;
        if (undoCount_ == kUndoDepth) {
            for (int i = 1; i < kUndoDepth; ++i)
                undoStack_[static_cast<std::size_t>(i - 1)] = undoStack_[static_cast<std::size_t>(i)];
            --undoCount_;
        }
        undoStack_[static_cast<std::size_t>(undoCount_++)] = snapshot();
        applySnapshot(redoStack_[static_cast<std::size_t>(--redoCount_)]);
        lastUndo_ = std::chrono::steady_clock::now();
    }

    // Message thread only: A/B slots hold full parameter snapshots.
    void switchAB() noexcept {
        abSlots_[static_cast<std::size_t>(abSlot_)] = snapshot();
        abValid_[static_cast<std::size_t>(abSlot_)] = true;
        abSlot_ = 1 - abSlot_;
        if (abValid_[static_cast<std::size_t>(abSlot_)]) {
            applySnapshot(abSlots_[static_cast<std::size_t>(abSlot_)]);
        } else {
            // First use: both slots start identical.
            abSlots_[static_cast<std::size_t>(abSlot_)] = snapshot();
            abValid_[static_cast<std::size_t>(abSlot_)] = true;
        }
    }

    // Message thread: opening shared memory allocates, so the audio thread only
    // ever touches an already-open hub, under a try-lock.
    void updateSyncHub(int role) {
        while (syncLock_.test_and_set(std::memory_order_acquire)) {
        }
        if (role == 0) syncHub_.close();
        else syncHub_.open(role == 1); // master writes, follower reads
        syncLock_.clear(std::memory_order_release);
    }

    // Audio thread: bind a pending learn target, or apply a bound CC.
    void handleMidiCc(int controllerNumber, int controllerValue) noexcept {
        // Channel-mode messages (120-127) are not learnable: the ones that
        // matter are handled by the caller, the rest must not reach MIDI learn.
        if (controllerNumber >= 120) return;
        const int learn = learningParam_.load(std::memory_order_relaxed);
        if (learn >= 0 && learn < kNumParams) {
            midiCc_[static_cast<std::size_t>(learn)].store(controllerNumber,
                                                          std::memory_order_relaxed);
            learningParam_.store(-1, std::memory_order_relaxed);
            return;
        }
        for (int i = 0; i < kNumParams; ++i) {
            if (midiCc_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed) !=
                controllerNumber) {
                continue;
            }
            const float normalised = static_cast<float>(controllerValue) / 127.0f;
            targets_[static_cast<std::size_t>(i)].store(plainFromNormalised(i, normalised),
                                                        std::memory_order_relaxed);
            // Report to the host so automation and the editor follow.
            paramChanges_.push({i, normalised});
        }
    }

    static void appendJsonString(std::string& out, std::string_view text) {
        out += '"';
        for (const char ch : text) {
            if (ch == '"' || ch == '\\') out += '\\';
            out += ch;
        }
        out += '"';
    }

    static float gainFromDb(float db) noexcept { return std::pow(10.0f, db * 0.05f); }
    static float levelDb(float linear) noexcept {
        return 20.0f * std::log10(std::max(linear, 1e-6f));
    }

    static int overlapForQuality(int qualityIndex) noexcept {
        switch (qualityIndex) {
        case 0: return 2;  // Fast
        case 2: return 8;  // High
        default: return 4; // Normal
        }
    }

    void pushMidiEvent(int sample, pitcho::MidiEvent::Type type, int note, float velocity) noexcept {
        if (midiEvents_.size() >= midiEvents_.capacity()) return; // never allocate on the audio thread
        pitcho::MidiEvent e;
        e.sample = sample;
        e.type = type;
        e.note = note;
        e.velocity = velocity;
        midiEvents_.push_back(e);
    }

    // Message thread, audio suspended: allocates everything process() needs.
    void configure() {
        const int overlap = overlapForQuality(static_cast<int>(raw(kQuality)));

        pitcho::CoreConfig cfg;
        cfg.channels = 2;
        cfg.maxBlock = blockSize_;
        cfg.overlap = overlap;
        core_.prepare(sampleRate_, cfg);
        latency_.store(core_.getLatencySamples(), std::memory_order_relaxed);

        pitcho::HarmonizerConfig hc;
        hc.channels = 2;
        hc.maxBlock = blockSize_;
        hc.maxVoices = kNumVoices;
        hc.overlap = overlap;
        harmonizer_.prepare(sampleRate_, hc);

        suggestDet_.prepare(sampleRate_);
        monoBuf_.assign(static_cast<std::size_t>(blockSize_), 0.0f);
        silenceChannel_.assign(static_cast<std::size_t>(blockSize_), 0.0f);
        for (auto& scratch : dryScratch_) scratch.assign(static_cast<std::size_t>(blockSize_), 0.0f);

        int need = latency_.load(std::memory_order_relaxed) + blockSize_ + 2;
        int size = 1;
        while (size < need) size <<= 1;
        dryMask_ = size - 1;
        dryPos_ = 0;
        for (auto& ring : dryRing_) ring.assign(static_cast<std::size_t>(size), 0.0f);

        midiEvents_.clear();
        midiEvents_.reserve(2048);
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    Scope scope_;
    MeterIndex meterOutL_ = kInvalidMeter;
    MeterIndex meterOutR_ = kInvalidMeter;
    MeterIndex meterInL_ = kInvalidMeter;
    MeterIndex meterInR_ = kInvalidMeter;
    MeterIndex meterPitch_ = kInvalidMeter;
    MeterIndex meterNote_ = kInvalidMeter;
    MeterIndex meterSyncPitch_ = kInvalidMeter;
    MeterIndex meterSyncTranspose_ = kInvalidMeter;
    MeterIndex meterSyncKey_ = kInvalidMeter;
    MeterIndex meterSyncScale_ = kInvalidMeter;
    MeterIndex meterVoices_ = kInvalidMeter;

    std::array<std::atomic<float>, kNumParams> targets_{};
    synth_foundation::SmoothedValue mixSm_;
    synth_foundation::SmoothedValue gainSm_;

    pitcho::PitchShifterCore core_;
    pitcho::Harmonizer harmonizer_;
    pitcho::PitchDetector suggestDet_;

    std::vector<float> dryRing_[2];
    std::vector<float> dryScratch_[2];
    std::vector<float> monoBuf_;
    std::vector<float> silenceChannel_;
    int dryMask_ = 0;
    int dryPos_ = 0;

    std::vector<pitcho::MidiEvent> midiEvents_;
    std::array<int, 17> channelNote_{};
    std::array<float, 17> channelBend_{};
    float midiBendSemitones_ = 0.0f;
    bool lastHold_ = false;
    bool lastMpe_ = false;
    bool lastHarmMode_ = false;

    // A/B compare: two full parameter snapshots (message thread only).
    std::array<ParamSnapshot, 2> abSlots_{};
    std::array<bool, 2> abValid_{};
    int abSlot_ = 0;
    // Written by setProgram, which host program automation can reach on the
    // audio thread while the message thread reads it (getState, UI).
    std::atomic<int> currentProgram_{0};

    // Undo/redo history (message thread only).
    std::array<ParamSnapshot, kUndoDepth> undoStack_{};
    std::array<ParamSnapshot, kUndoDepth> redoStack_{};
    int undoCount_ = 0;
    int redoCount_ = 0;
    std::chrono::steady_clock::time_point lastUndo_{};

    // MIDI learn: cc per parameter (-1 = unbound), applied on the audio thread.
    std::array<std::atomic<int>, kNumParams> midiCc_{};
    std::atomic<int> learningParam_{-1};
    // Audio thread -> host: values the plugin changed itself (drained by the adapter).
    ParamChangeQueue paramChanges_;

    // Cross-instance sync: opened on the message thread, read/written on audio.
    pitcho::PitchSyncHub syncHub_;
    std::atomic_flag syncLock_ = ATOMIC_FLAG_INIT;
    std::atomic<std::uint32_t> syncRevision_{0};
    std::atomic<float> syncedPitch_{0.0f};
    std::atomic<float> syncedTranspose_{0.0f};

    std::atomic<int> latency_{0};
    double sampleRate_ = kDefaultSampleRate;
    int blockSize_ = kDefaultBlockSize;
};

} // namespace opk::plugins
