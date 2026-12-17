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
