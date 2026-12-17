#include "OpkClapPlugin.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vector>

#include <nlohmann/json.hpp>

#include "opk/meters.h"
#include "opk/params.h"
#include "opk/response.h"
#include "opk/scope.h"
#include "opk/state.h"

#if defined(OPK_CLAP_GUI)
#include "WebView2Host.h"
#endif

namespace opk::clap {
namespace {

constexpr std::size_t kMaxStateBytes = 8u << 20;
constexpr double kBeatTimeToQuarterNotes = 1.0 / 4294967296.0; // 2^32 fixed point
// Host ports handled per direction in one process call (main + aux buses).
constexpr std::uint32_t kMaxHostBuses = 8;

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

    for (int i = 0; i < registry.size(); ++i) {
        instance->uiValues_[static_cast<std::size_t>(i)].store(
            registry.normalise(i, registry.info(i).defaultValue), std::memory_order_relaxed);
    }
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

    // 1b. Notes from the on-screen keyboard, queued by the UI thread.
    opk::Event uiNote;
    while (instance->uiNotes_.pop(uiNote)) instance->events_.add(uiNote);

    // 2. UI edits become host automation events (value / gesture begin/end).
    instance->drainUiEdits(process->out_events);

    // 3. Audio buffers: one block per active port, outputs seeded from the
    // matching input (in-place contract).
    const std::uint32_t frames = process->frames_count;
    const std::uint32_t inputCount = process->audio_inputs_count;
    const std::uint32_t outputCount = process->audio_outputs_count;
    if (outputCount == 0 || !process->audio_outputs[0].data32) return CLAP_PROCESS_ERROR;
    if (inputCount + outputCount > kMaxHostBuses) return CLAP_PROCESS_ERROR;

    std::array<opk::AudioBlock, kMaxHostBuses> inputBlocks{};
    std::array<opk::AudioBlock, kMaxHostBuses> outputBlocks{};
    for (std::uint32_t i = 0; i < inputCount; ++i) {
        const clap_audio_buffer_t& buffer = process->audio_inputs[i];
        inputBlocks[i] = opk::AudioBlock{buffer.data32,
                                        static_cast<int>(buffer.channel_count),
                                        static_cast<int>(frames)};
    }
    for (std::uint32_t o = 0; o < outputCount; ++o) {
        const clap_audio_buffer_t& buffer = process->audio_outputs[o];
        float** out = buffer.data32;
        outputBlocks[o] = opk::AudioBlock{out, static_cast<int>(buffer.channel_count),
                                         static_cast<int>(frames)};
        if (!out) continue;
        const clap_audio_buffer_t* source = o < inputCount ? &process->audio_inputs[o] : nullptr;
        for (std::uint32_t channel = 0; channel < buffer.channel_count; ++channel) {
            float* dst = out[channel];
            if (!dst) continue;
            if (source && channel < source->channel_count && source->data32 &&
                source->data32[channel]) {
                if (source->data32[channel] != dst) {
                    std::memcpy(dst, source->data32[channel], sizeof(float) * frames);
                }
            } else {
                std::memset(dst, 0, sizeof(float) * frames);
            }
        }
    }
    if (!outputBlocks[0].channels) return CLAP_PROCESS_ERROR;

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

    opk::applyModulation(*instance->impl_, instance->events_,
                         static_cast<int>(process->frames_count), instance->sampleRate_);
    instance->events_.sortBySampleOffset();
    const opk::AudioBuses buses{
        {inputBlocks.data(), static_cast<std::size_t>(inputCount)},
        {outputBlocks.data(), static_cast<std::size_t>(outputCount)}};
    instance->impl_->processBuses(context, buses, instance->events_.view());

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
    if (std::strcmp(id, CLAP_EXT_GUI) == 0) return &kGui;
    return nullptr;
}

//------------------------------------------------------------------------
std::uint32_t OpkClapPlugin::audioPortsCount(const clap_plugin_t* plugin, bool isInput)
{
    const auto* instance = self(plugin);
    if (!instance) return 0;
    const int buses = instance->impl_->numBuses();
    if (buses > 0) {
        std::uint32_t count = 0;
        for (int i = 0; i < buses; ++i) {
            const opk::BusInfo bus = instance->impl_->busInfo(i);
            if ((bus.direction == opk::BusDirection::Input) == isInput) ++count;
        }
        return count;
    }
    if (isInput) return instance->impl_->info().isInstrument ? 0 : 1;
    return 1;
}

bool OpkClapPlugin::audioPortsGet(const clap_plugin_t* plugin, std::uint32_t index,
                                  bool isInput, clap_audio_port_info_t* info)
{
    const auto* instance = self(plugin);
    if (!instance || !info) return false;

    std::memset(info, 0, sizeof(*info));
    const int buses = instance->impl_->numBuses();
    if (buses == 0) {
        if (index != 0) return false;
        info->id = isInput ? 0 : 1;
        std::snprintf(info->name, sizeof(info->name), "%s", isInput ? "Stereo In" : "Stereo Out");
        info->flags = CLAP_AUDIO_PORT_IS_MAIN;
        info->channel_count = 2;
        info->port_type = CLAP_PORT_STEREO;
        info->in_place_pair = isInput ? 1 : 0;
        return true;
    }

    // The index-th declared bus in this direction, addressed by its position in
    // the global bus list so ids stay unique across directions.
    int found = -1;
    std::uint32_t seen = 0;
    for (int i = 0; i < buses; ++i) {
        const opk::BusInfo bus = instance->impl_->busInfo(i);
        if ((bus.direction == opk::BusDirection::Input) != isInput) continue;
        if (seen == index) {
            found = i;
            break;
        }
        ++seen;
    }
    if (found < 0) return false;

    const opk::BusInfo bus = instance->impl_->busInfo(found);
    info->id = static_cast<std::uint32_t>(found + 1);
    std::snprintf(info->name, sizeof(info->name), "%.*s", static_cast<int>(bus.name.size()),
                  bus.name.data());
    if (bus.kind == opk::BusKind::Main) info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = static_cast<std::uint32_t>(bus.maxChannels);
    info->port_type = bus.maxChannels >= 2 ? CLAP_PORT_STEREO : CLAP_PORT_MONO;
    info->in_place_pair = CLAP_INVALID_ID;
    if (bus.kind == opk::BusKind::Main) {
        for (int i = 0; i < buses; ++i) {
            const opk::BusInfo other = instance->impl_->busInfo(i);
            if (other.kind == opk::BusKind::Main && other.direction != bus.direction) {
                info->in_place_pair = static_cast<std::uint32_t>(i + 1);
                break;
            }
        }
    }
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
    meta.formatValue(static_cast<float>(value), display, size);
    return true;
}

bool OpkClapPlugin::paramsTextToValue(const clap_plugin_t* plugin, clap_id id,
                                      const char* display, double* value)
{
    const auto* instance = self(plugin);
    if (!instance || !display || !value) return false;
    const opk::ParamIndex index = instance->findParam(id);
    if (index == opk::kInvalidParam) return false;

    const opk::ParamInfo& meta = instance->impl_->params().info(index);
    float parsed = 0.0f;
    if (!meta.parseValue(display, parsed)) return false;
    *value = parsed;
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
            event.channel = static_cast<std::uint8_t>(note->channel & 0x0F);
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
            markUiParamChange(index, event.value);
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
// opk::UiHost: the WebView bridge
//------------------------------------------------------------------------
void OpkClapPlugin::markUiParamChange(opk::ParamIndex index, float normalized) noexcept
{
    if (index < 0 || index >= bindingCount_) return;
    uiValues_[static_cast<std::size_t>(index)].store(normalized, std::memory_order_relaxed);
    uiDirty_[static_cast<std::size_t>(index) / 32].fetch_or(
        1u << (static_cast<unsigned>(index) % 32), std::memory_order_relaxed);
}

std::string OpkClapPlugin::uiInitMessage() const
{
    const opk::ParamRegistry& registry = impl_->params();

    nlohmann::json message;
    message["type"] = "init";
    message["pluginId"] = impl_->info().uniqueId;
    message["stateVersion"] = 1;

    auto params = nlohmann::json::array();
    for (int i = 0; i < registry.size(); ++i) {
        const opk::ParamInfo& meta = registry.info(i);
        const float value = impl_->paramValue(i);
        params.push_back({
            {"id", std::string(meta.id)},
            {"name", std::string(meta.name)},
            {"unit", std::string(meta.unit)},
            {"min", meta.min},
            {"max", meta.max},
            {"default", meta.defaultValue},
            {"value", value},
            {"normalized", registry.normalise(i, value)},
        });
    }
    message["params"] = std::move(params);

    auto meters = nlohmann::json::array();
    const opk::MeterRegistry& meterRegistry = impl_->meters();
    for (int i = 0; i < meterRegistry.size(); ++i) {
        const opk::MeterInfo& meta = meterRegistry.info(i);
        meters.push_back({
            {"id", std::string(meta.id)},
            {"name", std::string(meta.name)},
            {"unit", std::string(meta.unit)},
            {"min", meta.min},
            {"max", meta.max},
        });
    }
    message["meters"] = std::move(meters);
    return message.dump();
}

std::string OpkClapPlugin::uiTickMessage()
{
    nlohmann::json message;
    message["type"] = "meters";

    auto values = nlohmann::json::object();
    const opk::MeterRegistry& meters = impl_->meters();
    for (int i = 0; i < meters.size(); ++i) {
        values[std::string(meters.info(i).id)] = meters.value(i);
    }
    message["values"] = std::move(values);

    // Host automation since the last tick.
    auto changed = nlohmann::json::array();
    for (std::size_t word = 0; word < uiDirty_.size(); ++word) {
        std::uint32_t bits = uiDirty_[word].exchange(0, std::memory_order_relaxed);
        while (bits != 0) {
            const unsigned bit = std::countr_zero(bits);
            bits &= bits - 1;
            const opk::ParamIndex index = static_cast<opk::ParamIndex>(word * 32 + bit);
            if (index >= bindingCount_) continue;
            changed.push_back({
                {"id", std::string(impl_->params().info(index).id)},
                {"normalized",
                 uiValues_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed)},
                {"value", impl_->paramValue(index)},
            });
        }
    }
    message["changed"] = std::move(changed);

    constexpr int kScopeFrames = 256;
    if (opk::Scope* scope = impl_->scope()) {
        std::array<float, kScopeFrames * 2> frames {};
        const int count = scope->read(frames.data(), kScopeFrames);
        auto data = nlohmann::json::array();
        for (int i = 0; i < count * 2; ++i) {
            data.push_back(std::round(frames[static_cast<std::size_t>(i)] * 1000.0f) / 1000.0f);
        }
        message["scope"] = { { "frames", count }, { "data", std::move(data) } };
    }

    if (opk::ResponseCurve* response = impl_->response()) {
        auto points = nlohmann::json::array();
        for (int i = 0; i < response->pointCount(); ++i) {
            points.push_back({
                std::round(response->frequency(i) * 10.0f) / 10.0f,
                std::round(response->gainDb(i) * 10.0f) / 10.0f,
            });
        }
        message["response"] = { { "points", std::move(points) } };
    }
    return message.dump();
}

void OpkClapPlugin::uiParamBegin(std::string_view paramId)
{
    const opk::ParamIndex index = impl_->params().find(paramId);
    if (index == opk::kInvalidParam) return;
    UiParamEdit edit;
    edit.id = idsByIndex_[static_cast<std::size_t>(index)];
    edit.kind = 1;
    uiEdits_.push(edit);
    notifyHostFlush();
}

void OpkClapPlugin::uiParamSet(std::string_view paramId, float normalizedValue)
{
    const opk::ParamIndex index = impl_->params().find(paramId);
    if (index == opk::kInvalidParam) return;
    const float plain = impl_->params().denormalise(index, normalizedValue);
    impl_->paramChanged(index, plain);
    markUiParamChange(index, normalizedValue);

    UiParamEdit edit;
    edit.id = idsByIndex_[static_cast<std::size_t>(index)];
    edit.value = plain;
    edit.kind = 0;
    uiEdits_.push(edit);
    notifyHostFlush();
}

void OpkClapPlugin::uiParamEnd(std::string_view paramId)
{
    const opk::ParamIndex index = impl_->params().find(paramId);
    if (index == opk::kInvalidParam) return;
    UiParamEdit edit;
    edit.id = idsByIndex_[static_cast<std::size_t>(index)];
    edit.kind = 2;
    uiEdits_.push(edit);
    notifyHostFlush();
}

void OpkClapPlugin::uiNoteOn(int note, float velocity)
{
    opk::Event event;
    event.type = opk::EventType::NoteOn;
    event.note = static_cast<std::int16_t>(note);
    event.value = velocity;
    uiNotes_.push(event);
}

void OpkClapPlugin::uiNoteOff(int note)
{
    opk::Event event;
    event.type = opk::EventType::NoteOff;
    event.note = static_cast<std::int16_t>(note);
    uiNotes_.push(event);
}

void OpkClapPlugin::uiAction(std::string_view actionId, std::string_view payload, bool wantsFile)
{
    // File choosers are adapter-specific (the VST3 adapter implements one).
    (void)actionId;
    (void)payload;
    (void)wantsFile;
}

bool OpkClapPlugin::uiCustomProtocol() const
{
    return impl_ && impl_->uiUsesCustomProtocol();
}

bool OpkClapPlugin::uiHandleRawMessage(std::string_view json)
{
    return impl_ && impl_->uiHandleRawMessage(json);
}

void OpkClapPlugin::uiPumpRawMessages(std::vector<std::string>& out)
{
    if (impl_) impl_->uiPumpRawMessages(out);
}

//------------------------------------------------------------------------
// GUI: WebView2 on Windows
//------------------------------------------------------------------------
bool OpkClapPlugin::guiIsApiSupported(const clap_plugin_t*, const char* api, bool isFloating)
{
#if defined(OPK_CLAP_GUI)
    return !isFloating && api && std::strcmp(api, CLAP_WINDOW_API_WIN32) == 0;
#else
    (void)api;
    (void)isFloating;
    return false;
#endif
}

bool OpkClapPlugin::guiGetPreferredApi(const clap_plugin_t*, const char** api, bool* isFloating)
{
#if defined(OPK_CLAP_GUI)
    if (api) *api = CLAP_WINDOW_API_WIN32;
    if (isFloating) *isFloating = false;
    return true;
#else
    (void)api;
    (void)isFloating;
    return false;
#endif
}

bool OpkClapPlugin::guiCreate(const clap_plugin_t* plugin, const char* api, bool isFloating)
{
    auto* instance = self(plugin);
    if (!instance || !guiIsApiSupported(plugin, api, isFloating)) return false;
#if defined(OPK_CLAP_GUI)
    if (!instance->gui_) instance->gui_ = std::make_unique<opk::win::WebView2Host>(instance);
    return true;
#else
    return false;
#endif
}

void OpkClapPlugin::guiDestroy(const clap_plugin_t* plugin)
{
    auto* instance = self(plugin);
    if (!instance) return;
#if defined(OPK_CLAP_GUI)
    instance->gui_.reset();
#endif
}

bool OpkClapPlugin::guiSetScale(const clap_plugin_t* plugin, double scale)
{
    auto* instance = self(plugin);
    if (!instance) return false;
    // WebView2 follows the OS DPI itself; remember the value for hosts that ask.
    instance->guiScale_ = scale;
    return true;
}

bool OpkClapPlugin::guiGetSize(const clap_plugin_t* plugin, std::uint32_t* width,
                               std::uint32_t* height)
{
    auto* instance = self(plugin);
    if (!instance || !width || !height) return false;
    *width = instance->guiWidth_;
    *height = instance->guiHeight_;
    return true;
}

bool OpkClapPlugin::guiCanResize(const clap_plugin_t*)
{
    return true;
}

bool OpkClapPlugin::guiGetResizeHints(const clap_plugin_t*, clap_gui_resize_hints_t* hints)
{
    if (!hints) return false;
    hints->can_resize_horizontally = true;
    hints->can_resize_vertically = true;
    hints->preserve_aspect_ratio = false;
    hints->aspect_ratio_width = 0;
    hints->aspect_ratio_height = 0;
    return true;
}

bool OpkClapPlugin::guiAdjustSize(const clap_plugin_t*, std::uint32_t* width,
                                  std::uint32_t* height)
{
    if (!width || !height) return false;
    *width = std::clamp<std::uint32_t>(*width, 320, 3840);
    *height = std::clamp<std::uint32_t>(*height, 240, 2160);
    return true;
}

bool OpkClapPlugin::guiSetSize(const clap_plugin_t* plugin, std::uint32_t width,
                               std::uint32_t height)
{
    auto* instance = self(plugin);
    if (!instance) return false;
    instance->guiWidth_ = width;
    instance->guiHeight_ = height;
#if defined(OPK_CLAP_GUI)
    if (instance->gui_) instance->gui_->resize(static_cast<int>(width), static_cast<int>(height));
#endif
    return true;
}

bool OpkClapPlugin::guiSetParent(const clap_plugin_t* plugin, const clap_window_t* window)
{
    auto* instance = self(plugin);
    if (!instance || !window) return false;
#if defined(OPK_CLAP_GUI)
    if (!window->api || std::strcmp(window->api, CLAP_WINDOW_API_WIN32) != 0) return false;
    if (!instance->gui_) return false;
    return instance->gui_->attach(static_cast<HWND>(window->win32),
                                 static_cast<int>(instance->guiWidth_),
                                 static_cast<int>(instance->guiHeight_));
#else
    (void)window;
    return false;
#endif
}

bool OpkClapPlugin::guiSetTransient(const clap_plugin_t*, const clap_window_t*)
{
    return false;
}

void OpkClapPlugin::guiSuggestTitle(const clap_plugin_t*, const char*) {}

bool OpkClapPlugin::guiShow(const clap_plugin_t* plugin)
{
    auto* instance = self(plugin);
    if (!instance) return false;
#if defined(OPK_CLAP_GUI)
    if (!instance->gui_) return false;
    instance->gui_->setVisible(true);
    return true;
#else
    return false;
#endif
}

bool OpkClapPlugin::guiHide(const clap_plugin_t* plugin)
{
    auto* instance = self(plugin);
    if (!instance) return false;
#if defined(OPK_CLAP_GUI)
    if (!instance->gui_) return false;
    instance->gui_->setVisible(false);
    return true;
#else
    return false;
#endif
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

const clap_plugin_gui_t OpkClapPlugin::kGui = {
    &OpkClapPlugin::guiIsApiSupported,
    &OpkClapPlugin::guiGetPreferredApi,
    &OpkClapPlugin::guiCreate,
    &OpkClapPlugin::guiDestroy,
    &OpkClapPlugin::guiSetScale,
    &OpkClapPlugin::guiGetSize,
    &OpkClapPlugin::guiCanResize,
    &OpkClapPlugin::guiGetResizeHints,
    &OpkClapPlugin::guiAdjustSize,
    &OpkClapPlugin::guiSetSize,
    &OpkClapPlugin::guiSetParent,
    &OpkClapPlugin::guiSetTransient,
    &OpkClapPlugin::guiSuggestTitle,
    &OpkClapPlugin::guiShow,
    &OpkClapPlugin::guiHide,
};

} // namespace opk::clap
