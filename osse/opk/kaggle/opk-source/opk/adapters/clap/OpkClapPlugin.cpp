#include "OpkClapPlugin.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vector>

#include "opk/params.h"
#include "opk/state.h"

namespace opk::clap {
namespace {

constexpr std::size_t kMaxStateBytes = 8u << 20;
constexpr double kBeatTimeToQuarterNotes = 1.0 / 4294967296.0; // 2^32 fixed point

} // namespace

OpkClapPlugin::OpkClapPlugin(const clap_host_t* host, const clap_plugin_descriptor_t* descriptor,
                             std::unique_ptr<opk::Plugin> plugin) noexcept
    : host_(host), descriptor_(descriptor), impl_(std::move(plugin))
{
    plugin_.desc = descriptor_;
    plugin_.plugin_data = this;
    plugin_.init = &OpkClapPlugin::clapInit;
    plugin_.destroy = &OpkClapPlugin::clapDestroy;
    plugin_.activate = &OpkClapPlugin::clapActivate;
    plugin_.deactivate = &OpkClapPlugin::clapDeactivate;
    plugin_.start_processing = &OpkClapPlugin::clapStartProcessing;
    plugin_.stop_processing = &OpkClapPlugin::clapStopProcessing;
    plugin_.reset = &OpkClapPlugin::clapReset;
    plugin_.process = &OpkClapPlugin::clapProcess;
    plugin_.get_extension = &OpkClapPlugin::clapGetExtension;
    plugin_.on_main_thread = &OpkClapPlugin::clapOnMainThread;
}

OpkClapPlugin::~OpkClapPlugin() = default;

const clap_plugin_t* OpkClapPlugin::create(const clap_host_t* host,
                                           const clap_plugin_descriptor_t* descriptor,
                                           std::unique_ptr<opk::Plugin> plugin) noexcept
{
    auto* instance = new OpkClapPlugin(host, descriptor, std::move(plugin));
    return &instance->plugin_;
}

OpkClapPlugin* OpkClapPlugin::self(const clap_plugin_t* plugin) noexcept
{
    return plugin ? static_cast<OpkClapPlugin*>(plugin->plugin_data) : nullptr;
}

//------------------------------------------------------------------------
bool OpkClapPlugin::clapInit(const clap_plugin_t* plugin)
{
    auto* instance = self(plugin);
    if (!instance || !instance->impl_) return false;

    const opk::ParamRegistry& registry = instance->impl_->params();
    for (int i = 0; i < registry.size(); ++i) {
        const clap_id id = opk::paramWireId(registry.info(i).id);
        for (int b = 0; b < instance->bindingCount_; ++b) {
            if (instance->bindings_[static_cast<std::size_t>(b)].id == id) return false; // collision
        }
        instance->bindings_[static_cast<std::size_t>(instance->bindingCount_)] = ParamBinding{id, i};
        instance->idsByIndex_[static_cast<std::size_t>(i)] = id;
        ++instance->bindingCount_;
    }
    std::sort(instance->bindings_.begin(),
              instance->bindings_.begin() + instance->bindingCount_,
              [](const ParamBinding& a, const ParamBinding& b) { return a.id < b.id; });
    return true;
}

void OpkClapPlugin::clapDestroy(const clap_plugin_t* plugin)
{
    delete self(plugin);
}

bool OpkClapPlugin::clapActivate(const clap_plugin_t* plugin, double sampleRate,
                                 std::uint32_t minFrames, std::uint32_t maxFrames)
{
    auto* instance = self(plugin);
    if (!instance) return false;
    (void) minFrames;
    instance->sampleRate_ = sampleRate > 0.0 ? sampleRate : 44100.0;
    instance->maxFrames_ = maxFrames > 0 ? maxFrames : 512;
    instance->impl_->prepare(
        opk::PrepareContext{instance->sampleRate_, static_cast<int>(instance->maxFrames_)});
    instance->activated_ = true;
    return true;
}

void OpkClapPlugin::clapDeactivate(const clap_plugin_t* plugin)
{
    auto* instance = self(plugin);
    if (!instance) return;
    instance->impl_->reset();
    instance->activated_ = false;
}

bool OpkClapPlugin::clapStartProcessing(const clap_plugin_t* plugin)
{
    auto* instance = self(plugin);
    if (!instance) return false;
    instance->processing_ = true;
    return true;
}

void OpkClapPlugin::clapStopProcessing(const clap_plugin_t* plugin)
{
    auto* instance = self(plugin);
    if (instance) instance->processing_ = false;
}

void OpkClapPlugin::clapReset(const clap_plugin_t* plugin)
{
    auto* instance = self(plugin);
    if (instance) instance->impl_->reset();
}

void OpkClapPlugin::clapOnMainThread(const clap_plugin_t*) {}

//------------------------------------------------------------------------
clap_process_status OpkClapPlugin::clapProcess(const clap_plugin_t* plugin,
                                               const clap_process_t* process)
{
    auto* instance = self(plugin);
    if (!instance || !process) return CLAP_PROCESS_ERROR;

    instance->events_.clear();

    // 1. Host events: automation, notes, MIDI, transport.
    if (process->in_events) {
        const std::uint32_t count = process->in_events->size(process->in_events);
        for (std::uint32_t i = 0; i < count; ++i) {
            const clap_event_header_t* header = process->in_events->get(process->in_events, i);
            if (header && header->space_id == CLAP_CORE_EVENT_SPACE_ID) {
                instance->applyEvent(*header);
            }
        }
    }

    // 2. UI edits become host automation events (value / gesture begin/end).
    instance->drainUiEdits(process->out_events);

    // 3. Audio buffers, 32-bit float only.
    clap_audio_buffer_t* output =
        process->audio_outputs_count > 0 ? &process->audio_outputs[0] : nullptr;
    if (!output || !output->data32) return CLAP_PROCESS_ERROR;

    const clap_audio_buffer_t* input =
        process->audio_inputs_count > 0 ? &process->audio_inputs[0] : nullptr;
    const std::uint32_t frames = process->frames_count;

    for (std::uint32_t channel = 0; channel < output->channel_count; ++channel) {
        float* out = output->data32[channel];
        if (!out) continue;
        if (input && channel < input->channel_count && input->data32
            && input->data32[channel]) {
            if (input->data32[channel] != out) {
                std::memcpy(out, input->data32[channel], sizeof(float) * frames);
            }
        } else {
            std::memset(out, 0, sizeof(float) * frames);
        }
    }

    // 4. Process.
    opk::ProcessContext context;
    context.sampleRate = instance->sampleRate_; // CLAP passes it at activate time
    context.maxBlockSize = static_cast<int>(frames);
    context.samplePosition = instance->samplePosition_;
    context.processMode = opk::ProcessMode::Realtime;

    if (process->transport) {
        const clap_event_transport_t& transport = *process->transport;
        instance->transport_.playing = (transport.flags & CLAP_TRANSPORT_IS_PLAYING) != 0;
        instance->transport_.bpm = transport.tempo;
        instance->transport_.ppqPosition = static_cast<double>(transport.song_pos_beats)
                                          * kBeatTimeToQuarterNotes;
        instance->transport_.timeSigNumerator = transport.tsig_num;
        instance->transport_.timeSigDenominator = transport.tsig_denom;
    }
    context.transport = instance->transport_;

    instance->events_.sortBySampleOffset();
    const opk::AudioBlock audio{
        output->data32,
        static_cast<int>(output->channel_count),
        static_cast<int>(frames),
    };
    instance->impl_->process(context, audio, instance->events_.view());

    instance->samplePosition_ += frames;
    return CLAP_PROCESS_CONTINUE;
}

const void* OpkClapPlugin::clapGetExtension(const clap_plugin_t*, const char* id)
{
    if (!id) return nullptr;
    if (std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0) return &kAudioPorts;
    if (std::strcmp(id, CLAP_EXT_NOTE_PORTS) == 0) return &kNotePorts;
    if (std::strcmp(id, CLAP_EXT_PARAMS) == 0) return &kParams;
    if (std::strcmp(id, CLAP_EXT_STATE) == 0) return &kState;
    return nullptr; // GUI comes with the WebView slice
}

//------------------------------------------------------------------------
std::uint32_t OpkClapPlugin::audioPortsCount(const clap_plugin_t* plugin, bool isInput)
{
    const auto* instance = self(plugin);
    if (!instance) return 0;
    if (isInput) return instance->impl_->info().isInstrument ? 0 : 1;
    return 1;
}

bool OpkClapPlugin::audioPortsGet(const clap_plugin_t* plugin, std::uint32_t index,
                                  bool isInput, clap_audio_port_info_t* info)
{
    const auto* instance = self(plugin);
    if (!instance || !info || index != 0) return false;

    std::memset(info, 0, sizeof(*info));
    info->id = isInput ? 0 : 1;
    std::snprintf(info->name, sizeof(info->name), "%s", isInput ? "Stereo In" : "Stereo Out");
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = isInput ? 1 : 0;
    return true;
}

std::uint32_t OpkClapPlugin::notePortsCount(const clap_plugin_t*, bool isInput)
{
    return isInput ? 1 : 0;
}

bool OpkClapPlugin::notePortsGet(const clap_plugin_t*, std::uint32_t index, bool isInput,
                                 clap_note_port_info_t* info)
{
    if (!info || index != 0 || !isInput) return false;
    std::memset(info, 0, sizeof(*info));
    info->id = 0;
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
    info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    std::snprintf(info->name, sizeof(info->name), "%s", "Notes");
    return true;
}

//------------------------------------------------------------------------
opk::ParamIndex OpkClapPlugin::findParam(clap_id id) const noexcept
{
    int low = 0;
    int high = bindingCount_ - 1;
    while (low <= high) {
        const int mid = (low + high) / 2;
        const ParamBinding& binding = bindings_[static_cast<std::size_t>(mid)];
        if (binding.id == id) return binding.index;
        if (binding.id < id) {
            low = mid + 1;
        } else {
            high = mid - 1;
        }
    }
    return opk::kInvalidParam;
}

std::uint32_t OpkClapPlugin::paramsCount(const clap_plugin_t* plugin)
{
    const auto* instance = self(plugin);
    return instance ? static_cast<std::uint32_t>(instance->impl_->params().size()) : 0;
}

bool OpkClapPlugin::paramsInfo(const clap_plugin_t* plugin, std::uint32_t index,
                               clap_param_info_t* info)
{
    const auto* instance = self(plugin);
    if (!instance || !info || index >= static_cast<std::uint32_t>(instance->impl_->params().size())) {
        return false;
    }

    const opk::ParamInfo& meta =
        instance->impl_->params().info(static_cast<opk::ParamIndex>(index));
    std::memset(info, 0, sizeof(*info));
    info->id = opk::paramWireId(meta.id);
    if (meta.automatable) info->flags |= CLAP_PARAM_IS_AUTOMATABLE;
    if (meta.modulatable) info->flags |= CLAP_PARAM_IS_MODULATABLE;
    if (meta.kind != synth_foundation::ParamKind::Continuous) info->flags |= CLAP_PARAM_IS_STEPPED;
    if (meta.kind == synth_foundation::ParamKind::Choice) info->flags |= CLAP_PARAM_IS_ENUM;
    info->cookie = reinterpret_cast<void*>(static_cast<std::intptr_t>(index));
    std::snprintf(info->name, sizeof(info->name), "%.*s", static_cast<int>(meta.name.size()),
                  meta.name.data());
    std::snprintf(info->module, sizeof(info->module), "%s", "Main");
    info->min_value = meta.min;
    info->max_value = meta.max;
    info->default_value = meta.defaultValue;
    return true;
}

bool OpkClapPlugin::paramsValue(const clap_plugin_t* plugin, clap_id id, double* value)
{
    const auto* instance = self(plugin);
    if (!instance || !value) return false;
    const opk::ParamIndex index = instance->findParam(id);
    if (index == opk::kInvalidParam) return false;
    *value = instance->impl_->paramValue(index);
    return true;
}

bool OpkClapPlugin::paramsValueToText(const clap_plugin_t* plugin, clap_id id, double value,
                                      char* display, std::uint32_t size)
{
    const auto* instance = self(plugin);
    if (!instance || !display || size == 0) return false;
    const opk::ParamIndex index = instance->findParam(id);
    if (index == opk::kInvalidParam) return false;

    const opk::ParamInfo& meta = instance->impl_->params().info(index);
    if (meta.unit.empty()) {
        std::snprintf(display, size, "%.2f", value);
    } else {
        std::snprintf(display, size, "%.2f %.*s", value, static_cast<int>(meta.unit.size()),
                      meta.unit.data());
    }
    return true;
}

bool OpkClapPlugin::paramsTextToValue(const clap_plugin_t* plugin, clap_id id,
                                      const char* display, double* value)
{
    const auto* instance = self(plugin);
    if (!instance || !display || !value) return false;
    const opk::ParamIndex index = instance->findParam(id);
    if (index == opk::kInvalidParam) return false;

    char* end = nullptr;
    const double parsed = std::strtod(display, &end);
    if (end == display) return false;

    const opk::ParamInfo& meta = instance->impl_->params().info(index);
    *value = std::min<double>(meta.max, std::max<double>(meta.min, parsed));
    return true;
}

void OpkClapPlugin::paramsFlush(const clap_plugin_t* plugin, const clap_input_events_t* in,
                                const clap_output_events_t* out)
{
    auto* instance = self(plugin);
    if (!instance) return;

    if (in) {
        const std::uint32_t count = in->size(in);
        for (std::uint32_t i = 0; i < count; ++i) {
            const clap_event_header_t* header = in->get(in, i);
            if (!header || header->space_id != CLAP_CORE_EVENT_SPACE_ID) continue;
            if (header->type == CLAP_EVENT_PARAM_VALUE) {
                const auto* param = reinterpret_cast<const clap_event_param_value_t*>(header);
                const opk::ParamIndex index = instance->findParam(param->param_id);
                if (index != opk::kInvalidParam) {
                    instance->impl_->paramChanged(index, static_cast<float>(param->value));
                }
            }
        }
    }
    instance->drainUiEdits(out);
}

void OpkClapPlugin::drainUiEdits(const clap_output_events_t* out) noexcept
{
    if (!out) return;
    UiParamEdit edit;
    while (uiEdits_.pop(edit)) {
        if (edit.kind == 0) {
            clap_event_param_value_t event{};
            event.header.size = sizeof(event);
            event.header.time = 0;
            event.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            event.header.type = CLAP_EVENT_PARAM_VALUE;
            event.param_id = edit.id;
            event.note_id = -1;
            event.port_index = -1;
            event.channel = -1;
            event.key = -1;
            event.value = edit.value;
            out->try_push(out, &event.header);
        } else {
            clap_event_param_gesture_t event{};
            event.header.size = sizeof(event);
            event.header.time = 0;
            event.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            event.header.type = edit.kind == 1 ? CLAP_EVENT_PARAM_GESTURE_BEGIN
                                               : CLAP_EVENT_PARAM_GESTURE_END;
            event.param_id = edit.id;
            out->try_push(out, &event.header);
        }
    }
}

void OpkClapPlugin::notifyHostFlush() noexcept
{
    if (!host_ || !host_->get_extension) return;
    const auto* params = static_cast<const clap_host_params_t*>(
        host_->get_extension(host_, CLAP_EXT_PARAMS));
    if (params && params->request_flush) params->request_flush(host_);
}

void OpkClapPlugin::applyEvent(const clap_event_header_t& header) noexcept
{
    switch (header.type) {
        case CLAP_EVENT_NOTE_ON:
        case CLAP_EVENT_NOTE_OFF: {
            const auto* note = reinterpret_cast<const clap_event_note_t*>(&header);
            opk::Event event;
            event.type = header.type == CLAP_EVENT_NOTE_ON ? opk::EventType::NoteOn
                                                           : opk::EventType::NoteOff;
            event.sampleOffset = static_cast<std::int32_t>(header.time);
            event.note = static_cast<std::int16_t>(note->key);
            event.value = static_cast<float>(note->velocity);
            events_.add(event);
            break;
        }
        case CLAP_EVENT_PARAM_VALUE: {
            const auto* param = reinterpret_cast<const clap_event_param_value_t*>(&header);
            const opk::ParamIndex index = findParam(param->param_id);
            if (index == opk::kInvalidParam) break;
            opk::Event event;
            event.type = opk::EventType::ParamValue;
            event.sampleOffset = static_cast<std::int32_t>(header.time);
            event.param = index;
            event.value = impl_->params().normalise(index, static_cast<float>(param->value));
            events_.add(event);
            break;
        }
        case CLAP_EVENT_MIDI: {
            const auto* midi = reinterpret_cast<const clap_event_midi_t*>(&header);
            opk::Event event;
            event.type = opk::EventType::Midi;
            event.sampleOffset = static_cast<std::int32_t>(header.time);
            event.midi = {midi->data[0], midi->data[1], midi->data[2]};
            events_.add(event);
            break;
        }
        case CLAP_EVENT_TRANSPORT: {
            const auto* transport = reinterpret_cast<const clap_event_transport_t*>(&header);
            transport_.playing = (transport->flags & CLAP_TRANSPORT_IS_PLAYING) != 0;
            transport_.bpm = transport->tempo;
            transport_.ppqPosition =
                static_cast<double>(transport->song_pos_beats) * kBeatTimeToQuarterNotes;
            transport_.timeSigNumerator = transport->tsig_num;
            transport_.timeSigDenominator = transport->tsig_denom;
            break;
        }
        default:
            break;
    }
}

//------------------------------------------------------------------------
bool OpkClapPlugin::stateSave(const clap_plugin_t* plugin, const clap_ostream_t* stream)
{
    const auto* instance = self(plugin);
    if (!instance || !stream) return false;

    std::vector<std::byte> buffer(1u << 20);
    opk::StateWriter writer(buffer);
    instance->impl_->saveState(writer);
    if (!writer.finalize()) return false;

    const std::byte* data = buffer.data();
    std::size_t remaining = writer.bytesWritten();
    while (remaining > 0) {
        const std::int64_t written = stream->write(stream, data, remaining);
        if (written <= 0) return false;
        data += written;
        remaining -= static_cast<std::size_t>(written);
    }
    return true;
}

bool OpkClapPlugin::stateLoad(const clap_plugin_t* plugin, const clap_istream_t* stream)
{
    auto* instance = self(plugin);
    if (!instance || !stream) return false;

    std::vector<std::byte> bytes;
    std::array<std::byte, 4096> chunk{};
    for (;;) {
        const std::int64_t read = stream->read(stream, chunk.data(), chunk.size());
        if (read < 0) return false;
        if (read == 0) break;
        if (bytes.size() + static_cast<std::size_t>(read) > kMaxStateBytes) return false;
        bytes.insert(bytes.end(), chunk.begin(), chunk.begin() + read);
    }

    opk::StateReader reader{std::span<const std::byte>(bytes)};
    if (!reader.ok()) return false;
    return instance->impl_->loadState(reader);
}

//------------------------------------------------------------------------
const clap_plugin_audio_ports_t OpkClapPlugin::kAudioPorts = {
    &OpkClapPlugin::audioPortsCount,
    &OpkClapPlugin::audioPortsGet,
};

const clap_plugin_note_ports_t OpkClapPlugin::kNotePorts = {
    &OpkClapPlugin::notePortsCount,
    &OpkClapPlugin::notePortsGet,
};

const clap_plugin_params_t OpkClapPlugin::kParams = {
    &OpkClapPlugin::paramsCount,
    &OpkClapPlugin::paramsInfo,
    &OpkClapPlugin::paramsValue,
    &OpkClapPlugin::paramsValueToText,
    &OpkClapPlugin::paramsTextToValue,
    &OpkClapPlugin::paramsFlush,
};

const clap_plugin_state_t OpkClapPlugin::kState = {
    &OpkClapPlugin::stateSave,
    &OpkClapPlugin::stateLoad,
};

} // namespace opk::clap
