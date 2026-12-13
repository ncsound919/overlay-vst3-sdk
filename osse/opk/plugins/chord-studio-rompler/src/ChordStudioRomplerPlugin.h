#pragma once

// Chord Studio Rompler on OPK.
//
// Ported from the JUCE plugin at `E:\VST PLUGINS\chord-studio-rompler`
// (Source/PluginProcessor + Source/SamplePlayerVoice + webui). Instrument:
// MIDI in, stereo sample-playback audio out.
//
// The engine under `rompler/` is the original DSP re-expressed without JUCE:
//   SampleSource    mipmapped band-limited sample + key zones
//   SampleReader    Catmull-Rom reader with per-rate mip selection
//   GrainCloud      windowed grain cloud
//   StretchStage    signalsmith-stretch time-preserving pitch
//   SamplePlayerVoice  loop/crossfade/granular/stretch playback, amp + filter
//                      envelopes, 2 LFOs, 4-slot mod matrix, TPT SVF, analog
//                      VCA/reconstruction/output character
//   RomplerSynthesiser 16 voices, click-free stealing, mono mode, CC cache
//   ChordProgression / BandCoordinator  chord engine and cross-instance relay
//   PackLibrary     pack discovery
//
// Threading: paramChanged only stores atomics. process reads them at block
// start (the original read APVTS once per processBlock). Chord controls are
// applied on the audio thread under a single try_lock; the engine never
// blocks. Sample decode/mipmap and pack scans run on the message thread; the
// audio thread only reads published immutable snapshots.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <AnalogCore.hpp>
#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>
#include <synth_foundation/SmoothedValue.h>

#include "opk_params.generated.h"
#include "rompler/BandCoordinator.h"
#include "rompler/ChordProgression.h"
#include "rompler/GrainCloud.h"
#include "rompler/Limiter.h"
#include "rompler/PackLibrary.h"
#include "rompler/RomplerSynthesiser.h"
#include "rompler/RootNote.h"
#include "rompler/SampleAnalysis.h"
#include "rompler/SamplePlayerVoice.h"
#include "rompler/SampleSource.h"
#include "rompler/WavFile.h"

namespace opk::plugins {

class ChordStudioRomplerPlugin final : public Plugin {
  public:
    static constexpr int kStepFields = 5;
    enum StepField : int { kStepRoot = 0, kStepQuality, kStepOctave, kStepInversion, kStepEnabled };

    // params.json order (codegen emits the same order). Permanent.
    enum Param : int {
        kVolume = 0,
        kAttack,
        kDecay,
        kSustain,
        kRelease,
        kLoopStart,
        kLoopEnd,
        kCrossfade,
        kGrainSize,
        kDensity,
        kSpray,
        kSpread,
        kGrainDrift,
        kGrainWindow,
        kCrossfadeCurve,
        kLoopEnabled,
        kFilterType,
        kFilterCutoff,
        kFilterReso,
        kFilterDrive,
        kFilterEnvAmount,
        kFilterKeyTrack,
        kFilterAttack,
        kFilterDecay,
        kFilterSustain,
        kFilterRelease,
        kLfo1Rate,
        kLfo1Shape,
        kLfo1Depth,
        kLfo2Rate,
        kLfo2Shape,
        kLfo2Depth,
        kMod1Source,
        kMod1Dest,
        kMod1Amount,
        kMod2Source,
        kMod2Dest,
        kMod2Amount,
        kMod3Source,
        kMod3Dest,
        kMod3Amount,
        kMod4Source,
        kMod4Dest,
        kMod4Amount,
        kSustainMode,
        kPitchMode,
        kGenMode,
        kGenProbability,

        kChordEnabled,
        kChordMode,
        kChordInputMode,
        kChordLength,
        kChordRate,
        kChordLatch,
        kChordKeyRoot,
        kChordKeyScale,
        kChordStyle,
        kChordSeed,
        kChordRemapVelocity,
        kChordGate,
        kChordStrumMs,
        kChordHumanize,
        kChordPlayMode,
        kChordBassSplit,
        kChordSwing,
        kChordVelCurve,
        kChordTimingHumanize,
        kBandSlot,
        kBandRole,
        kBandFollow,
        kBandLeader,

        kChordStepBase,
        kNumParams = kChordStepBase + romp::kChordSteps * kStepFields,
    };

    ChordStudioRomplerPlugin() noexcept;
    ~ChordStudioRomplerPlugin() override;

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

    // ------------------------------------------------------------ lifecycle
    void prepare(const PrepareContext& context) override;
    void reset() override;
    int latencySamples() const override;

    // -------------------------------------------------------------- process
    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override;

    // --------------------------------------------------------------- params
    void paramChanged(ParamIndex index, float plainValue) noexcept override;
    float paramValue(ParamIndex index) const noexcept override;

    // ---------------------------------------------------------------- state
    void saveState(StateWriter& writer) const override;
    bool loadState(StateReader& reader) override;

    // ------------------------------------------------------------- programs
    int numPrograms() const override;
    const char* programName(int index) const override;
    int currentProgram() const override { return currentProgram_; }
    void setProgram(int index) override;

    // ------------------------------------------------------------ UI bridge
    std::string uiStateJson() override;
    std::string uiAction(std::string_view actionId, std::string_view payload) override;

    // ------------------------------------------------- message-thread engine
    // The original processor's console API, kept for surface actions/tests.
    void loadFolder(const std::filesystem::path& folder);
    void loadSampleFile(const std::string& path);
    void selectBrowserSample(int index);
    void stepBrowserSample(int delta);
    bool loadPack(const std::string& path);
    void rescanPacks();
    void addPackRoot(const std::filesystem::path& folder);

    int getNumBrowserSamples() const { return static_cast<int>(folderFiles_.size()); }
    const std::string& getLoadedSampleName() const { return loadedSampleName_; }
    const std::string& getLastError() const { return lastError_; }
    const std::vector<romp::packs::PackInfo>& getPacks();

    static std::filesystem::path packsRootFolder();
    static std::filesystem::path packsRegistryFile();

    romp::ChordProgression& chordProgression() { return chordProgression_; }
    const romp::ChordProgression& chordProgression() const { return chordProgression_; }

    const std::string& getInstanceId() const { return instanceId_; }

    // Test/insight access to the ported engine (message thread while stopped).
    romp::RomplerSynthesiser& synth() noexcept { return synth_; }
    const romp::RomplerSynthesiser& synth() const noexcept { return synth_; }
    const romp::SampleSource* liveSource() const noexcept {
        return liveSource_.load(std::memory_order_acquire);
    }
    const romp::SamplePoolView* livePool() const noexcept {
        return livePool_.load(std::memory_order_acquire);
    }

  private:
    float value(Param p) const noexcept {
        return targets_[static_cast<std::size_t>(p)].load(std::memory_order_relaxed);
    }
    int intValue(Param p) const noexcept { return static_cast<int>(std::lround(value(p))); }

    // --- sample loading (message thread) ----------------------------------
    romp::SampleSourcePtr decodeFile(const std::string& path, std::string& error);
    void publishSource(const romp::SampleSourcePtr& newSource);
    void computePeaks(const romp::SampleSource& source);
    void refreshFolder(const std::filesystem::path& folder);
    void updatePlayMode();
    void buildPool();
    void buildAutoMap();
    void pruneRetired();

    void ensurePacksScanned();
    void scanPacks();

    // --- parameter plumbing ------------------------------------------------
    void pushParamsToVoices() noexcept;
    romp::ChordControls buildChordControls() const noexcept;
    void applyChordControls();
    void writeBackChordSteps(const romp::ChordSnapshot& snap);
    void applyBandSettings();
    void publishBandState();
    std::string bandStateJson() const;

    // --- state -------------------------------------------------------------
    static constexpr std::uint32_t kStateMagic = 0x31525343u; // "CSR1"
    static constexpr std::uint32_t kStateVersion = 1;

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;

    std::array<std::atomic<float>, kNumParams> targets_{};

    romp::RomplerSynthesiser synth_;
    romp::ChordProgression chordProgression_;

    romp::Limiter limiter_;
    std::array<float, 2> dcX_{}, dcY_{};

    // Shared analog power supply: one unregulated rail for the whole engine,
    // so a dense chord sags pitch/cutoff/gain and recovers.
    analog::PowerSupply psu_;
    std::array<analog::OutputStage, 2> outputStage_;

    // Published to the audio thread as raw atomic pointers. The message thread
    // keeps a strong reference (the pin vectors) until no voice can still be
    // reading, so a buffer is never freed on the audio thread.
    std::atomic<const romp::SampleSource*> liveSource_{nullptr};
    std::atomic<const romp::SamplePoolView*> livePool_{nullptr};

    struct PinnedSource {
        romp::SampleSourcePtr ptr;
        double retiredAt = 0.0;
    };
    struct PinnedPool {
        romp::SamplePoolPtr ptr;
        double retiredAt = 0.0;
    };

    romp::SampleSourcePtr heldSource_;
    romp::SamplePoolPtr heldPool_;
    std::vector<PinnedSource> retiredSources_;
    std::vector<PinnedPool> retiredPools_;
    static constexpr double kReclaimGraceMs = 2000.0;

    std::filesystem::path currentFolder_;
    std::vector<std::string> folderFiles_;
    int browserIndex_ = 0;
    std::string loadedSampleName_;
    std::string loadedSamplePath_;
    std::string lastError_;
    std::string autoMapInfo_;
    int lastGenMode_ = -1;

    std::vector<romp::packs::PackInfo> packList_;
    bool packsScanned_ = false;

    std::string instanceId_;
    std::string bandId_ = "Default";
    std::string bandRole_ = "keys";
    std::string bandInstrument_ = "Rompler";
    bool bandLeader_ = false;
    bool bandFollow_ = true;
    int bandSyncCounter_ = 0;
    // Guards the band relay fields the audio thread reads for leader sync.
    mutable std::mutex bandSettingsLock_;

    std::vector<float> peakMin_, peakMax_;
    static constexpr int kPeakBuckets = 256;
    static constexpr int kRetainedSources = 16;
    static constexpr int kGenPoolSize = 8;
    static constexpr int kMaxScanFiles = 16384;
    static constexpr int kMaxPackSounds = 9999;
    static constexpr int kMaxPacks = 512;

    std::atomic<bool> chordDirty_{true};
    std::atomic<bool> bandDirty_{true};
    romp::ChordControls lastAppliedControls_{};

    int currentProgram_ = 0;
    double sampleRate_ = kDefaultSampleRate;
    int maxBlockSize_ = kDefaultBlockSize;
    std::atomic<bool> prepared_{false};
};

} // namespace opk::plugins
