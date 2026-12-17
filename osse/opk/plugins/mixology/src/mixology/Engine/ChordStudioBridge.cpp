#include "ChordStudioBridge.h"

#include "Data/ChordStudioCapabilities.h"

namespace mixology
{
    void ChordStudioBridge::enqueue (const std::vector<HostCommand>& commands)
    {
        if (! enabled_)
            return;

        const std::lock_guard<std::mutex> lock (mutex_);
        queue_.insert (queue_.end(), commands.begin(), commands.end());
    }

    std::vector<HostCommand> ChordStudioBridge::drain()
    {
        const std::lock_guard<std::mutex> lock (mutex_);
        std::vector<HostCommand> out;
        out.swap (queue_);
        return out;
    }

    int ChordStudioBridge::pendingCount() const
    {
        const std::lock_guard<std::mutex> lock (mutex_);
        return static_cast<int> (queue_.size());
    }

    void ChordStudioBridge::push (HostCommand command)
    {
        if (! enabled_)
            return;

        const std::lock_guard<std::mutex> lock (mutex_);
        queue_.push_back (std::move (command));
    }

    void ChordStudioBridge::applyOverlaySession (const std::string& sessionJson)
    {
        HostCommand c;
        c.method = kAutomixApply;
        c.params["sessionJson"] = sessionJson;
        push (std::move (c));
    }

    void ChordStudioBridge::measureSession()
    {
        HostCommand c;
        c.method = kAutomixMeasure;
        push (std::move (c));
    }

    void ChordStudioBridge::revertSession()
    {
        HostCommand c;
        c.method = kAutomixRevert;
        push (std::move (c));
    }

    void ChordStudioBridge::requestChainState()
    {
        HostCommand c;
        c.method = "getChainState";
        push (std::move (c));
    }

    void ChordStudioBridge::addInsert (int trackIndex, const std::string& pluginId)
    {
        HostCommand c;
        c.method = "addInsertFromCatalog";
        c.params["trackIndex"] = std::to_string (trackIndex);
        c.params["pluginID"] = pluginId;
        push (std::move (c));
    }

    void ChordStudioBridge::addMasterInsert (const std::string& pluginId)
    {
        HostCommand c;
        c.method = "addMasterInsertFromCatalog";
        c.params["pluginID"] = pluginId;
        push (std::move (c));
    }

    void ChordStudioBridge::setTrackMix (int trackIndex, double gainDb, double pan)
    {
        HostCommand c;
        c.method = "setTrackMix";
        c.params["trackIndex"] = std::to_string (trackIndex);
        c.params["gain"] = std::to_string (gainDb);
        c.params["pan"] = std::to_string (pan);
        push (std::move (c));
    }

    void ChordStudioBridge::setSlotBypass (const std::string& scope, int trackIndex, int index, bool bypass)
    {
        HostCommand c;
        c.method = "setSlotBypass";
        c.params["scope"] = scope;
        c.params["trackIndex"] = std::to_string (trackIndex);
        c.params["index"] = std::to_string (index);
        c.params["bypass"] = bypass ? "1" : "0";
        push (std::move (c));
    }

    void ChordStudioBridge::setChannelRouting (int trackIndex, int sourceChannel, int sourceBus, int outputBus)
    {
        HostCommand c;
        c.method = "setChannelRouting";
        c.params["trackIndex"] = std::to_string (trackIndex);
        c.params["sourceChannel"] = std::to_string (sourceChannel);
        c.params["sourceBus"] = std::to_string (sourceBus);
        c.params["outputBus"] = std::to_string (outputBus);
        push (std::move (c));
    }

    void ChordStudioBridge::regenerate (double tempo, int styleId, long long seed)
    {
        HostCommand c;
        c.method = "gen.regenerate";
        c.params["tempo"] = std::to_string (tempo);
        c.params["styleId"] = std::to_string (styleId);
        c.params["seed"] = std::to_string (seed);
        push (std::move (c));
    }

    void ChordStudioBridge::sequenceSummary()
    {
        HostCommand c;
        c.method = "session.sequence_summary";
        push (std::move (c));
    }

    void ChordStudioBridge::renderWav (const std::string& path)
    {
        HostCommand c;
        c.method = "io.render_wav";
        c.params["path"] = path;
        push (std::move (c));
    }

    void ChordStudioBridge::exportStems (const std::string& folder)
    {
        HostCommand c;
        c.method = "io.export_stems";
        c.params["folder"] = folder;
        push (std::move (c));
    }

    void ChordStudioBridge::exportMidi (const std::string& path)
    {
        HostCommand c;
        c.method = "io.export_midi";
        c.params["path"] = path;
        push (std::move (c));
    }
}
