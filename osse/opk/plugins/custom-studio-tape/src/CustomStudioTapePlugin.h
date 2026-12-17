#pragma once

// Custom Studio Tape on OPK: the tape-machine chain from the JUCE plugin
// (Custom-Studio-Tape/native), re-expressed against opk::Plugin.
//
//   input -> [chassis] [transport] [preampIn] [eraseHead] [recordHead]
//         -> [tapeFormula] [capstan] [playHead] [replayEq] [preampOut]
//         -> [meterBridge] [knobSet]
//         -> output gain -> dry/wet -> output
//
// Every swappable slot is a choice parameter; the catalogue value of the
// chosen component drives the DSP. Continuous machine controls are published
// to the live chain through RuntimeGlobals atomics, so automation never
// rebuilds the chain. Structural changes (component/global choices) rebuild
// on the message thread and the audio thread picks the new chain up through
// an atomic pointer; retired chains are freed only after the audio thread has
// provably moved past them.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <opk/plugin.h>
#include <opk/response.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "dsp/Components.h"
#include "dsp/MachineData.h"
#include "dsp/NeuralCapture.h"
#include "dsp/TapeDsp.h"
#include "opk_params.generated.h"

namespace opk::plugins {

class CustomStudioTapePlugin final : public Plugin {
  public:
    enum Param : int {
        kBypass = 0,
        kEngine,
        kNeuralTape,

        kInputGainDb,
        kOutputGainDb,
        kBias,
        kDrive,
        kHeadroom,
        kWowFlutter,
        kNoise,
        kCrosstalk,
        kPrintThrough,
        kDryWet,

        kTapeSpeed,
        kEqStandard,
        kOversampling,

        // Summing / master section.
        kRole,
        kPerformance,
        kSumTracks,
        kGlue,
        kThd,
        kThdFlavor,
        kAnalog,
        kSumTrimDb,

        // Swappable slots, in the source processor's chain order.
        kChassis,
        kTransport,
        kPreampIn,
        kEraseHead,
        kRecordHead,
        kTapeFormula,
        kCapstan,
        kPlayHead,
        kPreampOut,
        kMeterBridge,
        kKnobSet,

        kNumParams,
    };

    CustomStudioTapePlugin();
    ~CustomStudioTapePlugin() override;

    const PluginInfo& info() const noexcept override;
    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }
    ResponseCurve* response() noexcept override { return &response_; }

    void prepare(const PrepareContext& context) override;
    void reset() override;
    int latencySamples() const override;

    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override;

    void paramChanged(ParamIndex index, float plainValue) noexcept override;
    float paramValue(ParamIndex index) const noexcept override;

    void saveState(StateWriter& writer) const override;
    bool loadState(StateReader& reader) override;

    int numPrograms() const override;
    const char* programName(int index) const override;
    int currentProgram() const override { return programIndex_; }
    void setProgram(int index) override;

    std::string uiStateJson() override;

    // ---- test / tooling surface -------------------------------------------
    static constexpr int kNumSlots = 11;
    static constexpr int kNumSpeeds = 4;

    static const char* slotName(int slot);
    static const char* speedName(int index);
    static const char* eqStandardName(int index);
    static const char* oversamplingName(int index);

    /* Plain range of a parameter from the generated registry. */
    const ParamInfo& paramInfo(ParamIndex index) const { return params_.info(index); }

    /* Selected catalogue id for a slot (0..kNumSlots-1). */
    std::string selectedComponentId(int slot) const;

    /* Chain order used by the source processor (knobSet is cosmetic, last). */
    static const std::vector<std::string>& chainSlotOrder();

    /* Machine data helpers exposed for tests. */
    float machineSpeedIps(int index) const { return kSpeeds[(size_t) std::clamp(index, 0, 3)]; }

  private:
    struct Chain {
        std::vector<std::unique_ptr<tape::TapeComponent>> components;
        int latency = 0;
    };

    struct RetiredChain {
        std::shared_ptr<Chain> chain;
        std::uint32_t freeAfterBlock = 0;
    };

    static constexpr int kDryDelaySize = 4096;
    static constexpr int kMaxRetired = 8;
    static constexpr std::array<float, 4> kSpeeds { 3.75f, 7.5f, 15.0f, 30.0f };

    static bool isStructural(ParamIndex index) noexcept;

    float target(ParamIndex index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }
    int targetIndex(ParamIndex index) const noexcept {
        return std::clamp(static_cast<int>(std::lround(target(index))), 0,
                          static_cast<int>(paramInfo(index).max));
    }

    nlohmann::json buildGlobals() const;
    std::shared_ptr<Chain> buildChain(int oversamplingFactor) const;
    void rebuildChain();
    void collectRetired(bool force);

    void updateRuntimeGlobals() noexcept;
    void publishResponse() noexcept;

    bool setComponentInternal(const std::string& slot, const std::string& id);
    bool setGlobalInternal(const std::string& key, const nlohmann::json& value);
    bool applyMachine(const nlohmann::json& config);

    ParamRegistry params_;
    MeterRegistry meters_;
    Scope scope_;
    ResponseCurve response_;
    MeterIndex meterVuL_ = kInvalidMeter;
    MeterIndex meterVuR_ = kInvalidMeter;
    MeterIndex meterPeakL_ = kInvalidMeter;
    MeterIndex meterPeakR_ = kInvalidMeter;

    std::array<std::atomic<float>, kNumParams> targets_{};
    tape::RuntimeGlobals runtime_;

    // Message thread: the full chain. Audio thread: the raw pointer only.
    std::shared_ptr<Chain> activeChain_;
    std::atomic<Chain*> activeRaw_{nullptr};
    std::vector<RetiredChain> retired_;
    std::atomic<std::uint32_t> blockCounter_{0};
    std::atomic<int> reportedLatency_{0};
    std::atomic<bool> structuralDirty_{false};
    std::atomic<float> dspLoad_{0.0f};

    // Channel-role silence gate (audio thread only).
    int silentBlocks_ = 0;
    bool silenceGated_ = false;

    juce::AudioBuffer<float> dryBuffer_;
    juce::AudioBuffer<float> dryDelayBuffer_;
    int dryDelayWrite_ = 0;

    std::array<juce::SmoothedValue<float>, 2> outputGainSmoothed_;
    std::array<juce::SmoothedValue<float>, 2> dryWetSmoothed_;

    std::vector<std::string> programNames_;
    int programIndex_ = 0;
    std::string machineName_ = "Custom Studio Hybrid";

    double sampleRate_ = kDefaultSampleRate;
    int blockSize_ = kDefaultBlockSize;
    int channels_ = 2;
    bool prepared_ = false;

    float vuLeft_ = -20.0f, vuRight_ = -20.0f;
    float peakLeft_ = 0.0f, peakRight_ = 0.0f;
};

} // namespace opk::plugins
