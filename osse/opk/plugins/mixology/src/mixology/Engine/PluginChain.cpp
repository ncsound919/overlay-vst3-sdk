#include "PluginChain.h"

#include <algorithm>

namespace mixology
{
    PluginChain::PluginChain (std::unique_ptr<opk::app::PluginHost> host)
        : host_ (host ? std::move (host) : opk::app::createPluginHost())
    {
    }

    PluginChain::~PluginChain()
    {
        release();
    }

    PluginChain::Slot* PluginChain::findSlot (const std::string& slotId)
    {
        for (auto& slot : slots_)
            if (slot->config.id == slotId)
                return slot.get();
        return nullptr;
    }

    bool PluginChain::scan (const std::vector<std::string>& modulePaths, std::string* error)
    {
        if (! host_)
        {
            if (error != nullptr) *error = "no plugin host available";
            return false;
        }
        scanResult_ = host_->scan (modulePaths);
        if (scanResult_.plugins.empty() && ! scanResult_.failedModules.empty())
        {
            if (error != nullptr) *error = "scan failed: " + scanResult_.failedModules.front();
            return false;
        }
        return true;
    }

    bool PluginChain::load (const ChainSlotConfig& config, std::string* error)
    {
        if (! host_)
        {
            if (error != nullptr) *error = "no plugin host available";
            return false;
        }

        const opk::app::PluginDescriptor* descriptor = nullptr;
        for (const auto& candidate : scanResult_.plugins)
        {
            if (candidate.modulePath == config.modulePath)
            {
                descriptor = &candidate;
                break;
            }
        }
        if (descriptor == nullptr)
        {
            if (error != nullptr) *error = "plugin not found in scanned modules: " + config.modulePath;
            return false;
        }

        auto instance = host_->create (*descriptor, error);
        if (! instance)
            return false;

        auto slot = std::make_unique<Slot>();
        slot->config = config;
        slot->descriptor = *descriptor;
        slot->instance = std::move (instance);
        slot->latencySamples = slot->instance->latencySamples();
        slots_.push_back (std::move (slot));
        return true;
    }

    bool PluginChain::prepare (double sampleRate, int maxBlockSize, int numChannels, std::string* error)
    {
        if (maxBlockSize <= 0)
        {
            if (error != nullptr) *error = "invalid block size";
            return false;
        }
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        maxBlockSize_ = maxBlockSize;
        numChannels_ = std::max (1, numChannels);

        for (auto& slot : slots_)
        {
            std::string slotError;
            if (! slot->instance->prepare (sampleRate_, maxBlockSize_, numChannels_, numChannels_, &slotError))
            {
                if (error != nullptr) *error = slot->config.id + ": " + slotError;
                return false;
            }
            slot->latencySamples = slot->instance->latencySamples();
            slot->prepared = true;
        }
        return true;
    }

    void PluginChain::release()
    {
        for (auto& slot : slots_)
        {
            if (slot->instance)
                slot->instance->release();
            slot->prepared = false;
        }
        slots_.clear();
    }

    void PluginChain::process (const opk::ProcessContext& context, opk::AudioBlock& audio,
                              std::span<const opk::Event> events) noexcept
    {
        for (auto& slot : slots_)
        {
            if (slot->prepared && slot->instance)
                slot->instance->process (context, audio, events);
        }
    }

    bool PluginChain::setParameter (const std::string& slotId, std::uint32_t paramId, double normalized)
    {
        Slot* slot = findSlot (slotId);
        if (slot == nullptr || ! slot->instance)
            return false;
        return slot->instance->setParameter (paramId, normalized);
    }

    double PluginChain::getParameter (const std::string& slotId, std::uint32_t paramId) const
    {
        for (const auto& slot : slots_)
            if (slot->config.id == slotId && slot->instance)
                return slot->instance->getParameter (paramId);
        return 0.0;
    }

    bool PluginChain::parameterInfo (const std::string& slotId, int index, opk::app::ParameterInfo* info) const
    {
        for (const auto& slot : slots_)
            if (slot->config.id == slotId && slot->instance)
                return slot->instance->parameterInfo (index, info);
        return false;
    }

    bool PluginChain::saveState (const std::string& slotId, std::vector<std::uint8_t>* state, std::string* error) const
    {
        for (const auto& slot : slots_)
            if (slot->config.id == slotId && slot->instance)
                return slot->instance->saveState (state, error);
        if (error != nullptr) *error = "unknown slot: " + slotId;
        return false;
    }

    bool PluginChain::loadState (const std::string& slotId, std::span<const std::uint8_t> state, std::string* error)
    {
        Slot* slot = findSlot (slotId);
        if (slot == nullptr || ! slot->instance)
        {
            if (error != nullptr) *error = "unknown slot: " + slotId;
            return false;
        }
        return slot->instance->loadState (state, error);
    }

    std::vector<ChainSlotInfo> PluginChain::slots() const
    {
        std::vector<ChainSlotInfo> out;
        for (const auto& slot : slots_)
        {
            ChainSlotInfo info;
            info.id = slot->config.id;
            info.pluginId = slot->config.pluginId;
            info.name = slot->descriptor.name;
            info.parameterCount = slot->instance ? slot->instance->parameterCount() : 0;
            info.latencySamples = slot->latencySamples;
            info.prepared = slot->prepared;
            out.push_back (std::move (info));
        }
        return out;
    }

    std::vector<AvailablePlugin> PluginChain::availablePlugins() const
    {
        std::vector<AvailablePlugin> out;
        for (const auto& plugin : scanResult_.plugins)
        {
            AvailablePlugin info;
            info.name = plugin.name;
            info.modulePath = plugin.modulePath;
            info.classId = plugin.classId;
            info.isInstrument = plugin.isInstrument;
            out.push_back (std::move (info));
        }
        return out;
    }

    int PluginChain::totalLatencySamples() const
    {
        int total = 0;
        for (const auto& slot : slots_)
            total += slot->latencySamples;
        return total;
    }
}
