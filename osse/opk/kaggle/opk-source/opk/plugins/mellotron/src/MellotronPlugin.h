#pragma once

// Mellotron on OPK.
//
// Ported from the JUCE plugin at `E:\VST PLUGINS\Mellotron\plugin`
// (PluginProcessor + MellotronEngine + WebView editor). Instrument: MIDI in,
// stereo out.
//
// The engine under `mellotron/` is the original DSP re-expressed without JUCE
// (`MellotronEngine.h`), with the sample racks loaded from disk through
// `WavFile.h`/`RackLibrary.h`. The JUCE shell (APVTS layout, process loop,
// JSON state, WebView bridge) is re-expressed on `opk::Plugin` here.
//
// Samples: the original decoded rack folders with juce::AudioFormatManager and
// could also embed UI assets via BinaryData. OPK has no binary-resource
// mechanism, so the sample library is loaded from files through the UI `file`
// action (`samples.load`) or the auto-detect button; see README.md. The sample
// data never enters the plugin binary or the host state chunk (only the last
// folder path does).

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "mellotron/MellotronEngine.h"
#include "mellotron/RackLibrary.h"
#include "opk_params.generated.h"

namespace opk::plugins {

using mellotron::MellotronEngine;
using mellotron::RackPtr;
using mellotron::RackSet;

class MellotronPlugin final : public Plugin {
  public:
    // MellotronAudioProcessor::createLayout() order. Permanent: the engine's
    // parameter snapshot and the generated registry are indexed by it.
    // IDs are the JUCE IDs lowercased for OPK's ^[a-z][a-z0-9_.-]*$ schema.
    enum Param : int {
        kRack = 0,
        kMixA,
        kMixB,
        kMixC,
        kTone,
        kVolume,
        kPitch,
        kWow,
        kFlutter,
        kAttack,
        kRelease,
        kTapeWear,
        kMechanics,
        kSpread,
        kDetune,
        kDrive,
        kReverbMix,
        kReverbSize,
        kVelocityAmt,
        kHalfSpeed,
        kNumParams,
    };

    MellotronPlugin() noexcept;

    const PluginInfo& info() const noexcept override;

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }

    // ------------------------------------------------------------ lifecycle
    void prepare(const PrepareContext& context) override;
    void reset() override;

    // -------------------------------------------------------------- process
    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override;

    // --------------------------------------------------------------- params
    void paramChanged(ParamIndex index, float plainValue) noexcept override;
    float paramValue(ParamIndex index) const noexcept override;

    // ---------------------------------------------------------------- state
    // Payload v1:
    //   u32 magic "MEL1" | u32 version | u32 count
    //   count x (u64 stableId, f32 plain) | string lastSamplePath
    // A legacy payload without the magic (count first) still loads.
    void saveState(StateWriter& writer) const override;
    bool loadState(StateReader& reader) override;

    // ------------------------------------------------------------- programs
    // The original UI's 14 factory snapshots become host programs.
    int numPrograms() const override;
    const char* programName(int index) const override;
    int currentProgram() const override { return currentProgram_; }
    void setProgram(int index) override;

    // ------------------------------------------------------------ UI bridge
    std::string uiStateJson() override;
    std::string uiAction(std::string_view actionId, std::string_view payload) override;

    // ------------------------------------------- sample library (msg thread)
    // Also the test API: decode a rack folder, or every rack under a base
    // folder, and publish the result to the audio thread.
    bool loadRackFromDir(int rackIndex, const std::filesystem::path& dir);
    int loadRacksFromBase(const std::filesystem::path& base);
    void clearRacks();
    int loadedRackCount() const;
    int sampleCount() const;
    const std::string& statusText() const { return status_; }
    std::string findDefaultSamplesBase() const;
    std::string lastSamplePath() const { return lastSamplePath_; }

    // Test probe: the live rack snapshot (message thread; do not free).
    const RackSet* liveRackSet() const { return liveRacks_.load(std::memory_order_acquire); }

    // Test/insight access to the engine (message thread while stopped).
    MellotronEngine& engine() noexcept { return engine_; }
    const MellotronEngine& engine() const noexcept { return engine_; }

  private:
    float raw(Param param) const noexcept {
        return targets_[static_cast<std::size_t>(param)].load(std::memory_order_relaxed);
    }
    void setTarget(Param param, float value) noexcept;
    MellotronEngine::Params snapshot() const noexcept;

    void publishRacks(RackSet next);
    void reclaimRacks();
    static double nowMs();

    void loadSamplesFromPath(const std::filesystem::path& path);
    void setTrackMode(int mode);

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;

    std::array<std::atomic<float>, kNumParams> targets_{};

    MellotronEngine engine_;
    double sampleRate_ = kDefaultSampleRate;

    // Published rack snapshot: the message thread owns the sets, the audio
    // thread only reads through the atomic pointer.
    std::atomic<const RackSet*> liveRacks_{nullptr};
    std::unique_ptr<RackSet> heldRacks_;

    struct RetiredRack {
        std::unique_ptr<RackSet> set;
        double reclaimAtMs = 0.0;
    };
    std::vector<RetiredRack> retiredRacks_;

    const RackSet* racksSeen_ = nullptr; // audio thread only
    RackSet emptyRacks_;                // stable fallback, never freed

    std::string status_ = "Mellotron: no racks loaded";
    std::string lastSamplePath_;
    int currentProgram_ = 0;
};

} // namespace opk::plugins
