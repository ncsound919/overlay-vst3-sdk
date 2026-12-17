#pragma once

// SmokinMelody on OPK: a seeded chord-progression generator with a built-in
// audition synth.
//
// Ported from the JUCE plugin E:\VST PLUGINS\SmokinMelody
// (source/plugin/source/PluginProcessor.{h,cpp}). The JUCE-free engine under
// src/smokin is the original core, copied verbatim; this header re-expresses
// the JUCE shell on opk::Plugin:
//
//   - the ten APVTS parameters keep their order, ranges, defaults and choice
//     lists, with lowercase OPK ids (seed, bars, root, mode, strain_a, ...);
//   - the rest of the Under-the-Hood engine state (register, tempo, bass,
//     accents, drum bank, track mute/solo, player, custom strain weights) is
//     exposed as additional parameters so the declarative OPK surface can
//     reach it - the original kept it outside APVTS;
//   - generation runs on the message thread; the audio thread only reads an
//     immutable, fixed-capacity snapshot (three rotating slots, atomic index)
//     and renders the audition voice through the same sine/envelope voice as
//     the original juce::Synthesiser;
//   - the UI protocol (snapshot / puff / random / weights / tracks / player /
//     MIDI export) is carried through uiAction()/uiStateJson().

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "opk_params.generated.h"

#include "smokin/arrange/arranger.hpp"
#include "smokin/harmony/agents.hpp"
#include "smokin/harmony/blend.hpp"
#include "smokin/harmony/generator.hpp"
#include "smokin/harmony/reharmonize.hpp"
#include "smokin/harmony/song.hpp"
#include "smokin/harmony/strain.hpp"
#include "smokin/midi/midi.hpp"
#include "smokin/music/chord.hpp"
#include "smokin/music/key.hpp"
#include "smokin/music/pitch.hpp"
#include "smokin/music/theory.hpp"
#include "smokin/music/voicing.hpp"

// Perry Synth's engine (the opk/plugins/perry-synth DSP), reused as the
// audition instrument instead of the original sine voice.
#include "perry/Dsp.h"
#include "perry/WavLoad.h"

// The Rompler one-shot catalog behind the sample layer of the audition.
#include "rompler/Bank.h"

// Humanized formant vocal engine for the background-vocal part.
#include "vox/VoxEngine.h"

// Per-track insert chains, channel state and the mixer UI payload.
#include "mixer/MixerFx.h"

// Factory patches for the audition synth, generated from the OPK preset forge
// banks (Bass / Pads / Leads / Plucks / Keys).
#include "synth/SynthPresets.generated.h"

namespace opk::plugins {

class SmokinmelodyPlugin final : public Plugin {
  public:
    // Order is the APVTS order of the original (seed, bars, root, mode,
    // strainA, strainB, blend, audition, swing, complexity) followed by the
    // Under-the-Hood state. The enum indexes params.json: never reorder.
    enum Param : int {
        kSeed = 0,
        kBars,
        kRoot,
        kMode,
        kStrainA,
        kStrainB,
        kBlend,
        kAudition,
        kSwing,
        kComplexity,
        kRegisterLow,
        kRegisterHigh,
        kRegisterSpan,
        kTempo,
        kBassBehavior,
        kAccentBehavior,
        kDrumBank,
        kTrackProgressionMute,
        kTrackBassMute,
        kTrackAccentsMute,
        kTrackRhythmMute,
        kTrackProgressionSolo,
        kTrackBassSolo,
        kTrackAccentsSolo,
        kTrackRhythmSolo,
        kPlayerEnabled,
        kBlendMode,
        kWeightTrap,
        kWeightDrill,
        kWeightHouse,
        kWeightPop,
        kWeightJazz,
        kWeightGospel,
        kWeightHipHop,
        kWeightRnb,
        kWeightNeoSoul,
        kReharmEnabled,
        kReharmFlavor,
        kReharmIntensity,
        kReharmSubstitutions,
        kReharmModal,
        kReharmExtensions,
        kReharmPassing,
        kReharmInversions,
        kStyleKeys,
        kStyleBass,
        kStyleGuitar,
        kStyleStrings,
        kStyleLead,
        kStylePad,
        kAgentCriticOn,
        kAgentCriticShift,
        kAgentMelodyOn,
        kAgentMelodyShift,
        kAgentCreativityOn,
        kAgentCreativityShift,
        kAgentCohesionOn,
        kAgentCohesionShift,
        kSongEnabled,
        kSongBars,
        kRomplerOn,
        kRomplerCategory,
        kRomplerPick,
        kRomplerLevel,
        kStyleVocals,
        kTrackVocalsMute,
        kTrackVocalsSolo,
        kVoxOn,
        kVoxVowel,
        kVoxFormant,
        kVoxChoir,
        kVoxBreath,
        kVoxVibrato,
        kVoxHumanize,
        kVoxLevel,
        kSynthPreset,
        // Mixer channel strips: gain (dB) and pan per track, master gain.
        kMixProgressionGain,
        kMixProgressionPan,
        kMixBassGain,
        kMixBassPan,
        kMixAccentsGain,
        kMixAccentsPan,
        kMixRhythmGain,
        kMixRhythmPan,
        kMixVocalsGain,
        kMixVocalsPan,
        kMixMasterGain,
        kNumParams,
    };

    /// True for the mixer channel parameters (gain/pan): they never feed the
    /// generator, so changing one must not schedule a regeneration.
    static constexpr bool isMixerParam(int index) noexcept {
        return index >= kMixProgressionGain && index <= kMixMasterGain;
    }

    /// Gain/pan parameter index for a mixer channel (0..4 tracks, 5 master).
    static constexpr int mixGainParam(int channel) noexcept {
        return channel >= 0 && channel < mixer::kTrackCount
                   ? kMixProgressionGain + channel * 2
                   : kMixMasterGain;
    }
    static constexpr int mixPanParam(int channel) noexcept {
        return channel >= 0 && channel < mixer::kTrackCount
                   ? kMixProgressionGain + channel * 2 + 1
                   : -1;
    }

    // Original bar choices (the UI shows the count, the parameter is the index).
    static constexpr std::array<int, 3> kBarChoices{2, 4, 8};
    static constexpr int kStrainCount = smokin::harmony::strainCount;
    static constexpr int kTrackCount = 5;
    static constexpr int vocalTrackChannel = 5;
    static constexpr int kMaxSnapshotNotes = 2048;
    static constexpr int kMaxVoices = 16;
    static constexpr int kMaxScheduledNotes = 1024;
    static constexpr int kMaxLedgerEntries = 500;

    SmokinmelodyPlugin() {
        static_assert(opk::generated::kSmokinmelodyParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerSmokinmelodyParams(params_);
        opk::generated::registerSmokinmelodyMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        for (int t = 0; t < mixer::kTrackCount; ++t) {
            trackMeters_[static_cast<std::size_t>(t)] =
                meters_.find(std::string(mixer::trackId(t)) + ".lvl");
        }
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
        regenerate();
    }

    ~SmokinmelodyPlugin() override { stopPlayerWorker(); }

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

    /// Soundbank root for the Rompler one-shot layer (message thread).
    void setRomplerBankPath(std::string path) {
        const std::lock_guard<std::mutex> lock(mutex_);
        romplerBankPath_ = std::move(path);
        romplerScanned_ = false;
    }

    int romplerCategoryCount() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return romplerBank_.categoryCount();
    }

    std::string romplerLoadedFile() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return loadedRomplerPath_;
    }

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        {
            // The player worker may be regenerating; the bank and the one-shot
            // slot are shared with it.
            const std::lock_guard<std::mutex> lock(mutex_);
            for (perry::PerryDSP& synth : synths_) synth.prepare(sampleRate_);
            vox_.prepare(sampleRate_);
            voxEnabled_ = raw(kVoxOn) > 0.5f;
            applyVoxControls();
            romplerScanned_ = false;
            refreshRomplerOneShot();
            appliedSynthPreset_ = -1;
            appliedRomplerLevel_ = -1.0f;
            applySynthPatchIfNeeded();
            prepared_ = true;
        }
        prepareMixer(context.maxBlockSize);
        startPlayerWorker();
        reset();
    }

    void reset() override {
        clearVoices();
        resetMixerDsp();
        pendingMixerReset_.store(false, std::memory_order_release);
        mixerSmoothInit_ = false;
        internalBeats_ = 0.0;
        wasPlaying_ = false;
        lastLoopIndex_ = -1;
        playerWasEnabled_ = false;
        pendingLoops_.store(0, std::memory_order_relaxed);
        pendingRegenerate_.store(false, std::memory_order_relaxed);
        for (int i = 0; i < meters_.size(); ++i) {
            meters_.setValue(i, meters_.info(i).min);
        }
        scope_.clear();
    }

    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;
        const int numSamples = audio.numFrames;
        if (numSamples <= 0) return;

        // A mixer reset requested from the UI or a state load is flushed here
        // (audio thread) before rendering, so the message thread never touches
        // delay/reverb buffers while process() is running.
        if (pendingMixerReset_.exchange(false, std::memory_order_acq_rel)) {
            resetMixerDsp();
        }

        // A generator: incoming audio is ignored, the output is ours.
        for (int channel = 0; channel < audio.numChannels; ++channel) {
            if (audio.channels[channel] != nullptr) {
                std::fill_n(audio.channels[channel], static_cast<std::size_t>(numSamples), 0.0f);
            }
        }

        // 1. Parameter automation and channel-wide MIDI.
        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
                if (event.param >= kRomplerOn && event.param <= kRomplerLevel) {
                    // Reloading the one-shot reads a file; the worker does it.
                    pendingRompler_.store(true, std::memory_order_relaxed);
                } else if (event.param >= kVoxOn && event.param <= kVoxLevel) {
                    // Vox controls are read live by the audio thread below.
                } else if (event.param == kSynthPreset) {
                    // The synth patch is applied live in applySynthPatchIfNeeded().
                } else if (event.param != kAudition && event.param != kTempo &&
                           event.param != kPlayerEnabled && !isMixerParam(event.param) &&
                           context.processMode == ProcessMode::Realtime) {
                    // The loop is regenerated by the player worker; the audio
                    // thread never runs the generator. Offline renders stay
                    // deterministic (no asynchronous regeneration).
                    pendingRegenerate_.store(true, std::memory_order_relaxed);
                }
            } else if (event.type == EventType::Midi) {
                const int status = event.midi[0] & 0xF0;
                if (status == 0xB0 && (event.midi[1] == 120 || event.midi[1] == 123)) {
                    allNotesOff();
                }
            } else if (event.type == EventType::NoteOn) {
                // Port extension: the on-screen keys audition the synth. The
                // original ignored incoming notes (it only generated).
                // Played notes feed the Progression strip so they audition
                // through the first mixer channel.
                if (event.note >= 0 && event.note <= 127) {
                    if (event.value > 0.0f) {
                        startVoice(0, event.note, std::clamp(event.value, 0.0f, 1.0f));
                    } else {
                        stopVoice(0, event.note);
                    }
                }
            } else if (event.type == EventType::NoteOff) {
                if (event.note >= 0 && event.note <= 127) stopVoice(0, event.note);
            }
        }

        // Live vocal-engine controls (formant, vowel, choir, humanize...) and
        // the audition synth patch (reads the seed/preset/rompler atomics).
        applyVoxControls();
        applySynthPatchIfNeeded();

        // 2. Transport. A host that reports nothing looks like an all-default
        //    transport; mirror JUCE's "no play head" behaviour and free-run
        //    then. Any real host position switches to host sync.
        const bool hasHostTransport =
            context.transport.playing || context.transport.ppqPosition != 0.0 ||
            context.samplePosition != 0 || context.transport.bpm != 120.0;
        const bool playing = hasHostTransport ? context.transport.playing : true;
        const double bpm = hasHostTransport ? (context.transport.bpm > 0.0
                                                  ? context.transport.bpm
                                                  : 120.0)
                                            : static_cast<double>(raw(kTempo));
        const double ppq = context.transport.ppqPosition;
        hostPlaying_.store(playing, std::memory_order_relaxed);
        hostBpm_.store(bpm, std::memory_order_relaxed);
        hostPpq_.store(hasHostTransport ? ppq : internalBeats_, std::memory_order_relaxed);

        if (!playing) {
            if (wasPlaying_) {
                allNotesOff();
            }
            wasPlaying_ = false;
            internalBeats_ = ppq;
            renderStandaloneVoices(audio, numSamples);
            publishMetersAndScope(audio, numSamples);
            return;
        }
        wasPlaying_ = true;

        const double blockStart = hasHostTransport ? ppq : internalBeats_;
        const double beatsPerBlock =
            static_cast<double>(numSamples) * bpm / (60.0 * sampleRate_);
        const double blockEnd = blockStart + beatsPerBlock;

        // 3. Player mode advances one take per loop of the current section.
        const bool playerEnabled = raw(kPlayerEnabled) > 0.5f &&
                                   context.processMode == ProcessMode::Realtime;
        if (playerEnabled) {
            const int bars = kBarChoices[static_cast<std::size_t>(clampInt(
                static_cast<int>(std::lround(raw(kBars))), 0, static_cast<int>(kBarChoices.size()) - 1))];
            const double loopLength = std::max(1.0, static_cast<double>(bars) * 4.0);
            const int loopIndex = static_cast<int>(std::floor(blockStart / loopLength));
            if (!playerWasEnabled_ || lastLoopIndex_ < 0) {
                lastLoopIndex_ = loopIndex;
            } else if (loopIndex > lastLoopIndex_) {
                pendingLoops_.fetch_add(loopIndex - lastLoopIndex_, std::memory_order_relaxed);
                lastLoopIndex_ = loopIndex;
            } else if (loopIndex < lastLoopIndex_) {
                lastLoopIndex_ = loopIndex; // the transport restarted
            }
        } else {
            lastLoopIndex_ = -1;
        }
        playerWasEnabled_ = playerEnabled;

        // 4. Schedule the loop window into the audition synth.
        if (raw(kAudition) > 0.5f) {
            const int slot = activeSlot_.load(std::memory_order_acquire);
            const Snapshot& snapshot = slots_[static_cast<std::size_t>(slot)];
            if (snapshot.count > 0) {
                scheduleWindow(snapshot, blockStart, blockEnd, numSamples, audio);
            } else {
                renderStandaloneVoices(audio, numSamples);
            }
        } else {
            // Notes played from the host still audition with the loop off.
            renderStandaloneVoices(audio, numSamples);
        }

        internalBeats_ = blockEnd;
        publishMetersAndScope(audio, numSamples);
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(plainValue, std::memory_order_relaxed);
        if (index == kStrainA || index == kStrainB || index == kBlend) {
            // A pair edit takes the engine back to the A x B blend (original
            // setParam behaviour).
            setTarget(kBlendMode, 0.0f);
        }
        if (index == kRegisterLow || index == kRegisterHigh) {
            // Same repair as the original applySettingsJson: an inverted range
            // widens the top instead of leaving an empty register.
            const int low = clampInt(static_cast<int>(std::lround(raw(kRegisterLow))), 0, 127);
            const int high = clampInt(static_cast<int>(std::lround(raw(kRegisterHigh))), 0, 127);
            if (high <= low) setTarget(kRegisterHigh, static_cast<float>(std::min(127, low + 12)));
        }
        // Every parameter that feeds generation re-renders the loop. The
        // audition switch, tempo and player toggle are read at play time.
        if (index >= kRomplerOn && index <= kRomplerLevel) {
            // The one-shot reload reads files; the worker applies it.
            pendingRompler_.store(true, std::memory_order_relaxed);
            workerCv_.notify_all();
        } else if (index >= kVoxOn && index <= kVoxLevel) {
            // Vocal engine controls are applied live on the audio thread.
        } else if (index == kSynthPreset) {
            // The synth patch is applied live on the audio thread.
        } else if (index != kAudition && index != kTempo && index != kPlayerEnabled &&
                   !isMixerParam(index)) {
            // Regeneration is expensive (song mode renders a whole form).
            // Coalesce on the worker thread instead of blocking the host's
            // parameter thread; the worker applies the latest values.
            pendingRegenerate_.store(true, std::memory_order_relaxed);
            workerCv_.notify_all();
        }
    }

    /// Runs any coalesced parameter regeneration on the calling thread. The
    /// host-free tests use it; a host never needs it (the worker does it).
    void flushPendingWork() {
        if (pendingRegenerate_.exchange(false, std::memory_order_relaxed)) {
            regenerate();
        }
        if (pendingRompler_.exchange(false, std::memory_order_relaxed)) {
            const std::lock_guard<std::mutex> lock(mutex_);
            refreshRomplerOneShot();
        }
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // ---- State: parameters by stable id + the player ledger -----------------
    void saveState(StateWriter& writer) const override {
        const std::lock_guard<std::mutex> lock(mutex_);
        writer.writeU32(kStateMagic);
        writer.writeU32(kStateVersion);
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }
        writer.writeU32(static_cast<std::uint32_t>(ledger_.size()));
        for (const LedgerEntry& entry : ledger_) {
            writer.writeString(entry.id);
            writer.writeU64(entry.seed);
            writer.writeU32(static_cast<std::uint32_t>(entry.bars));
            writer.writeU32(static_cast<std::uint32_t>(entry.root));
            writer.writeU32(static_cast<std::uint32_t>(entry.mode));
            writer.writeU32(static_cast<std::uint32_t>(entry.strainA));
            writer.writeU32(static_cast<std::uint32_t>(entry.strainB));
            writer.writeF32(entry.blend);
            writer.writeU8(entry.favorite ? 1u : 0u);
            writer.writeU64(static_cast<std::uint64_t>(entry.createdAt));
            writer.writeU32(static_cast<std::uint32_t>(entry.chords.size()));
            for (const std::string& chord : entry.chords) writer.writeString(chord);
            writer.writeU32(static_cast<std::uint32_t>(entry.romans.size()));
            for (const std::string& roman : entry.romans) writer.writeString(roman);
        }
        writer.writeString(currentEntryId_);
        // Version 2: the mixer insert chains (three slots per channel).
        mixerState_.save(writer);
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t magic = 0;
        std::uint32_t version = 0;
        if (!reader.readU32(magic) || magic != kStateMagic) return false;
        if (!reader.readU32(version) || version > kStateVersion) return false;

        std::uint32_t count = 0;
        if (!reader.readU32(count)) return false;
        if (count > static_cast<std::uint32_t>(kMaxParams)) return false;

        const std::lock_guard<std::mutex> lock(mutex_);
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

        std::uint32_t entries = 0;
        if (!reader.readU32(entries)) return false;
        if (entries > static_cast<std::uint32_t>(kMaxLedgerEntries)) return false;
        ledger_.clear();
        ledger_.reserve(entries);
        for (std::uint32_t n = 0; n < entries; ++n) {
            LedgerEntry entry;
            std::string_view text;
            std::uint32_t value = 0;
            if (!reader.readString(text)) return false;
            entry.id = std::string(text);
            if (!reader.readU64(entry.seed) || !reader.readU32(value)) return false;
            entry.bars = static_cast<int>(value);
            if (!reader.readU32(value)) return false;
            entry.root = static_cast<int>(value);
            if (!reader.readU32(value)) return false;
            entry.mode = static_cast<int>(value);
            if (!reader.readU32(value)) return false;
            entry.strainA = static_cast<int>(value);
            if (!reader.readU32(value)) return false;
            entry.strainB = static_cast<int>(value);
            if (!reader.readF32(entry.blend)) return false;
            std::uint8_t favorite = 0;
            if (!reader.readU8(favorite)) return false;
            entry.favorite = favorite != 0;
            std::uint64_t createdAt = 0;
            if (!reader.readU64(createdAt)) return false;
            entry.createdAt = static_cast<std::int64_t>(createdAt);
            if (!reader.readU32(value)) return false;
            if (value > 512) return false;
            for (std::uint32_t c = 0; c < value; ++c) {
                if (!reader.readString(text)) return false;
                entry.chords.emplace_back(text);
            }
            if (!reader.readU32(value)) return false;
            if (value > 512) return false;
            for (std::uint32_t r = 0; r < value; ++r) {
                if (!reader.readString(text)) return false;
                entry.romans.emplace_back(text);
            }
            ledger_.push_back(std::move(entry));
        }

        std::string_view currentId;
        if (!reader.readString(currentId)) return false;
        currentEntryId_ = std::string(currentId);

        // Version 2 appends the mixer strips; version 1 states keep defaults.
        if (version >= 2) {
            if (!mixerState_.load(reader)) return false;
        } else {
            mixerState_.reset();
        }
        // The chains are cleared by the audio thread on its next block, never
        // from this (message) thread while audio may be running.
        pendingMixerReset_.store(true, std::memory_order_release);

        regenerateLocked();
        return true;
    }

    // ---- UI protocol (the original native bridge) ---------------------------
    std::string uiStateJson() override {
        const std::lock_guard<std::mutex> lock(mutex_);
        return snapshotJsonLocked();
    }

    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        bool regenerateNeeded = false;

        if (actionId == "generate.puff") {
            setSeed(bumpSeed());
            regenerateNeeded = true;
        } else if (actionId == "generate.random") {
            rollDice();
            regenerateNeeded = true;
        } else if (actionId == "player.next") {
            advancePlayerTake();
            regenerateNeeded = false; // it regenerates itself
        } else if (actionId == "player.like") {
            likeCurrentTake();
        } else if (actionId == "player.clear") {
            clearUnkeptTakes();
        } else if (actionId == "player.reset") {
            resetLedger();
        } else if (actionId == "player.load") {
            loadTake(std::string(payload));
            regenerateNeeded = false;
        } else if (actionId == "player.play" || actionId == "player.stop") {
            setTarget(kPlayerEnabled, actionId == "player.play" ? 1.0f : 0.0f);
        } else if (actionId == "blend.sync") {
            syncWeightsFromPair();
            regenerateNeeded = true;
        } else if (actionId.starts_with("blend.solo.")) {
            soloStrain(actionId.substr(11));
            regenerateNeeded = true;
        } else if (actionId == "midi.export") {
            exportMidi(payload);
        } else if (actionId == "mixer.slot") {
            // "channel|slot|type|enabled|p0,p1,..." edits one insert slot.
            mixer::applySlotCommand(mixerState_, payload);
        } else if (actionId == "mixer.reset") {
            mixerState_.reset();
            // Delay/reverb tails are flushed on the audio thread.
            pendingMixerReset_.store(true, std::memory_order_release);
        } else if (actionId == "snapshot") {
            // Nothing to do: the state is the reply.
        }

        if (regenerateNeeded) regenerate();
        return uiStateJson();
    }

  private:
    // ---- Fixed-capacity audio snapshot --------------------------------------
    struct NoteEvent {
        double startBeats = 0.0;
        double lengthBeats = 1.0;
        int pitch = 60;
        int velocity = 100;
        int channel = 1;
    };

    struct Snapshot {
        int bars = 4;
        int count = 0;
        std::array<NoteEvent, kMaxSnapshotNotes> notes{};
    };

    struct TrackCount {
        std::string name;
        int notes = 0;
    };

    // Message-thread side of a generation (strings may allocate there; the
    // audio thread never sees them).
    struct DisplayState {
        int revision = 0;
        std::string label;
        std::array<double, kStrainCount> weights{};
        std::vector<std::string> chordSymbols;
        std::vector<std::string> romanNumerals;
        std::vector<std::vector<int>> chordVoicings;
        std::vector<TrackCount> trackCounts;
    };

    struct LedgerEntry {
        std::string id;
        std::uint64_t seed = 0;
        int bars = 4;
        int root = 0;
        int mode = 0;
        int strainA = 0;
        int strainB = 0;
        float blend = 0.5f;
        bool favorite = false;
        std::int64_t createdAt = 0;
        std::vector<std::string> chords;
        std::vector<std::string> romans;
    };

    // ---- Audition synth (port of the original AuditionVoice) ---------------
    // ---- Parameter helpers --------------------------------------------------
    float raw(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    void setTarget(int index, float value) noexcept {
        targets_[static_cast<std::size_t>(index)].store(
            params_.info(index).clamp(value), std::memory_order_relaxed);
    }

    static int clampInt(int value, int low, int high) noexcept {
        return value < low ? low : (value > high ? high : value);
    }

    int choice(int index, int count) const noexcept {
        return clampInt(static_cast<int>(std::lround(raw(index))), 0, count - 1);
    }

    int seedValue() const noexcept {
        return clampInt(static_cast<int>(std::lround(raw(kSeed))), 1, 999999);
    }

    int bumpSeed() const noexcept {
        const int next = seedValue() + 1;
        return next > 999999 ? 1 : next;
    }

    void setSeed(int seed) noexcept { setTarget(kSeed, static_cast<float>(seed)); }

    // Deterministic dice: the same seed always rolls the same next take.
    static std::uint64_t splitMix(std::uint64_t value) noexcept {
        value += 0x9E3779B97F4A7C15ULL;
        value = (value ^ (value >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        value = (value ^ (value >> 27U)) * 0x94D049BB133111EBULL;
        return value ^ (value >> 31U);
    }

    void rollDice() noexcept {
        const std::uint64_t rolled = splitMix(static_cast<std::uint64_t>(seedValue()));
        setSeed(static_cast<int>(rolled % 999999ULL) + 1);
        setTarget(kStrainA, static_cast<float>((rolled >> 20U) % 9ULL));
        setTarget(kBlend, static_cast<float>((rolled >> 32U) % 101ULL) / 100.0f);
        setTarget(kBlendMode, 0.0f);
    }

    // ---- Blend --------------------------------------------------------------
    smokin::harmony::Blend effectiveBlend() const {
        if (raw(kBlendMode) >= 0.5f) {
            smokin::harmony::Blend blend;
            for (int i = 0; i < kStrainCount; ++i) {
                blend.weights[static_cast<std::size_t>(i)] = std::max(
                    0.0, static_cast<double>(raw(kWeightTrap + i)));
            }
            return blend;
        }
        return smokin::harmony::mix(
            static_cast<smokin::harmony::Strain>(choice(kStrainA, kStrainCount)),
            static_cast<smokin::harmony::Strain>(choice(kStrainB, kStrainCount)),
            std::clamp(static_cast<double>(raw(kBlend)), 0.0, 1.0));
    }

    void syncWeightsFromPair() {
        const smokin::harmony::Blend blend = smokin::harmony::mix(
            static_cast<smokin::harmony::Strain>(choice(kStrainA, kStrainCount)),
            static_cast<smokin::harmony::Strain>(choice(kStrainB, kStrainCount)),
            std::clamp(static_cast<double>(raw(kBlend)), 0.0, 1.0));
        const auto normalised = blend.normalized();
        for (int i = 0; i < kStrainCount; ++i) {
            setTarget(kWeightTrap + i, static_cast<float>(normalised[static_cast<std::size_t>(i)]));
        }
        setTarget(kBlendMode, 1.0f);
    }

    void soloStrain(std::string_view id) {
        int solo = -1;
        for (int i = 0; i < kStrainCount; ++i) {
            if (id == smokin::harmony::strainId(static_cast<smokin::harmony::Strain>(i))) {
                solo = i;
            }
        }
        if (solo < 0) return;
        for (int i = 0; i < kStrainCount; ++i) {
            setTarget(kWeightTrap + i, i == solo ? 1.0f : 0.0f);
        }
        setTarget(kBlendMode, 1.0f);
    }

    // ---- Generation (message thread) ---------------------------------------
    void regenerate() {
        const std::lock_guard<std::mutex> lock(mutex_);
        regenerateLocked();
    }

    void regenerateLocked() {
        using namespace smokin;

        const int bars = kBarChoices[static_cast<std::size_t>(choice(kBars, 3))];

        harmony::GenerateOptions options;
        options.key = music::Key{
            static_cast<music::PitchClass>(choice(kRoot, music::pitch_class_count)),
            staticMode(choice(kMode, 4))};
        options.bars = bars;
        options.seed = static_cast<std::uint64_t>(seedValue());
        options.blend = effectiveBlend();
        const double complexity = static_cast<double>(raw(kComplexity));
        options.extensionScale = 0.4 + 1.2 * complexity;
        options.upperStackScale = 0.5 + complexity;
        options.swingFloor = static_cast<double>(raw(kSwing));

        const auto generated = harmony::generateProgression(options);
        const auto& profile = generated.profile;

        // Reharmonization pass: its own controls, applied to the generated
        // progression before it is arranged.
        harmony::ReharmOptions reharmOptions;
        reharmOptions.enabled = raw(kReharmEnabled) > 0.5f;
        reharmOptions.flavor = static_cast<harmony::ReharmFlavor>(
            choice(kReharmFlavor, harmony::reharmFlavorCount));
        reharmOptions.intensity =
            clampInt(static_cast<int>(std::lround(raw(kReharmIntensity))), 0, 100);
        reharmOptions.seed = options.seed;
        reharmOptions.substitutions = raw(kReharmSubstitutions) > 0.5f;
        reharmOptions.modalInterchange = raw(kReharmModal) > 0.5f;
        reharmOptions.extensions = raw(kReharmExtensions) > 0.5f;
        reharmOptions.passingChords = raw(kReharmPassing) > 0.5f;
        reharmOptions.inversions = raw(kReharmInversions) > 0.5f;
        const auto reharmonized = harmony::reharmonize(generated.progression, reharmOptions);

        // Agent team: critic / melodic shaper / creativity / cohesion, each
        // with its own shift.
        const auto shiftOf = [this](int param) {
            return clampInt(static_cast<int>(std::lround(raw(param))), 0, 100);
        };
        harmony::TeamSettings team;
        team.seed = options.seed ^ 0x5A5A5A5AULL;
        team.agents[0] = {raw(kAgentCriticOn) > 0.5f, shiftOf(kAgentCriticShift)};
        team.agents[1] = {raw(kAgentMelodyOn) > 0.5f, shiftOf(kAgentMelodyShift)};
        team.agents[2] = {raw(kAgentCreativityOn) > 0.5f, shiftOf(kAgentCreativityShift)};
        team.agents[3] = {raw(kAgentCohesionOn) > 0.5f, shiftOf(kAgentCohesionShift)};
        const auto revised = harmony::runAgentTeam(reharmonized.progression, team);

        // Song mode: expand the take into intro/verse/pre/chorus/bridge/outro
        // and loop the whole song as one section.
        auto finalProgression = revised.progression;
        if (raw(kSongEnabled) > 0.5f) {
            harmony::SongOptions songOptions;
            songOptions.key = options.key;
            songOptions.blend = options.blend;
            songOptions.seed = options.seed;
            songOptions.barsPerSection =
                kBarChoices[static_cast<std::size_t>(choice(kSongBars, 3))];
            songOptions.team = team;
            const auto built = harmony::buildSong(songOptions);
            std::vector<music::ChordEvent> events;
            for (const auto& part : built.parts) {
                events.insert(events.end(), part.progression.events().begin(),
                              part.progression.events().end());
            }
            finalProgression = music::Progression{options.key, std::move(events)};
        }
        const auto& progression = finalProgression;

        arrange::ArrangeOptions arrangeOptions;
        arrangeOptions.seed = options.seed;
        arrangeOptions.drums = false; // chords, bass and accents only
        arrangeOptions.voicing = profile.voicing;

        // Per-instrument play styles: choice 0 is Auto (seeded), the rest index
        // the part's block in the player catalogue.
        const auto styleFor = [this](int param, music::InstrumentPart part) {
            return choice(param, music::styleCountForPart(part) + 1) - 1;
        };
        arrangeOptions.playerStyles[static_cast<std::size_t>(music::InstrumentPart::keys)] =
            styleFor(kStyleKeys, music::InstrumentPart::keys);
        arrangeOptions.playerStyles[static_cast<std::size_t>(music::InstrumentPart::bass)] =
            styleFor(kStyleBass, music::InstrumentPart::bass);
        arrangeOptions.playerStyles[static_cast<std::size_t>(music::InstrumentPart::guitar)] =
            styleFor(kStyleGuitar, music::InstrumentPart::guitar);
        arrangeOptions.playerStyles[static_cast<std::size_t>(music::InstrumentPart::strings)] =
            styleFor(kStyleStrings, music::InstrumentPart::strings);
        arrangeOptions.playerStyles[static_cast<std::size_t>(music::InstrumentPart::lead)] =
            styleFor(kStyleLead, music::InstrumentPart::lead);
        arrangeOptions.playerStyles[static_cast<std::size_t>(music::InstrumentPart::pad)] =
            styleFor(kStylePad, music::InstrumentPart::pad);
        arrangeOptions.playerStyles[static_cast<std::size_t>(music::InstrumentPart::vocals)] =
            styleFor(kStyleVocals, music::InstrumentPart::vocals);
        arrangeOptions.registerLow = clampInt(static_cast<int>(std::lround(raw(kRegisterLow))), 0, 127);
        arrangeOptions.registerHigh = clampInt(static_cast<int>(std::lround(raw(kRegisterHigh))), 0, 127);
        if (arrangeOptions.registerHigh <= arrangeOptions.registerLow) {
            arrangeOptions.registerHigh = std::min(127, arrangeOptions.registerLow + 12);
        }
        arrangeOptions.maxSpan = clampInt(static_cast<int>(std::lround(raw(kRegisterSpan))), 1, 60);
        const int drumBank = choice(kDrumBank, kStrainCount + 1);
        arrangeOptions.drumStrain = drumBank > 0 ? drumBank - 1 : -1;

        const int bassChoice = choice(kBassBehavior, 9);
        const auto bassStyle = bassChoice > 0
                                   ? static_cast<harmony::BassStyle>(bassChoice - 1)
                                   : profile.bass;
        const int accentChoice = choice(kAccentBehavior, 5);
        const auto accentStyle = accentChoice > 0
                                     ? static_cast<harmony::AccentStyle>(accentChoice - 1)
                                     : profile.accent;
        const auto song = arrange::arrangeSection(progression, profile.groove,
                                                  bassStyle, accentStyle, profile.dominant,
                                                  arrangeOptions);

        DisplayState display;
        display.revision = display_.revision + 1;
        display.label = options.blend.label();
        display.weights = options.blend.normalized();
        for (const auto& event : progression.events()) {
            display.chordSymbols.push_back(event.chord.symbol());
            display.romanNumerals.push_back(music::roman_numeral(event.chord, options.key));
        }

        // Chord voicings mirror the Progression track's voicing pass.
        std::optional<music::Voicing> previous;
        for (const auto& event : progression.events()) {
            std::vector<int> pitches;
            if (const auto voiced = music::voice_chord(event.chord, arrangeOptions.registerLow,
                                                      arrangeOptions.registerHigh,
                                                      previous ? &*previous : nullptr,
                                                      arrangeOptions.maxSpan)) {
                previous = voiced;
                for (const auto& note : voiced->notes()) {
                    pitches.push_back(note.midi());
                }
            }
            display.chordVoicings.push_back(std::move(pitches));
        }

        // Track mute/solo filters what the plugin outputs.
        const std::array<bool, kTrackCount> muted{raw(kTrackProgressionMute) > 0.5f,
                                                  raw(kTrackBassMute) > 0.5f,
                                                  raw(kTrackAccentsMute) > 0.5f,
                                                  raw(kTrackRhythmMute) > 0.5f,
                                                  raw(kTrackVocalsMute) > 0.5f};
        const std::array<bool, kTrackCount> soloed{raw(kTrackProgressionSolo) > 0.5f,
                                                   raw(kTrackBassSolo) > 0.5f,
                                                   raw(kTrackAccentsSolo) > 0.5f,
                                                   raw(kTrackRhythmSolo) > 0.5f,
                                                   raw(kTrackVocalsSolo) > 0.5f};
        const bool anySolo =
            soloed[0] || soloed[1] || soloed[2] || soloed[3] || soloed[4];

        Snapshot& slot = slots_[static_cast<std::size_t>(writeSlot_)];
        slot.bars = progression.bars();
        slot.count = 0;
        for (std::size_t track = 0; track < song.tracks.size() && track < muted.size(); ++track) {
            const bool audible = anySolo ? soloed[track] : !muted[track];
            int count = 0;
            for (const auto& note : song.tracks[track].notes) {
                if (!audible) continue;
                if (slot.count < kMaxSnapshotNotes) {
                    slot.notes[static_cast<std::size_t>(slot.count)] =
                        NoteEvent{note.startBeats, note.lengthBeats, note.pitch, note.velocity,
                                  note.channel};
                    ++slot.count;
                }
                ++count;
            }
            display.trackCounts.push_back(TrackCount{song.tracks[track].name, count});
        }
        while (display.trackCounts.size() < static_cast<std::size_t>(kTrackCount)) {
            display.trackCounts.push_back(TrackCount{"", 0});
        }

        // Sort by start time (the original sorts the flattened note list).
        std::sort(slot.notes.begin(), slot.notes.begin() + slot.count,
                  [](const NoteEvent& a, const NoteEvent& b) {
                      return a.startBeats < b.startBeats;
                  });

        activeSlot_.store(writeSlot_, std::memory_order_release);
        writeSlot_ = (writeSlot_ + 1) % 3;
        display_ = std::move(display);

        // A seed is a full preset: keep the one-shot layer in step with the
        // pickers (the file is decoded only when the resolved pick changes).
        if (prepared_) refreshRomplerOneShot();
    }

    static smokin::music::Mode staticMode(int index) noexcept {
        // The APVTS offers four modes in this order.
        switch (index) {
        case 1: return smokin::music::Mode::naturalMinor;
        case 2: return smokin::music::Mode::dorian;
        case 3: return smokin::music::Mode::mixolydian;
        default: return smokin::music::Mode::major;
        }
    }

    static const char* modeId(int index) noexcept {
        switch (index) {
        case 1: return "naturalMinor";
        case 2: return "dorian";
        case 3: return "mixolydian";
        default: return "major";
        }
    }

    // ---- Player ledger (message thread) ------------------------------------
    LedgerEntry entryFromCurrentLocked() const {
        LedgerEntry entry;
        entry.seed = static_cast<std::uint64_t>(seedValue());
        entry.bars = kBarChoices[static_cast<std::size_t>(choice(kBars, 3))];
        entry.root = choice(kRoot, 12);
        entry.mode = choice(kMode, 4);
        entry.strainA = choice(kStrainA, kStrainCount);
        entry.strainB = choice(kStrainB, kStrainCount);
        entry.blend = raw(kBlend);
        entry.createdAt = static_cast<std::int64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count());
        char id[64];
        std::snprintf(id, sizeof(id), "take-%lld-%d", static_cast<long long>(entry.createdAt),
                      static_cast<int>(entry.seed));
        entry.id = id;
        entry.chords = display_.chordSymbols;
        entry.romans = display_.romanNumerals;
        return entry;
    }

    void trimLedgerLocked() {
        while (ledger_.size() > static_cast<std::size_t>(kMaxLedgerEntries)) {
            auto victim = std::find_if(ledger_.rbegin(), ledger_.rend(),
                                       [](const LedgerEntry& entry) { return !entry.favorite; });
            if (victim == ledger_.rend()) {
                ledger_.pop_back();
            } else {
                ledger_.erase(std::next(victim).base());
            }
        }
    }

    void advancePlayerTake() {
        const std::lock_guard<std::mutex> lock(mutex_);
        setSeed(bumpSeed());
        regenerateLocked();

        LedgerEntry entry = entryFromCurrentLocked();
        currentEntryId_ = entry.id;
        ledger_.insert(ledger_.begin(), std::move(entry));
        trimLedgerLocked();
    }

    void likeCurrentTake() {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (currentEntryId_.empty()) {
            LedgerEntry entry = entryFromCurrentLocked();
            entry.favorite = true;
            currentEntryId_ = entry.id;
            ledger_.insert(ledger_.begin(), std::move(entry));
            trimLedgerLocked();
            return;
        }
        for (LedgerEntry& entry : ledger_) {
            if (entry.id == currentEntryId_) {
                entry.favorite = true;
            }
        }
    }

    void clearUnkeptTakes() {
        const std::lock_guard<std::mutex> lock(mutex_);
        ledger_.erase(std::remove_if(ledger_.begin(), ledger_.end(),
                                    [](const LedgerEntry& entry) { return !entry.favorite; }),
                      ledger_.end());
    }

    void resetLedger() {
        const std::lock_guard<std::mutex> lock(mutex_);
        ledger_.clear();
        currentEntryId_.clear();
    }

    void loadTake(const std::string& id) {
        const std::lock_guard<std::mutex> lock(mutex_);
        for (const LedgerEntry& entry : ledger_) {
            if (entry.id != id) continue;
            setTarget(kRoot, static_cast<float>(entry.root));
            setTarget(kMode, static_cast<float>(entry.mode));
            setTarget(kStrainA, static_cast<float>(entry.strainA));
            setTarget(kStrainB, static_cast<float>(entry.strainB));
            setTarget(kBlend, entry.blend);
            setSeed(static_cast<int>(entry.seed));
            int barIndex = 1;
            for (int i = 0; i < static_cast<int>(kBarChoices.size()); ++i) {
                if (kBarChoices[static_cast<std::size_t>(i)] == entry.bars) barIndex = i;
            }
            setTarget(kBars, static_cast<float>(barIndex));
            setTarget(kBlendMode, 0.0f);
            currentEntryId_ = entry.id;
            regenerateLocked();
            break;
        }
    }

    // ---- Player worker: the original Timer that advances takes ------------
    void startPlayerWorker() {
        if (worker_.joinable()) return;
        workerRunning_.store(true, std::memory_order_release);
        worker_ = std::thread([this] {
            while (workerRunning_.load(std::memory_order_acquire)) {
                {
                    std::unique_lock<std::mutex> lock(workerMutex_);
                    workerCv_.wait_for(lock, std::chrono::milliseconds(50), [this] {
                        return !workerRunning_.load(std::memory_order_acquire) ||
                               pendingRegenerate_.load(std::memory_order_relaxed) ||
                               pendingRompler_.load(std::memory_order_relaxed) ||
                               pendingLoops_.load(std::memory_order_relaxed) > 0;
                    });
                }
                if (!workerRunning_.load(std::memory_order_acquire)) break;
                if (pendingRegenerate_.exchange(false, std::memory_order_relaxed)) {
                    try {
                        regenerate();
                    } catch (...) {
                    }
                }
                if (pendingRompler_.exchange(false, std::memory_order_relaxed)) {
                    const std::lock_guard<std::mutex> lock(mutex_);
                    refreshRomplerOneShot();
                }
                if (pendingLoops_.exchange(0, std::memory_order_relaxed) > 0 &&
                    raw(kPlayerEnabled) > 0.5f) {
                    advancePlayerTake();
                }
            }
        });
    }

    void stopPlayerWorker() {
        if (!worker_.joinable()) return;
        workerRunning_.store(false, std::memory_order_release);
        workerCv_.notify_all();
        worker_.join();
    }

    // ---- Audition synths: one Perry engine per mixer track -----------------
    // Each generator track (MIDI channels 1..5) renders its own voice pool so
    // its insert chain and fader act on that part alone. Background vocals
    // (track 5) sing through the humanized formant engine while it is enabled;
    // otherwise they fall back to that track's Perry patch.
    void startVoice(int track, int note, float velocity) noexcept {
        if (track < 0 || track >= kTrackCount) return;
        if (track == vocalTrackChannel - 1 && voxEnabled_) {
            vox_.noteOn(note, std::clamp(velocity, 0.0f, 1.0f));
        } else {
            synths_[static_cast<std::size_t>(track)].noteOn(note, std::clamp(velocity, 0.0f, 1.0f));
        }
    }

    void stopVoice(int track, int note) noexcept {
        if (track < 0 || track >= kTrackCount) return;
        if (track == vocalTrackChannel - 1 && voxEnabled_) {
            vox_.noteOff(note);
        } else {
            synths_[static_cast<std::size_t>(track)].noteOff(note);
        }
    }

    void allNotesOff() noexcept {
        for (perry::PerryDSP& synth : synths_) synth.reset();
        vox_.reset();
    }

    void clearVoices() noexcept {
        for (perry::PerryDSP& synth : synths_) synth.reset();
        vox_.reset();
    }

    /// Renders one track's synth voices into its scratch stereo buffers. The
    /// vocal track adds the formant mix on top of its Perry bed.
    void renderTrackVoices(int track, int startSample, int numSamples) noexcept {
        if (track < 0 || track >= kTrackCount || numSamples <= 0) return;
        const std::size_t index = static_cast<std::size_t>(track);
        std::array<float*, 2> pointers{trackL_[index].data() + startSample,
                                       trackR_[index].data() + startSample};
        synths_[index].render(pointers.data(), 2, numSamples);
        if (track == vocalTrackChannel - 1) {
            vox_.renderAdditive(pointers.data(), 2, numSamples);
        }
    }

    /// Pushes the vox host parameters into the formant engine. Audio thread
    /// safe; an engine on/off flip flushes both engines so no voice hangs.
    void applyVoxControls() noexcept {
        const bool on = raw(kVoxOn) > 0.5f;
        if (on != voxEnabled_) {
            voxEnabled_ = on;
            if (prepared_) {
                // Only the vocal track changes engine; the other strips keep
                // their voices.
                synths_[static_cast<std::size_t>(vocalTrackChannel - 1)].reset();
                vox_.reset();
            }
        }
        opk::vox::VoxControls controls;
        controls.on = on;
        controls.vowel = clampInt(static_cast<int>(std::lround(raw(kVoxVowel))), 0, 5);
        controls.formantSemis = std::clamp(raw(kVoxFormant), -12.0f, 12.0f);
        controls.choir = clampInt(static_cast<int>(std::lround(raw(kVoxChoir))), 1, 4);
        controls.breath = std::clamp(raw(kVoxBreath) / 100.0f, 0.0f, 1.0f);
        controls.vibrato = std::clamp(raw(kVoxVibrato) / 100.0f, 0.0f, 1.0f);
        controls.humanize = std::clamp(raw(kVoxHumanize) / 100.0f, 0.0f, 1.0f);
        controls.level = std::clamp(raw(kVoxLevel) / 100.0f, 0.0f, 1.0f);
        vox_.setControls(controls);
    }

    /// Resolves the selected factory patch to a 0-based table index.
    /// Parameter 0 is Automatic: the seed picks a Keys patch, so a seed stays
    /// a full preset (progression + synth patch + sample). 1..N are explicit.
    int resolvedSynthPreset() const noexcept {
        using namespace synth_presets;
        const int pick = clampInt(static_cast<int>(std::lround(raw(kSynthPreset))), 0, kPresetCount);
        if (pick >= 1) return pick - 1;
        if constexpr (kAutoPresetCount <= 0) return 0;
        return kAutoPresetFirst + (seedValue() % kAutoPresetCount);
    }

    /// Writes one factory patch (or the engine defaults) into every track's
    /// Perry engine. Audio thread safe (and used from prepare with audio
    /// suspended). Only the Progression engine carries the Rompler one-shot
    /// layer, so the sample does not multiply once per track.
    void applySynthPatch(int presetIndex, float romplerLevel) noexcept {
        for (int t = 0; t < kTrackCount; ++t) {
            perry::PerryDSP& synth = synths_[static_cast<std::size_t>(t)];
            for (int i = 0; i < perry::pNumParams; ++i) {
                synth.p[static_cast<std::size_t>(i)] = perry::kParamMeta[i].def;
            }
            // Each strip plays one part only, but chords and overlapping
            // releases still need the whole voice pool; host performance
            // controllers are not part of a factory patch.
            synth.p[perry::pPolyphony] = static_cast<float>(perry::PerryDSP::kMaxVoices);
            synth.p[perry::pPitchBend] = 0.0f;
            synth.p[perry::pModWheel] = 0.0f;
            if (presetIndex >= 0 && presetIndex < synth_presets::kPresetCount) {
                for (const synth_presets::ParamValue& entry :
                     synth_presets::kPresets[presetIndex].params) {
                    if (entry.param < perry::pNumParams) {
                        synth.p[entry.param] = entry.value;
                    }
                }
            }
            // The Rompler layer stays authoritative over the one-shot gain.
            synth.p[perry::pOsLevel] = t == 0 ? romplerLevel : 0.0f;
        }
    }

    /// Applies the synth patch and the Rompler one-shot level when either
    /// changed (preset pick, seed in automatic mode, Rompler on/level).
    void applySynthPatchIfNeeded() noexcept {
        const int preset = resolvedSynthPreset();
        const float romplerLevel =
            raw(kRomplerOn) > 0.5f ? std::clamp(raw(kRomplerLevel), 0.0f, 100.0f) : 0.0f;
        if (preset == appliedSynthPreset_ && romplerLevel == appliedRomplerLevel_) return;
        appliedSynthPreset_ = preset;
        appliedRomplerLevel_ = romplerLevel;
        applySynthPatch(preset, romplerLevel);
    }

    /// Loads the Rompler one-shot the pickers resolve to as the Progression
    /// engine's sample layer. Message thread only; the file is decoded only
    /// when the resolved pick changes, so a seed stays a full preset
    /// (progression + synth patch + sample) in automatic mode.
    void refreshRomplerOneShot() {
        if (!romplerScanned_) {
            romplerBank_.scan(romplerBankPath_);
            romplerScanned_ = true;
        }
        const int category = choice(kRomplerCategory, romplerBank_.categoryCount() + 1);
        const int pick = clampInt(static_cast<int>(std::lround(raw(kRomplerPick))), 0,
                                  static_cast<int>(params_.info(kRomplerPick).max));
        const std::string path = raw(kRomplerOn) > 0.5f
                                     ? romplerBank_.resolve(category, pick, seedValue())
                                     : std::string{};
        if (path != loadedRomplerPath_) {
            if (path.empty()) {
                synths_[0].clearOneShotSample();
                loadedRomplerPath_.clear();
            } else {
                std::vector<float> data;
                double rate = 0.0;
                std::string error;
                if (perry::loadWavMono(path, data, rate, error) && !data.empty() &&
                    rate > 0.0) {
                    synths_[0].setOneShotSample(data, rate);
                    loadedRomplerPath_ = path;
                }
            }
        }
    }

    // ---- Mixer: scratch buffers, per-track chains, master chain -------------
    void prepareMixer(int maxBlockSize) {
        mixerBlockCapacity_ = std::max(4096, maxBlockSize);
        for (int t = 0; t < kTrackCount; ++t) {
            trackL_[static_cast<std::size_t>(t)].assign(
                static_cast<std::size_t>(mixerBlockCapacity_), 0.0f);
            trackR_[static_cast<std::size_t>(t)].assign(
                static_cast<std::size_t>(mixerBlockCapacity_), 0.0f);
        }
        mixL_.assign(static_cast<std::size_t>(mixerBlockCapacity_), 0.0f);
        mixR_.assign(static_cast<std::size_t>(mixerBlockCapacity_), 0.0f);
        for (mixer::FxChain& chain : trackChains_) chain.prepare(sampleRate_);
        masterChain_.prepare(sampleRate_);
        mixerSmoothInit_ = false;
    }

    /// Clears every insert's delay/reverb state and re-primes the smoothers.
    /// Runs on the audio thread (or before audio starts); never allocates.
    void resetMixerDsp() noexcept {
        for (mixer::FxChain& chain : trackChains_) chain.reset();
        masterChain_.reset();
        for (int t = 0; t < kTrackCount; ++t) {
            mixerGainSm_[static_cast<std::size_t>(t)] = -1.0f;
            panLSm_[static_cast<std::size_t>(t)] = -1.0f;
            panRSm_[static_cast<std::size_t>(t)] = -1.0f;
        }
        masterGainSm_ = -1.0f;
        for (float& peak : trackMeterPeak_) peak = 0.0f;
    }

    /// Target linear gain for a fader parameter (dB -> linear).
    float mixerTargetGain(int channel) const noexcept {
        return mixer::dbToGain(raw(mixGainParam(channel)));
    }

    float mixerTargetPan(int channel) const noexcept {
        const int param = mixPanParam(channel);
        return param >= 0 ? std::clamp(raw(param), -1.0f, 1.0f) : 0.0f;
    }

    /// Runs every strip's inserts and fader, sums into the master bus and runs
    /// the master inserts, writing the result to the host buffer.
    void mixdown(const AudioBlock& audio, int numSamples) noexcept {
        if (numSamples <= 0) return;
        const int n = std::min(numSamples, mixerBlockCapacity_);
        std::fill_n(mixL_.data(), static_cast<std::size_t>(n), 0.0f);
        std::fill_n(mixR_.data(), static_cast<std::size_t>(n), 0.0f);

        // Smoothing coefficient: ~5 ms time constant at the current rate.
        const float smooth = 1.0f - std::exp(-1.0f /
                                             (0.005f * static_cast<float>(sampleRate_)));
        for (int t = 0; t < kTrackCount; ++t) {
            float* left = trackL_[static_cast<std::size_t>(t)].data();
            float* right = trackR_[static_cast<std::size_t>(t)].data();
            trackChains_[static_cast<std::size_t>(t)].process(
                mixerState_.channel(t).slots, left, right, n);

            const float targetGain = mixerTargetGain(t);
            const float angle = (mixerTargetPan(t) * 0.5f + 0.5f) * 1.5707963f;
            const float targetPanL = std::cos(angle) * 1.41421356f;
            const float targetPanR = std::sin(angle) * 1.41421356f;
            float& gain = mixerGainSm_[static_cast<std::size_t>(t)];
            float& panL = panLSm_[static_cast<std::size_t>(t)];
            float& panR = panRSm_[static_cast<std::size_t>(t)];
            if (gain < 0.0f || !mixerSmoothInit_) gain = targetGain;
            if (panL < 0.0f || panR < 0.0f) {
                panL = targetPanL;
                panR = targetPanR;
            }

            float peak = 0.0f;
            for (int i = 0; i < n; ++i) {
                gain += (targetGain - gain) * smooth;
                // Gain, constant-power pan coefficients both smoothed per
                // sample so automation and fader rides never zipper.
                panL += (targetPanL - panL) * smooth;
                panR += (targetPanR - panR) * smooth;
                const float dl = left[i] * gain * panL;
                const float dr = right[i] * gain * panR;
                mixL_[static_cast<std::size_t>(i)] += dl;
                mixR_[static_cast<std::size_t>(i)] += dr;
                peak = std::max(peak, std::max(std::fabs(dl), std::fabs(dr)));
            }
            trackMeterPeak_[static_cast<std::size_t>(t)] = peak;
        }
        mixerSmoothInit_ = true;

        masterChain_.process(mixerState_.channel(mixer::kMasterChannel).slots, mixL_.data(),
                             mixR_.data(), n);
        const float targetMaster = mixerTargetGain(mixer::kMasterChannel);
        if (masterGainSm_ < 0.0f) masterGainSm_ = targetMaster;
        const float masterSmooth =
            1.0f - std::exp(-1.0f / (0.005f * static_cast<float>(sampleRate_)));
        for (int i = 0; i < n; ++i) {
            masterGainSm_ += (targetMaster - masterGainSm_) * masterSmooth;
            mixL_[static_cast<std::size_t>(i)] *= masterGainSm_;
            mixR_[static_cast<std::size_t>(i)] *= masterGainSm_;
            if (!std::isfinite(mixL_[static_cast<std::size_t>(i)])) {
                mixL_[static_cast<std::size_t>(i)] = 0.0f;
            }
            if (!std::isfinite(mixR_[static_cast<std::size_t>(i)])) {
                mixR_[static_cast<std::size_t>(i)] = 0.0f;
            }
        }

        if (audio.channels == nullptr) return;
        const int channels = std::min(audio.numChannels, 2);
        if (channels == 1) {
            // Mono host layout: fold both pan sides down so hard-panned
            // tracks are not lost.
            float* out = audio.channels[0];
            if (out != nullptr) {
                for (int i = 0; i < n; ++i) {
                    out[i] = (mixL_[static_cast<std::size_t>(i)] +
                              mixR_[static_cast<std::size_t>(i)]) * 0.70710678f;
                }
            }
            return;
        }
        for (int channel = 0; channel < channels; ++channel) {
            float* out = audio.channels[channel];
            if (out == nullptr) continue;
            const float* source = channel == 0 ? mixL_.data() : mixR_.data();
            for (int i = 0; i < n; ++i) out[i] = source[i];
        }
    }

    /// Renders the synths with no scheduled loop notes (transport stopped,
    /// audition off, or no take): host/UI played notes still sound through
    /// the mixer strips.
    void renderStandaloneVoices(const AudioBlock& audio, int numSamples) noexcept {
        if (!audio.valid() || numSamples <= 0) return;
        const int n = std::min(numSamples, mixerBlockCapacity_);
        for (int t = 0; t < kTrackCount; ++t) {
            std::fill_n(trackL_[static_cast<std::size_t>(t)].data(), static_cast<std::size_t>(n),
                        0.0f);
            std::fill_n(trackR_[static_cast<std::size_t>(t)].data(), static_cast<std::size_t>(n),
                        0.0f);
        }
        for (float& peak : trackMeterPeak_) peak = 0.0f;
        for (int t = 0; t < kTrackCount; ++t) renderTrackVoices(t, 0, n);
        mixdown(audio, n);
    }

    // ---- Window scheduling (port of SmokinAudioProcessor::scheduleWindow) --
    struct ScheduledNote {
        int sample = 0;
        int pitch = 60;
        int velocity = 100;
        bool on = false;
    };

    void scheduleWindow(const Snapshot& snapshot, double blockStart, double blockEnd,
                        int numSamples, const AudioBlock& audio) noexcept {
        const double loopLength = std::max(1.0, static_cast<double>(snapshot.bars) * 4.0);
        const double beatsPerBlock = blockEnd - blockStart;
        if (beatsPerBlock <= 0.0) {
            renderStandaloneVoices(audio, numSamples);
            return;
        }
        const int n = std::min(numSamples, mixerBlockCapacity_);

        // Every event repeats every loopLength beats; iteration k >= 0 only.
        const auto forEachOccurrence = [&](double phase, auto&& fn) {
            const auto first = static_cast<long long>(std::ceil((blockStart - phase) / loopLength));
            for (long long k = std::max(0LL, first);; ++k) {
                const double beat = phase + static_cast<double>(k) * loopLength;
                if (beat >= blockEnd) break;
                if (beat >= blockStart) fn(beat);
            }
        };

        std::array<ScheduledNote, kMaxScheduledNotes> scheduled{};
        for (int t = 0; t < kTrackCount; ++t) {
            float* left = trackL_[static_cast<std::size_t>(t)].data();
            float* right = trackR_[static_cast<std::size_t>(t)].data();
            std::fill_n(left, static_cast<std::size_t>(n), 0.0f);
            std::fill_n(right, static_cast<std::size_t>(n), 0.0f);
            trackMeterPeak_[static_cast<std::size_t>(t)] = 0.0f;

            int scheduledCount = 0;
            const int channel = t + 1; // MIDI channel of this mixer track
            const auto emit = [&](double beat, int pitch, int velocity, bool on) {
                if (beat < blockStart || beat >= blockEnd) return;
                if (scheduledCount >= kMaxScheduledNotes) return;
                const double relative = (beat - blockStart) / beatsPerBlock;
                const int sample = clampInt(static_cast<int>(std::floor(relative * n)), 0, n - 1);
                scheduled[static_cast<std::size_t>(scheduledCount++)] =
                    ScheduledNote{sample, pitch, clampInt(velocity, 1, 127), on};
            };
            // Offs first so a re-trigger at the same sample is not killed by
            // the old off (the original's ordering).
            for (int i = 0; i < snapshot.count; ++i) {
                const NoteEvent& note = snapshot.notes[static_cast<std::size_t>(i)];
                if (note.channel != channel) continue;
                forEachOccurrence(note.startBeats + note.lengthBeats,
                                  [&](double beat) { emit(beat, note.pitch, note.velocity, false); });
            }
            for (int i = 0; i < snapshot.count; ++i) {
                const NoteEvent& note = snapshot.notes[static_cast<std::size_t>(i)];
                if (note.channel != channel) continue;
                forEachOccurrence(note.startBeats,
                                  [&](double beat) { emit(beat, note.pitch, note.velocity, true); });
            }
            // Stable insertion sort by sample offset keeps offs before ons.
            for (int i = 1; i < scheduledCount; ++i) {
                const ScheduledNote value = scheduled[static_cast<std::size_t>(i)];
                int j = i - 1;
                while (j >= 0 && scheduled[static_cast<std::size_t>(j)].sample > value.sample) {
                    scheduled[static_cast<std::size_t>(j + 1)] =
                        scheduled[static_cast<std::size_t>(j)];
                    --j;
                }
                scheduled[static_cast<std::size_t>(j + 1)] = value;
            }
            int position = 0;
            for (int i = 0; i < scheduledCount; ++i) {
                const ScheduledNote& note = scheduled[static_cast<std::size_t>(i)];
                const int at = clampInt(note.sample, position, n);
                if (at > position) {
                    renderTrackVoices(t, position, at - position);
                    position = at;
                }
                if (note.on) {
                    startVoice(t, note.pitch, static_cast<float>(note.velocity) / 127.0f);
                } else {
                    stopVoice(t, note.pitch);
                }
            }
            if (position < n) renderTrackVoices(t, position, n - position);
        }

        // Each track went through its inserts and fader inside mixdown().
        mixdown(audio, n);
    }

    void publishMetersAndScope(const AudioBlock& audio, int numSamples) noexcept {
        // Per-track post-fader peaks (dBFS), for the mixer strip meters.
        for (int t = 0; t < kTrackCount; ++t) {
            const float peak = trackMeterPeak_[static_cast<std::size_t>(t)];
            if (trackMeters_[static_cast<std::size_t>(t)] != kInvalidMeter) {
                meters_.setValue(trackMeters_[static_cast<std::size_t>(t)],
                                 20.0f * std::log10(std::max(peak, 1.0e-6f)));
            }
        }
        float peakL = 0.0f;
        float peakR = 0.0f;
        for (int channel = 0; channel < audio.numChannels; ++channel) {
            const float* data = audio.channels[channel];
            if (data == nullptr) continue;
            float peak = 0.0f;
            for (int i = 0; i < numSamples; ++i) {
                peak = std::max(peak, std::fabs(data[i]));
            }
            if (channel == 0) peakL = peak;
            if (channel == 1) peakR = peak;
        }
        if (audio.numChannels == 1) peakR = peakL;
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1e-6f)));

        if (audio.numChannels >= 2 && audio.channels[0] && audio.channels[1]) {
            for (int i = 0; i < numSamples; ++i) {
                scope_.write(audio.channels[0][i], audio.channels[1][i]);
            }
        } else if (audio.channels[0]) {
            for (int i = 0; i < numSamples; ++i) scope_.write(audio.channels[0][i],
                                                             audio.channels[0][i]);
        }
    }

    // ---- MIDI export --------------------------------------------------------
    static std::string homeDirectory() {
#if defined(_WIN32)
        char* buffer = nullptr;
        std::size_t size = 0;
        if (_dupenv_s(&buffer, &size, "USERPROFILE") == 0 && buffer != nullptr) {
            std::string result(buffer);
            std::free(buffer);
            return result;
        }
        return {};
#else
        const char* home = std::getenv("HOME");
        return home != nullptr ? std::string(home) : std::string{};
#endif
    }

    void exportMidi(std::string_view path) {
        std::vector<smokin::midi::Track> tracks;
        int seed = 1;
        float tempo = 120.0f;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            seed = seedValue();
            tempo = raw(kTempo);
            const int slot = activeSlot_.load(std::memory_order_acquire);
            const Snapshot& snapshot = slots_[static_cast<std::size_t>(slot)];
            static const std::array<const char*, kTrackCount> names{"Progression", "Bass",
                                                                    "Accents", "Rhythm",
                                                                    "Vocals"};
            static const std::array<int, kTrackCount> channels{1, 2, 3, 4, 5};
            for (int t = 0; t < kTrackCount; ++t) {
                smokin::midi::Track track{names[static_cast<std::size_t>(t)]};
                for (int i = 0; i < snapshot.count; ++i) {
                    const NoteEvent& note = snapshot.notes[static_cast<std::size_t>(i)];
                    if (note.channel != channels[static_cast<std::size_t>(t)]) continue;
                    track.notes.push_back({note.channel, note.pitch, note.startBeats,
                                           note.lengthBeats, note.velocity});
                }
                if (!track.notes.empty()) tracks.push_back(std::move(track));
            }
        }

        smokin::midi::Song song;
        song.bpm = clampInt(static_cast<int>(std::lround(tempo)), 20, 300);
        song.tracks = std::move(tracks);

        std::string target(path);
        if (target.empty()) {
            target = homeDirectory() + "\\Music\\Overlay Melody\\smokin-seed" +
                     std::to_string(seed) + ".mid";
        } else if (target.size() < 4 || target.substr(target.size() - 4) != ".mid") {
            target += ".mid";
        }
        const std::filesystem::path file(target);
        if (file.has_parent_path()) {
            std::error_code error;
            std::filesystem::create_directories(file.parent_path(), error);
        }
        const bool ok = song.writeSmf(file);
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            lastExportOk_ = ok;
            lastExportPath_ = ok ? target : std::string();
        }
    }

    // ---- JSON snapshot (the original snapshotJson) -------------------------
    static void appendJsonString(std::string& out, std::string_view text) {
        out += '"';
        for (const char c : text) {
            switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x",
                                  static_cast<unsigned>(static_cast<unsigned char>(c)));
                    out += buffer;
                } else {
                    out += c;
                }
            }
        }
        out += '"';
    }

    static void appendJsonNumber(std::string& out, double value) {
        char buffer[40];
        // Six significant digits: a UI snapshot, not a serialisation format.
        std::snprintf(buffer, sizeof(buffer), "%.6g", value);
        out += buffer;
    }

    static void appendJsonInt(std::string& out, long long value) {
        char buffer[24];
        std::snprintf(buffer, sizeof(buffer), "%lld", value);
        out += buffer;
    }

    std::string snapshotJsonLocked() const {
        std::string out;
        out.reserve(8192);

        const int bars = kBarChoices[static_cast<std::size_t>(choice(kBars, 3))];
        const int root = choice(kRoot, 12);
        const int mode = choice(kMode, 4);
        const int strainA = choice(kStrainA, kStrainCount);
        const int strainB = choice(kStrainB, kStrainCount);
        const int blendMode = raw(kBlendMode) >= 0.5f ? 1 : 0;
        const auto blend = effectiveBlend();
        const auto weights = blend.normalized();
        const bool audition = raw(kAudition) > 0.5f;

        out += "{\"revision\":";
        appendJsonInt(out, display_.revision);
        out += ",\"bars\":";
        appendJsonInt(out, bars);
        out += ",\"label\":";
        appendJsonString(out, display_.label);
        out += ",\"seed\":";
        appendJsonInt(out, seedValue());
        out += ",\"key\":";
        appendJsonString(out, smokin::music::pitch_class_name(
                                  static_cast<smokin::music::PitchClass>(root)));
        out += ",\"mode\":";
        appendJsonString(out, modeId(mode));
        out += ",\"strainA\":";
        appendJsonInt(out, strainA);
        out += ",\"strainB\":";
        appendJsonInt(out, strainB);
        out += ",\"blend\":";
        appendJsonNumber(out, raw(kBlend));
        out += ",\"blendMode\":";
        appendJsonString(out, blendMode == 1 ? "custom" : "pair");
        out += ",\"audition\":";
        out += audition ? "true" : "false";

        out += ",\"chords\":[";
        for (std::size_t i = 0; i < display_.chordSymbols.size(); ++i) {
            if (i > 0) out += ',';
            out += "{\"symbol\":";
            appendJsonString(out, display_.chordSymbols[i]);
            out += ",\"roman\":";
            appendJsonString(out, i < display_.romanNumerals.size()
                                       ? display_.romanNumerals[i]
                                       : std::string_view{});
            out += ",\"voicing\":[";
            if (i < display_.chordVoicings.size()) {
                const auto& voicing = display_.chordVoicings[i];
                for (std::size_t n = 0; n < voicing.size(); ++n) {
                    if (n > 0) out += ',';
                    appendJsonInt(out, voicing[n]);
                }
            }
            out += "]}";
        }
        out += ']';

        static const std::array<const char*, kTrackCount> trackIds{"progression", "bass",
                                                                    "accents", "rhythm",
                                                                    "vocals"};
        static const std::array<int, kTrackCount> trackChannels{1, 2, 3, 4, 5};
        static const std::array<int, kTrackCount> muteIds{
            kTrackProgressionMute, kTrackBassMute, kTrackAccentsMute, kTrackRhythmMute,
            kTrackVocalsMute};
        static const std::array<int, kTrackCount> soloIds{
            kTrackProgressionSolo, kTrackBassSolo, kTrackAccentsSolo, kTrackRhythmSolo,
            kTrackVocalsSolo};

        const int slot = activeSlot_.load(std::memory_order_acquire);
        const Snapshot& snapshot = slots_[static_cast<std::size_t>(slot)];

        out += ",\"tracks\":[";
        for (int t = 0; t < kTrackCount; ++t) {
            if (t > 0) out += ',';
            out += "{\"id\":";
            appendJsonString(out, trackIds[static_cast<std::size_t>(t)]);
            out += ",\"name\":";
            appendJsonString(out, t < static_cast<int>(display_.trackCounts.size())
                                       ? display_.trackCounts[static_cast<std::size_t>(t)].name
                                       : std::string_view{});
            out += ",\"channel\":";
            appendJsonInt(out, trackChannels[static_cast<std::size_t>(t)]);
            out += ",\"muted\":";
            out += raw(muteIds[static_cast<std::size_t>(t)]) > 0.5f ? "true" : "false";
            out += ",\"soloed\":";
            out += raw(soloIds[static_cast<std::size_t>(t)]) > 0.5f ? "true" : "false";
            out += ",\"notes\":";
            appendJsonInt(out, t < static_cast<int>(display_.trackCounts.size())
                                    ? display_.trackCounts[static_cast<std::size_t>(t)].notes
                                    : 0);
            out += ",\"midi\":[";
            bool first = true;
            for (int i = 0; i < snapshot.count; ++i) {
                const NoteEvent& note = snapshot.notes[static_cast<std::size_t>(i)];
                if (note.channel != trackChannels[static_cast<std::size_t>(t)]) continue;
                if (!first) out += ',';
                first = false;
                out += "{\"pitch\":";
                appendJsonInt(out, note.pitch);
                out += ",\"start\":";
                appendJsonNumber(out, note.startBeats);
                out += ",\"duration\":";
                appendJsonNumber(out, note.lengthBeats);
                out += ",\"velocity\":";
                appendJsonInt(out, note.velocity);
                out += '}';
            }
            out += "]}";
        }
        out += ']';

        out += ",\"weights\":{";
        for (int i = 0; i < kStrainCount; ++i) {
            if (i > 0) out += ',';
            appendJsonString(out, smokin::harmony::strainId(static_cast<smokin::harmony::Strain>(i)));
            out += ':';
            appendJsonNumber(out, weights[static_cast<std::size_t>(i)]);
        }
        out += '}';

        const double loopBeats = std::max(1.0, static_cast<double>(bars) * 4.0);
        out += ",\"transport\":{\"playing\":";
        out += hostPlaying_.load(std::memory_order_relaxed) ? "true" : "false";
        out += ",\"looping\":true,\"positionBeats\":";
        appendJsonNumber(out, std::fmod(std::max(0.0, hostPpq_.load()), loopBeats));
        out += ",\"bpm\":";
        appendJsonNumber(out, hostBpm_.load());
        out += '}';

        out += ",\"settings\":{\"register\":{\"low\":";
        appendJsonInt(out, clampInt(static_cast<int>(std::lround(raw(kRegisterLow))), 0, 127));
        out += ",\"high\":";
        appendJsonInt(out, clampInt(static_cast<int>(std::lround(raw(kRegisterHigh))), 0, 127));
        out += ",\"maxSpan\":";
        appendJsonInt(out, clampInt(static_cast<int>(std::lround(raw(kRegisterSpan))), 1, 60));
        out += "},\"bassBehavior\":";
        const int bassChoice = choice(kBassBehavior, 9);
        appendJsonString(out, bassChoice == 0 ? "auto" : bassBehaviorName(bassChoice - 1));
        out += ",\"accentBehavior\":";
        const int accentChoice = choice(kAccentBehavior, 5);
        appendJsonString(out, accentChoice == 0 ? "auto" : accentBehaviorName(accentChoice - 1));
        out += ",\"drumBank\":";
        const int drumBank = choice(kDrumBank, kStrainCount + 1);
        appendJsonString(out, drumBank == 0
                                  ? std::string_view("auto")
                                  : smokin::harmony::strainId(
                                        static_cast<smokin::harmony::Strain>(drumBank - 1)));
        out += ",\"tempo\":";
        appendJsonNumber(out, raw(kTempo));
        out += '}';

        bool favorite = false;
        for (const LedgerEntry& entry : ledger_) {
            if (entry.id == currentEntryId_) favorite = entry.favorite;
        }
        out += ",\"player\":{\"enabled\":";
        out += raw(kPlayerEnabled) > 0.5f ? "true" : "false";
        out += ",\"ledgerSize\":";
        appendJsonInt(out, static_cast<long long>(ledger_.size()));
        out += ",\"currentId\":";
        appendJsonString(out, currentEntryId_);
        out += ",\"favorite\":";
        out += favorite ? "true" : "false";
        out += '}';

        out += ",\"ledger\":[";
        for (std::size_t e = 0; e < ledger_.size(); ++e) {
            if (e > 0) out += ',';
            const LedgerEntry& entry = ledger_[e];
            out += "{\"id\":";
            appendJsonString(out, entry.id);
            out += ",\"seed\":";
            appendJsonInt(out, static_cast<long long>(entry.seed));
            out += ",\"bars\":";
            appendJsonInt(out, entry.bars);
            out += ",\"root\":";
            appendJsonInt(out, entry.root);
            out += ",\"mode\":";
            appendJsonInt(out, entry.mode);
            out += ",\"strainA\":";
            appendJsonInt(out, entry.strainA);
            out += ",\"strainB\":";
            appendJsonInt(out, entry.strainB);
            out += ",\"blend\":";
            appendJsonNumber(out, entry.blend);
            out += ",\"favorite\":";
            out += entry.favorite ? "true" : "false";
            out += ",\"createdAt\":";
            appendJsonInt(out, static_cast<long long>(entry.createdAt));
            out += ",\"chords\":[";
            for (std::size_t c = 0; c < entry.chords.size(); ++c) {
                if (c > 0) out += ',';
                appendJsonString(out, entry.chords[c]);
            }
            out += "],\"romans\":[";
            for (std::size_t r = 0; r < entry.romans.size(); ++r) {
                if (r > 0) out += ',';
                appendJsonString(out, entry.romans[r]);
            }
            out += "]}";
        }
        out += ']';

        out += ",\"export\":{\"ok\":";
        out += lastExportOk_ ? "true" : "false";
        out += ",\"path\":";
        appendJsonString(out, lastExportPath_);

        // Mixer strips: slot types, enables, parameters and the FX catalogue.
        out += ',';
        mixer::appendMixerJson(out, mixerState_);
        out += '}';
        return out;
    }

    static std::string_view bassBehaviorName(int value) noexcept {
        switch (value) {
        case 0: return "808";
        case 1: return "walk";
        case 2: return "pump";
        case 3: return "sub";
        case 4: return "slap";
        case 5: return "pedal";
        case 6: return "soul";
        case 7: return "eighties";
        default: return "auto";
        }
    }

    static std::string_view accentBehaviorName(int value) noexcept {
        switch (value) {
        case 0: return "stabs";
        case 1: return "plucks";
        case 2: return "fills";
        case 3: return "none";
        default: return "auto";
        }
    }

    // ---- Data ---------------------------------------------------------------
    static constexpr std::uint32_t kStateMagic = 0x314C4D53u; // "SML1"
    // 2 appends the mixer strip state (insert chains) to the chunk.
    static constexpr std::uint32_t kStateVersion = 2;
    static constexpr std::string_view kDefaultRomplerBankPath = "E:/Soundbanks/Rompler";

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;
    std::array<std::atomic<float>, kNumParams> targets_{};

    // Audio-thread snapshot handoff: writer publishes an index, reader takes it.
    std::array<Snapshot, 3> slots_{};
    std::atomic<int> activeSlot_{0};
    int writeSlot_ = 1;

    // One audition synth per generator track, so each mixer strip renders,
    // processes and meters its own part. The vocal track's formant engine
    // adds its mix on top of that track's Perry bed.
    std::array<perry::PerryDSP, kTrackCount> synths_{};
    opk::vox::VoxEngine vox_{};
    bool voxEnabled_ = true;
    // Audition synth patch state (audio-thread owned once prepared).
    int appliedSynthPreset_ = -1;
    float appliedRomplerLevel_ = -1.0f;

    // Mixer strips, insert chains and preallocated scratch buffers.
    mixer::MixerState mixerState_{};
    std::array<mixer::FxChain, kTrackCount> trackChains_{};
    mixer::FxChain masterChain_{};
    std::array<std::vector<float>, kTrackCount> trackL_{};
    std::array<std::vector<float>, kTrackCount> trackR_{};
    std::vector<float> mixL_;
    std::vector<float> mixR_;
    int mixerBlockCapacity_ = 4096;
    std::array<float, kTrackCount> mixerGainSm_{-1.0f, -1.0f, -1.0f, -1.0f, -1.0f};
    std::array<float, kTrackCount> panLSm_{-1.0f, -1.0f, -1.0f, -1.0f, -1.0f};
    std::array<float, kTrackCount> panRSm_{-1.0f, -1.0f, -1.0f, -1.0f, -1.0f};
    std::atomic<bool> pendingMixerReset_{false};
    float masterGainSm_ = -1.0f;
    bool mixerSmoothInit_ = false;
    std::array<float, kTrackCount> trackMeterPeak_{};
    std::array<MeterIndex, kTrackCount> trackMeters_{kInvalidMeter, kInvalidMeter, kInvalidMeter,
                                                       kInvalidMeter, kInvalidMeter};

    double sampleRate_ = kDefaultSampleRate;
    double internalBeats_ = 0.0;
    bool wasPlaying_ = false;
    int lastLoopIndex_ = -1;
    bool playerWasEnabled_ = false;
    std::atomic<int> pendingLoops_{0};
    std::atomic<bool> pendingRegenerate_{false};
    std::atomic<bool> pendingRompler_{false};
    std::atomic<bool> hostPlaying_{false};
    std::atomic<double> hostBpm_{120.0};
    std::atomic<double> hostPpq_{0.0};

    // Message-thread state shared with the player worker.
    mutable std::mutex mutex_;
    DisplayState display_;
    std::vector<LedgerEntry> ledger_;
    std::string currentEntryId_;
    bool lastExportOk_ = false;
    std::string lastExportPath_;

    // Rompler one-shot layer: the bank catalog, the picker resolution and the
    // file currently loaded into the Perry engine's sample slot.
    rompler::Bank romplerBank_;
    std::string romplerBankPath_{kDefaultRomplerBankPath};
    bool romplerScanned_ = false;
    std::string loadedRomplerPath_;
    bool prepared_ = false;

    std::thread worker_;
    std::mutex workerMutex_;
    std::condition_variable workerCv_;
    std::atomic<bool> workerRunning_{false};
};

} // namespace opk::plugins
