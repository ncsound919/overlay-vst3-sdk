// Headless CLAP host: loads a built .clap and exercises the ABI.
//
//   opk_clap_smoke <path-to-plugin.clap>
//
// Checks the entry/factory, descriptor, init, audio and note ports, parameter
// extension, state save/load round trip, activation, process with note and
// automation events, and teardown.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "clap/clap.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
using Module = HMODULE;
static Module openModule(const char* path)
{
    return LoadLibraryA(path);
}
static void* moduleSymbol(Module module, const char* name)
{
    return reinterpret_cast<void*>(GetProcAddress(module, name));
}
static void closeModule(Module module)
{
    FreeLibrary(module);
}
#else
#include <dlfcn.h>
using Module = void*;
static Module openModule(const char* path)
{
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
}
static void* moduleSymbol(Module module, const char* name)
{
    return dlsym(module, name);
}
static void closeModule(Module module)
{
    dlclose(module);
}
#endif

namespace {

int g_failures = 0;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #condition); \
            ++g_failures; \
        } \
    } while (0)

// ------------------------------------------------------------------- host --

struct HostState {
    clap_host_t host {};
};

const void* CLAP_ABI hostGetExtension(const clap_host_t*, const char*)
{
    return nullptr;
}
void CLAP_ABI hostRequestRestart(const clap_host_t*) {}
void CLAP_ABI hostRequestProcess(const clap_host_t*) {}
void CLAP_ABI hostRequestCallback(const clap_host_t*) {}

void initHost(HostState& state)
{
    state.host.clap_version = CLAP_VERSION_INIT;
    state.host.host_data = &state;
    state.host.name = "OPK smoke host";
    state.host.vendor = "Overlay";
    state.host.url = "";
    state.host.version = "0.1";
    state.host.get_extension = &hostGetExtension;
    state.host.request_restart = &hostRequestRestart;
    state.host.request_process = &hostRequestProcess;
    state.host.request_callback = &hostRequestCallback;
}

// ------------------------------------------------------------ event lists --

struct EventStore {
    std::vector<clap_event_note_t> notes;
    std::vector<clap_event_param_value_t> params;
    std::vector<const clap_event_header_t*> order;
};

std::uint32_t CLAP_ABI inputSize(const clap_input_events_t* list)
{
    return static_cast<std::uint32_t>(
        static_cast<EventStore*>(list->ctx)->order.size());
}

const clap_event_header_t* CLAP_ABI inputGet(const clap_input_events_t* list, std::uint32_t index)
{
    auto* store = static_cast<EventStore*>(list->ctx);
    return index < store->order.size() ? store->order[index] : nullptr;
}

struct OutputStore {
    int pushed = 0;
    double lastParamValue = 0.0;
};

bool CLAP_ABI outputPush(const clap_output_events_t* list, const clap_event_header_t* event)
{
    auto* store = static_cast<OutputStore*>(list->ctx);
    ++store->pushed;
    if (event->type == CLAP_EVENT_PARAM_VALUE) {
        store->lastParamValue =
            reinterpret_cast<const clap_event_param_value_t*>(event)->value;
    }
    return true;
}

// ------------------------------------------------------------ byte streams --

struct OutputStream {
    std::vector<char> bytes;
};

std::int64_t CLAP_ABI streamWrite(const clap_ostream_t* stream, const void* buffer,
                                 std::uint64_t size)
{
    auto* out = static_cast<OutputStream*>(stream->ctx);
    const auto* data = static_cast<const char*>(buffer);
    out->bytes.insert(out->bytes.end(), data, data + size);
    return static_cast<std::int64_t>(size);
}

struct InputStream {
    std::vector<char> bytes;
    std::size_t position = 0;
};

std::int64_t CLAP_ABI streamRead(const clap_istream_t* stream, void* buffer, std::uint64_t size)
{
    auto* in = static_cast<InputStream*>(stream->ctx);
    const std::size_t remaining = in->bytes.size() - in->position;
    const std::size_t count = remaining < size ? remaining : static_cast<std::size_t>(size);
    std::memcpy(buffer, in->bytes.data() + in->position, count);
    in->position += count;
    return static_cast<std::int64_t>(count);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::printf("usage: opk_clap_smoke <plugin.clap>\n");
        return 2;
    }
    const char* path = argv[1];

    Module module = openModule(path);
    CHECK(module != nullptr);
    if (!module) return 1;

    auto* entry = static_cast<const clap_plugin_entry_t*>(moduleSymbol(module, "clap_entry"));
    CHECK(entry != nullptr);
    if (!entry) {
        closeModule(module);
        return 1;
    }

    CHECK(entry->init(path));
    const auto* factory = static_cast<const clap_plugin_factory_t*>(
        entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    CHECK(factory != nullptr);

    if (factory) {
        CHECK(factory->get_plugin_count(factory) >= 1);
        const clap_plugin_descriptor_t* descriptor = factory->get_plugin_descriptor(factory, 0);
        CHECK(descriptor != nullptr);
        CHECK(descriptor && std::strstr(descriptor->id, "hello-analog") != nullptr);

        HostState hostState;
        initHost(hostState);
        const clap_plugin_t* plugin = factory->create_plugin(factory, &hostState.host, descriptor->id);
        CHECK(plugin != nullptr);

        if (plugin) {
            CHECK(plugin->init(plugin));

            const auto* audioPorts = static_cast<const clap_plugin_audio_ports_t*>(
                plugin->get_extension(plugin, CLAP_EXT_AUDIO_PORTS));
            CHECK(audioPorts != nullptr);
            if (audioPorts) {
                // Hello Analog declares main + sidechain inputs, one output.
                CHECK(audioPorts->count(plugin, true) == 2);
                CHECK(audioPorts->count(plugin, false) == 1);
                clap_audio_port_info_t info {};
                CHECK(audioPorts->get(plugin, 0, false, &info));
                CHECK(info.channel_count == 2);
                CHECK((info.flags & CLAP_AUDIO_PORT_IS_MAIN) != 0);
                CHECK(audioPorts->get(plugin, 0, true, &info));
                CHECK((info.flags & CLAP_AUDIO_PORT_IS_MAIN) != 0);
                CHECK(info.in_place_pair != CLAP_INVALID_ID);
                CHECK(audioPorts->get(plugin, 1, true, &info));
                CHECK((info.flags & CLAP_AUDIO_PORT_IS_MAIN) == 0);
                CHECK(info.in_place_pair == CLAP_INVALID_ID);
            }

            const auto* notePorts = static_cast<const clap_plugin_note_ports_t*>(
                plugin->get_extension(plugin, CLAP_EXT_NOTE_PORTS));
            CHECK(notePorts != nullptr);

            const auto* params = static_cast<const clap_plugin_params_t*>(
                plugin->get_extension(plugin, CLAP_EXT_PARAMS));
            CHECK(params != nullptr);
            std::uint32_t paramCount = 0;
            clap_id firstId = 0;
            if (params) {
                paramCount = params->count(plugin);
                CHECK(paramCount >= 1);
                clap_param_info_t info {};
                CHECK(params->get_info(plugin, 0, &info));
                firstId = info.id;
                CHECK(info.max_value > info.min_value);
                double value = 0.0;
                CHECK(params->get_value(plugin, firstId, &value));
                char text[64] = {};
                CHECK(params->value_to_text(plugin, firstId, value, text, sizeof(text)));
                double parsed = 0.0;
                CHECK(params->text_to_value(plugin, firstId, text, &parsed));
            }

            const auto* state = static_cast<const clap_plugin_state_t*>(
                plugin->get_extension(plugin, CLAP_EXT_STATE));
            CHECK(state != nullptr);

            CHECK(plugin->activate(plugin, 48000.0, 1, 512));
            CHECK(plugin->start_processing(plugin));

            if (state) {
                OutputStream saved;
                clap_ostream_t outStream { &saved, &streamWrite };
                CHECK(state->save(plugin, &outStream));
                CHECK(!saved.bytes.empty());

                InputStream loaded { saved.bytes, 0 };
                clap_istream_t inStream { &loaded, &streamRead };
                CHECK(state->load(plugin, &inStream));
            }

            constexpr std::uint32_t kFrames = 512;
            std::vector<float> inL(kFrames), inR(kFrames), outL(kFrames), outR(kFrames);
            for (std::uint32_t i = 0; i < kFrames; ++i) {
                const float sample = 0.25f * std::sin(0.05f * static_cast<float>(i));
                inL[i] = sample;
                inR[i] = sample * 0.5f;
            }
            float* inChannels[2] = { inL.data(), inR.data() };
            float* outChannels[2] = { outL.data(), outR.data() };
            clap_audio_buffer_t audioIn { inChannels, nullptr, 2, 0, 0 };
            clap_audio_buffer_t audioOut { outChannels, nullptr, 2, 0, 0 };

            EventStore eventStore;
            clap_event_note_t noteOn {};
            noteOn.header.size = sizeof(noteOn);
            noteOn.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            noteOn.header.type = CLAP_EVENT_NOTE_ON;
            noteOn.header.time = 0;
            noteOn.note_id = -1;
            noteOn.port_index = 0;
            noteOn.channel = 0;
            noteOn.key = 60;
            noteOn.velocity = 0.8;

            clap_event_param_value_t paramEvent {};
            paramEvent.header.size = sizeof(paramEvent);
            paramEvent.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            paramEvent.header.type = CLAP_EVENT_PARAM_VALUE;
            paramEvent.header.time = 64;
            paramEvent.param_id = firstId;
            paramEvent.note_id = -1;
            paramEvent.port_index = -1;
            paramEvent.channel = -1;
            paramEvent.key = -1;
            paramEvent.value = 0.5;

            clap_event_note_t noteOff = noteOn;
            noteOff.header.type = CLAP_EVENT_NOTE_OFF;
            noteOff.header.time = 256;

            eventStore.notes = { noteOn, noteOff };
            eventStore.params = { paramEvent };
            eventStore.order = {
                &eventStore.notes[0].header,
                &eventStore.params[0].header,
                &eventStore.notes[1].header,
            };
            clap_input_events_t inEvents { &eventStore, &inputSize, &inputGet };

            OutputStore outputStore;
            clap_output_events_t outEvents { &outputStore, &outputPush };

            clap_process_t process {};
            process.frames_count = kFrames;
            process.audio_inputs = &audioIn;
            process.audio_outputs = &audioOut;
            process.audio_inputs_count = 1;
            process.audio_outputs_count = 1;
            process.in_events = &inEvents;
            process.out_events = &outEvents;

            const clap_process_status status = plugin->process(plugin, &process);
            CHECK(status == CLAP_PROCESS_CONTINUE);

            bool finite = true;
            float peak = 0.0f;
            for (std::uint32_t i = 0; i < kFrames; ++i) {
                finite = finite && std::isfinite(outL[i]) && std::isfinite(outR[i]);
                peak = std::max(peak, std::fabs(outL[i]));
            }
            CHECK(finite);
            CHECK(peak > 0.0f);
            CHECK(peak < 8.0f);

            // UI-style parameter edit: value reaches the host as an output event.
            if (params) {
                clap_output_events_t flushOut { &outputStore, &outputPush };
                params->flush(plugin, nullptr, &flushOut);
            }

            plugin->stop_processing(plugin);
            plugin->deactivate(plugin);
            plugin->destroy(plugin);
        }
    }

    entry->deinit();
    closeModule(module);

    if (g_failures) {
        std::printf("opk_clap_smoke: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("opk_clap_smoke: ok\n");
    return 0;
}
