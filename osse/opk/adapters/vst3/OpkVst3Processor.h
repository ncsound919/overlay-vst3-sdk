#pragma once

// Must be included first: it defines the setState/getState workaround used by
// the VST3 edit controller base.
// clang-format off
#include "public.sdk/source/vst/vstsinglecomponenteffect.h"
// clang-format on

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "opk/events.h"
#include "opk/plugin.h"
#include "opk/spsc_queue.h"
#include "opk/ui_host.h"
#include "pluginterfaces/vst/ivstunits.h"

namespace opk::vst3 {

// Single-component VST3 wrapper around any opk::Plugin. This is the only class
// that knows both worlds; it owns the OPK instance and translates VST3
// parameter queues, events and state chunks into OPK calls.
class OpkVst3Processor final : public Steinberg::Vst::SingleComponentEffect,
                               public opk::UiHost,
                               public Steinberg::Vst::IProgramListData {
  public:
    explicit OpkVst3Processor(std::unique_ptr<opk::Plugin> plugin) noexcept;
    ~OpkVst3Processor() noexcept override;

    //--- IPluginBase
    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) override;
    Steinberg::tresult PLUGIN_API terminate() override;

    //--- IComponent
    Steinberg::tresult PLUGIN_API setActive(Steinberg::TBool state) override;
    Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) override;
    Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) override;

    //--- IAudioProcessor
    Steinberg::tresult PLUGIN_API setupProcessing(Steinberg::Vst::ProcessSetup& setup) override;
    Steinberg::tresult PLUGIN_API process(Steinberg::Vst::ProcessData& data) override;
    Steinberg::tresult PLUGIN_API
    canProcessSampleSize(Steinberg::int32 symbolicSampleSize) override;
    Steinberg::uint32 PLUGIN_API getLatencySamples() override;
    Steinberg::tresult PLUGIN_API setBusArrangements(Steinberg::Vst::SpeakerArrangement* inputs,
                                                     Steinberg::int32 numIns,
                                                     Steinberg::Vst::SpeakerArrangement* outputs,
                                                     Steinberg::int32 numOuts) override;

    //--- IEditController
    Steinberg::tresult PLUGIN_API setParamNormalized(Steinberg::Vst::ParamID tag,
                                                     Steinberg::Vst::ParamValue value) override;
    Steinberg::IPlugView* PLUGIN_API createView(Steinberg::FIDString name) override;

    //--- opk::UiHost
    std::string uiInitMessage() const override;
    std::string uiTickMessage() override;
    void uiParamBegin(std::string_view paramId) override;
    void uiParamSet(std::string_view paramId, float normalizedValue) override;
    void uiParamEnd(std::string_view paramId) override;
    void uiNoteOn(int note, float velocity) override;
    void uiNoteOff(int note) override;
    void uiAction(std::string_view actionId, std::string_view payload,
                  bool wantsFile) override;
    bool uiCustomProtocol() const override;
    bool uiHandleRawMessage(std::string_view json) override;
    void uiPumpRawMessages(std::vector<std::string>& out) override;

    OBJ_METHODS(OpkVst3Processor, SingleComponentEffect)
    DEFINE_INTERFACES
        DEF_INTERFACE(Steinberg::Vst::IProgramListData)
    END_DEFINE_INTERFACES(SingleComponentEffect)
    REFCOUNT_METHODS(SingleComponentEffect)

    //--- IProgramListData: host reads/writes one program's state chunk.
    Steinberg::tresult PLUGIN_API
    programDataSupported(Steinberg::Vst::ProgramListID listId) override;
    Steinberg::tresult PLUGIN_API getProgramData(Steinberg::Vst::ProgramListID listId,
                                                 Steinberg::int32 programIndex,
                                                 Steinberg::IBStream* data) override;
    Steinberg::tresult PLUGIN_API setProgramData(Steinberg::Vst::ProgramListID listId,
                                                 Steinberg::int32 programIndex,
                                                 Steinberg::IBStream* data) override;

    // Host-visible program selector. Some hosts expose factory programs only
    // through a parameter flagged kIsProgramChange, not through IUnitInfo.
    static constexpr Steinberg::Vst::ParamID kProgramChangeTag = 0x7F000001;

  private:
    struct ParamBinding {
        Steinberg::Vst::ParamID vstId = 0;
        opk::ParamIndex index = opk::kInvalidParam;
    };

    static constexpr int kMaxHostBuses = 8;
    static constexpr int kMaxScratchChannels = kMaxHostBuses * 2;
    // One program list holds every factory program; hosts address it by id.
    static constexpr Steinberg::Vst::ProgramListID kProgramListId = 1;

    opk::ParamIndex findParam(Steinberg::Vst::ParamID tag) const noexcept;
    Steinberg::Vst::ParamID tagForParam(opk::ParamIndex index) const noexcept;
    void syncParametersFromPlugin() noexcept;
    // Mirrors the current program into the kIsProgramChange parameter cache.
    void syncProgramChangeParameter() noexcept;
    // Host asked for a program through the program-change parameter.
    void applyHostProgramChange(Steinberg::Vst::ParamValue normalized, bool notifyHost) noexcept;
    // Tells the host its cached parameter values are stale (program recall).
    void notifyHostParameterValuesChanged() noexcept;
    // Tells the host PDC changed after a parameter edit or state load.
    void notifyLatencyChanged(int previousLatency) noexcept;
    // Adapter-envelope state chunk, shared by getState/setState and programs.
    bool serializeState() noexcept;
    bool deserializeState() noexcept;
    // User preset files (adapter envelope plus the plugin identity).
    bool savePresetFile(const std::string& path) noexcept;
    bool loadPresetFile(const std::string& path) noexcept;

    // Host -> UI direction: atomics written by the message or audio thread,
    // drained by the WebView timer. Bit set per parameter, value per index.
    void markUiParamChange(opk::ParamIndex index, float normalized) noexcept;

    std::unique_ptr<opk::Plugin> plugin_;

    // Sorted by vstId for allocation-free binary search on the audio thread.
    std::array<ParamBinding, opk::kMaxParams> bindings_{};
    // Indexed by opk::ParamIndex for the UI -> host direction.
    std::array<Steinberg::Vst::ParamID, opk::kMaxParams> tagsByIndex_{};
    int bindingCount_ = 0;

    opk::EventList events_;
    opk::SpscQueue<opk::Event, 256> uiEvents_;
    // Events rejected by the fixed-size list in the last block (host overload).
    std::atomic<int> droppedEvents_{0};
    std::array<std::atomic<float>, opk::kMaxParams> uiValues_{};
    std::array<std::atomic<std::uint32_t>, (opk::kMaxParams + 31) / 32> uiDirty_{};
    std::vector<std::byte> state_;
    // Host buses declared by the plugin, split by direction. Zero declared
    // buses means the default main-in/main-out layout.
    std::array<opk::BusInfo, kMaxHostBuses> inputBusInfos_{};
    std::array<opk::BusInfo, kMaxHostBuses> outputBusInfos_{};
    int busCount_ = 0;
    int inputBusCount_ = 0;
    int outputBusCount_ = 0;
    // Per-call views handed to Plugin::processBuses().
    std::array<opk::AudioBlock, kMaxHostBuses> inputBlocks_{};
    std::array<opk::AudioBlock, kMaxHostBuses> outputBlocks_{};
    // 64-bit host buffers are converted into this float scratch area (two
    // channels per bus) for the float engine, then converted back. Sized in
    // setupProcessing, never on the audio thread.
    std::vector<float> scratch_;
    float* scratchChannels_[kMaxScratchChannels] = {};
    int maxBlockSize_ = 0;
    // Hosts may leave individual channel pointers null on an (inactive) bus.
    // These arrays give the plugin a fully valid channel view instead.
    std::vector<float> silenceIn_;
    std::vector<float> silenceOut_;
    float* inputChannelPtrs_[kMaxHostBuses][2] = {};
    float* outputChannelPtrs_[kMaxHostBuses][2] = {};
    // One-shot UI message produced by a plugin action, drained by the timer.
    std::string pendingUiMessage_;
};

} // namespace opk::vst3
