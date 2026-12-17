#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "opk/events.h"
#include "opk/meters.h"
#include "opk/modulation.h"
#include "opk/params.h"
#include "opk/process.h"
#include "opk/rt/realtime.h"
#include "opk/state.h"

namespace opk {

class ResponseCurve;
class Scope;

struct PluginInfo {
    std::string_view name;
    std::string_view vendor;
    std::string_view version;
    std::uint32_t uniqueId = 0;
    bool isInstrument = false;
};

// What a plugin author implements. The format adapter owns everything
// host-specific (VST3 interfaces, parameter queues, UI window plumbing).
//
// Threading contract:
//   prepare/reset/paramChanged/loadState  - message thread, audio suspended
//   process                               - audio thread, real-time
//   params()                              - setup, then read-only on audio
class Plugin {
  public:
    virtual ~Plugin() = default;

    virtual const PluginInfo& info() const noexcept = 0;

    // Registered once during construction. Never mutate from the audio thread.
    virtual ParamRegistry& params() noexcept = 0;

    // Meter transport: the audio thread publishes, the UI reads.
    virtual MeterRegistry& meters() noexcept = 0;

    // Optional waveform scope for UI visualisers. Null means none.
    virtual Scope* scope() noexcept { return nullptr; }

    // Optional frequency-response curve for the response visualiser.
    virtual ResponseCurve* response() noexcept { return nullptr; }

    virtual void prepare(const PrepareContext& context) = 0;
    virtual void reset() = 0;

    // Host-visible audio buses. 0 means the adapter's default: one stereo main
    // input (effects only) plus one stereo main output. A plugin with a
    // sidechain or extra outputs returns its full bus list and handles them in
    // processBuses(). Setup only, never called on the audio thread.
    virtual int numBuses() const noexcept { return 0; }
    virtual BusInfo busInfo(int index) const noexcept {
        (void)index;
        return {};
    }

    // Processing latency in samples (host PDC). The adapter reports it to the
    // host; keep it constant for a given configuration when possible.
    virtual int latencySamples() const { return 0; }

    // Real-time path: no allocation, locks, logging, I/O or UI calls.
    // OPK_NONBLOCKING lets RealtimeSanitizer verify that contract at runtime.
    OPK_NONBLOCKING virtual void process(const ProcessContext& context, const AudioBlock& audio,
                                         std::span<const Event> events) noexcept = 0;

    // Multi-bus entry point used by the adapters. The default forwards the main
    // output block to process(); a plugin with a sidechain overrides it and
    // reads buses.inputs beyond index 0. Same real-time contract as process().
    OPK_NONBLOCKING virtual void processBuses(const ProcessContext& context,
                                             const AudioBuses& buses,
                                             std::span<const Event> events) noexcept {
        process(context, buses.outputs.empty() ? AudioBlock{} : buses.outputs[0], events);
    }

    // Host automation or preset changed a parameter. plainValue is in the
    // parameter's own units. Called on the message thread; store into atomics.
    virtual void paramChanged(ParamIndex index, float plainValue) noexcept {
        (void)index;
        (void)plainValue;
    }

    // Optional modulation matrix. The adapter ticks it once per block and
    // folds its offsets into normalised parameter events. Null = no modulation.
    virtual ModMatrix* modulation() noexcept { return nullptr; }

    // Current plain value of a parameter. The adapter reads this after state
    // load to resynchronise the host's parameter values.
    virtual float paramValue(ParamIndex index) const noexcept = 0;

    // Versioned chunk for the host. The header carries the version and CRC.
    virtual void saveState(StateWriter& writer) const { (void)writer; }
    virtual bool loadState(StateReader& reader) {
        (void)reader;
        return true;
    }

    // Optional host-visible programs (presets). The adapter shows them in the
    // UI; 0 programs hides the selector. Message thread.
    virtual int numPrograms() const { return 0; }
    virtual const char* programName(int index) const {
        (void)index;
        return nullptr;
    }
    virtual int currentProgram() const { return 0; }
    virtual void setProgram(int index) { (void)index; }

    // Optional plugin-specific UI state as a JSON object. Sent with the UI
    // init message and refreshed after every UI action. Message thread.
    virtual std::string uiStateJson() { return {}; }
    // Optional UI action from the web UI (button, file chooser result).
    // payload carries the action data - for a file action, the chosen path
    // (empty when the chooser was cancelled). Return the refreshed
    // uiStateJson(), or an empty string for nothing. Message thread.
    virtual std::string uiAction(std::string_view actionId, std::string_view payload) {
        (void)actionId;
        (void)payload;
        return {};
    }
};

// Fold the plugin's modulation matrix into parameter events for one block.
// Adapters call this once per process() before dispatching events. RT-safe;
// does nothing when the plugin has no modulation matrix.
void applyModulation(Plugin& plugin, EventList& events, int frames,
                     double sampleRate) noexcept;

} // namespace opk
