#pragma once

#include <array>
#include <cstdint>
#include <memory>

#include "clap/clap.h"
#include "opk/events.h"
#include "opk/plugin.h"
#include "opk/spsc_queue.h"

namespace opk::clap {

// CLAP adapter around any opk::Plugin. CLAP is a pure C ABI, so this class
// fills the clap_plugin_t function table and serves extensions from static
// structs. No Steinberg or JUCE code is involved.
class OpkClapPlugin {
  public:
    static const clap_plugin_t* create(const clap_host_t* host,
                                       const clap_plugin_descriptor_t* descriptor,
                                       std::unique_ptr<opk::Plugin> plugin) noexcept;

  private:
    OpkClapPlugin(const clap_host_t* host, const clap_plugin_descriptor_t* descriptor,
                  std::unique_ptr<opk::Plugin> plugin) noexcept;
    ~OpkClapPlugin();

    OpkClapPlugin(const OpkClapPlugin&) = delete;
    OpkClapPlugin& operator=(const OpkClapPlugin&) = delete;

    struct ParamBinding {
        clap_id id;
        opk::ParamIndex index;
    };
    struct UiParamEdit {
        clap_id id = 0;
        float value = 0.0f;
        std::uint8_t kind = 0; // 0 value, 1 gesture begin, 2 gesture end
    };

    static OpkClapPlugin* self(const clap_plugin_t* plugin) noexcept;

    //--- clap_plugin
    static bool clapInit(const clap_plugin_t* plugin);
    static void clapDestroy(const clap_plugin_t* plugin);
    static bool clapActivate(const clap_plugin_t* plugin, double sampleRate,
                             std::uint32_t minFrames, std::uint32_t maxFrames);
    static void clapDeactivate(const clap_plugin_t* plugin);
    static bool clapStartProcessing(const clap_plugin_t* plugin);
    static void clapStopProcessing(const clap_plugin_t* plugin);
    static void clapReset(const clap_plugin_t* plugin);
    static clap_process_status clapProcess(const clap_plugin_t* plugin,
                                           const clap_process_t* process);
    static const void* clapGetExtension(const clap_plugin_t* plugin, const char* id);
    static void clapOnMainThread(const clap_plugin_t* plugin);

    //--- audio ports
    static std::uint32_t audioPortsCount(const clap_plugin_t* plugin, bool isInput);
    static bool audioPortsGet(const clap_plugin_t* plugin, std::uint32_t index,
                              bool isInput, clap_audio_port_info_t* info);

    //--- note ports
    static std::uint32_t notePortsCount(const clap_plugin_t* plugin, bool isInput);
    static bool notePortsGet(const clap_plugin_t* plugin, std::uint32_t index,
                             bool isInput, clap_note_port_info_t* info);

    //--- params
    static std::uint32_t paramsCount(const clap_plugin_t* plugin);
    static bool paramsInfo(const clap_plugin_t* plugin, std::uint32_t index,
                           clap_param_info_t* info);
    static bool paramsValue(const clap_plugin_t* plugin, clap_id id, double* value);
    static bool paramsValueToText(const clap_plugin_t* plugin, clap_id id, double value,
                                  char* display, std::uint32_t size);
    static bool paramsTextToValue(const clap_plugin_t* plugin, clap_id id,
                                  const char* display, double* value);
    static void paramsFlush(const clap_plugin_t* plugin, const clap_input_events_t* in,
                            const clap_output_events_t* out);

    //--- state
    static bool stateSave(const clap_plugin_t* plugin, const clap_ostream_t* stream);
    static bool stateLoad(const clap_plugin_t* plugin, const clap_istream_t* stream);

    void applyEvent(const clap_event_header_t& header) noexcept;
    void drainUiEdits(const clap_output_events_t* out) noexcept;
    void notifyHostFlush() noexcept;
    opk::ParamIndex findParam(clap_id id) const noexcept;

    static const clap_plugin_audio_ports_t kAudioPorts;
    static const clap_plugin_note_ports_t kNotePorts;
    static const clap_plugin_params_t kParams;
    static const clap_plugin_state_t kState;

    clap_plugin_t plugin_ {};
    const clap_host_t* host_ = nullptr;
    const clap_plugin_descriptor_t* descriptor_ = nullptr;
    std::unique_ptr<opk::Plugin> impl_;

    std::array<ParamBinding, opk::kMaxParams> bindings_ {};
    std::array<clap_id, opk::kMaxParams> idsByIndex_ {};
    int bindingCount_ = 0;

    opk::EventList events_;
    opk::SpscQueue<UiParamEdit, 256> uiEdits_;
    opk::Transport transport_;

    bool activated_ = false;
    bool processing_ = false;
    double sampleRate_ = 44100.0;
    std::uint32_t maxFrames_ = 512;
    std::int64_t samplePosition_ = 0;
};

} // namespace opk::clap
