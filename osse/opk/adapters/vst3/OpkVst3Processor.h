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

namespace opk::vst3 {

// Single-component VST3 wrapper around any opk::Plugin. This is the only class
// that knows both worlds; it owns the OPK instance and translates VST3
// parameter queues, events and state chunks into OPK calls.
class OpkVst3Processor final : public Steinberg::Vst::SingleComponentEffect,
                               public opk::UiHost {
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

    OBJ_METHODS(OpkVst3Processor, SingleComponentEffect)
    REFCOUNT_METHODS(SingleComponentEffect)

  private:
    struct ParamBinding {
        Steinberg::Vst::ParamID vstId = 0;
        opk::ParamIndex index = opk::kInvalidParam;
    };

    opk::ParamIndex findParam(Steinberg::Vst::ParamID tag) const noexcept;
    Steinberg::Vst::ParamID tagForParam(opk::ParamIndex index) const noexcept;
    void syncParametersFromPlugin() noexcept;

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
    std::array<std::atomic<float>, opk::kMaxParams> uiValues_{};
    std::array<std::atomic<std::uint32_t>, (opk::kMaxParams + 31) / 32> uiDirty_{};
    std::vector<std::byte> state_;
    // One-shot UI message produced by a plugin action, drained by the timer.
    std::string pendingUiMessage_;
};

} // namespace opk::vst3
