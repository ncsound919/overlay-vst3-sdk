#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <opk/app/plugin_host.h>
#include <opk/process.h>

namespace mixology
{
    /// One plugin slot in the in-process chain.
    struct ChainSlotConfig
    {
        std::string id;          // stable slot id, e.g. "lead_vocal/overlay-channel-strip"
        std::string pluginId;    // registry id, e.g. "overlay-channel-strip"
        std::string modulePath;  // VST3 bundle
    };

    struct ChainSlotInfo
    {
        std::string id;
        std::string pluginId;
        std::string name;
        int parameterCount { 0 };
        int latencySamples { 0 };
        bool prepared { false };
    };

    /// One loadable plugin found by scan().
    struct AvailablePlugin
    {
        std::string name;
        std::string modulePath;
        std::string classId;
        bool isInstrument { false };
    };

    /// Owns hosted Overlay plugin instances and processes them in series.
    /// Topology changes happen on the message thread; process() is real-time
    /// and only calls into prepared hosted plugins with preallocated buffers.
    /// Hosted parameter writes go through the wait-free queue in each instance.
    class PluginChain
    {
    public:
        explicit PluginChain (std::unique_ptr<opk::app::PluginHost> host = nullptr);
        ~PluginChain();

        PluginChain (const PluginChain&) = delete;
        PluginChain& operator= (const PluginChain&) = delete;

        /// Scan module paths (blocking). Must run before load().
        bool scan (const std::vector<std::string>& modulePaths, std::string* error);
        bool load (const ChainSlotConfig& config, std::string* error);
        /// Prepare every loaded slot. Call after load() and on sample-rate changes.
        bool prepare (double sampleRate, int maxBlockSize, int numChannels, std::string* error);
        void release();

        void process (const opk::ProcessContext& context, opk::AudioBlock& audio,
                      std::span<const opk::Event> events) noexcept;

        bool setParameter (const std::string& slotId, std::uint32_t paramId, double normalized);
        double getParameter (const std::string& slotId, std::uint32_t paramId) const;
        bool parameterInfo (const std::string& slotId, int index, opk::app::ParameterInfo* info) const;

        bool saveState (const std::string& slotId, std::vector<std::uint8_t>* state, std::string* error) const;
        bool loadState (const std::string& slotId, std::span<const std::uint8_t> state, std::string* error);

        std::vector<ChainSlotInfo> slots() const;
        /// Every plugin found by the last scan (all OPK plugins in the scanned paths).
        std::vector<AvailablePlugin> availablePlugins() const;
        /// Sum of the hosted plugins' processing latency, for host PDC.
        int totalLatencySamples() const;
        bool empty() const { return slots_.empty(); }

    private:
        struct Slot
        {
            ChainSlotConfig config;
            opk::app::PluginDescriptor descriptor;
            std::unique_ptr<opk::app::HostedPlugin> instance;
            int latencySamples { 0 };
            bool prepared { false };
        };

        Slot* findSlot (const std::string& slotId);

        std::unique_ptr<opk::app::PluginHost> host_;
        std::vector<std::unique_ptr<Slot>> slots_;
        opk::app::PluginScanResult scanResult_;
        double sampleRate_ { 48000.0 };
        int maxBlockSize_ { 0 };
        int numChannels_ { 2 };
    };
}
