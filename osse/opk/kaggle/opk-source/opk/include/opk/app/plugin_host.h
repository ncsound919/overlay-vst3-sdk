#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "opk/events.h"
#include "opk/process.h"

namespace opk::app {

enum class PluginFormat : std::uint8_t { Vst3 = 0, Clap };

// Host-side identity of one plugin class. Format-specific ids stay opaque.
struct PluginDescriptor {
    PluginFormat format = PluginFormat::Vst3;
    std::string modulePath; // bundle/executable path
    std::string classId;    // format-specific class identifier
    std::string name;
    std::string manufacturer;
    std::string version;
    bool isInstrument = false;
};

struct PluginScanResult {
    std::vector<PluginDescriptor> plugins;
    std::vector<std::string> failedModules;
};

// One loaded plugin instance owned by the app. Same audio-thread contract as
// opk::Plugin: process() must not allocate, lock, log or touch the UI.
class HostedPlugin {
  public:
    virtual ~HostedPlugin() = default;

    virtual const PluginDescriptor& descriptor() const noexcept = 0;

    // Setup thread. On failure returns false and fills error.
    virtual bool prepare(double sampleRate, int maxBlockSize, int inputChannels,
                         int outputChannels, std::string* error) = 0;
    virtual void release() = 0;

    // Real-time path.
    virtual void process(const ProcessContext& context, AudioBlock& audio,
                         std::span<const Event> events) noexcept = 0;

    // Message thread. State is opaque to the host.
    virtual bool saveState(std::vector<std::uint8_t>* state, std::string* error) const = 0;
    virtual bool loadState(std::span<const std::uint8_t> state, std::string* error) = 0;
};

// Discovery and instantiation. Implementations may run plugins out of process;
// a crashing plugin must never take down the app.
class PluginHost {
  public:
    virtual ~PluginHost() = default;

    // Scans modulePaths. Blocking; call from a worker thread.
    virtual PluginScanResult scan(const std::vector<std::string>& modulePaths) = 0;

    virtual std::unique_ptr<HostedPlugin> create(const PluginDescriptor& descriptor,
                                                 std::string* error) = 0;
};

// Platform factory. The app shell links exactly one implementation.
std::unique_ptr<PluginHost> createPluginHost();

} // namespace opk::app
