// Re-expressed from Mixology `Source/Engine/OverlaySessionWriter.cpp` without
// JUCE: the session document is built with `mixology::json::Value` instead of
// `juce::var`/`juce::DynamicObject`. Structure, values and the technique ->
// Overlay FX mapping are unchanged.

#include "OverlaySessionWriter.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

#include "ChainCompiler.h"
#include "Data/TechniqueLibrary.h"

namespace mixology
{
    namespace
    {
        json::Value insertValue (const OverlayInstanceSpec& spec)
        {
            json::Value params = json::Value::object();
            for (const auto& kv : spec.params)
                params.set (kv.first, json::Value::number (kv.second));

            json::Value inst = json::Value::object();
            inst.set ("plugin", json::Value::text (spec.plugin));
            inst.set ("purpose", json::Value::text (spec.purpose));
            inst.set ("params", std::move (params));
            return inst;
        }

        ChainStepSource toChainStep (const ResolvedChainStep& step)
        {
            ChainStepSource src;
            src.techniqueId = step.techniqueId;
            src.bus = busName (step.bus);
            src.intensity = step.intensity;
            src.orderWeight = static_cast<double> (step.stepIndex);
            src.instances = static_cast<double> (step.instanceCount);
            const double nan = std::numeric_limits<double>::quiet_NaN();
            src.freqHz = nan;
            src.gainDb = nan;
            src.qFactor = nan;
            auto it = step.scaledParameters.find ("frequency");
            if (it != step.scaledParameters.end()) src.freqHz = it->second.value;
            it = step.scaledParameters.find ("gain");
            if (it != step.scaledParameters.end()) src.gainDb = it->second.value;
            it = step.scaledParameters.find ("q_factor");
            if (it != step.scaledParameters.end()) src.qFactor = it->second.value;
            return src;
        }

        ChainCompileResult compileBus (const ResolutionResult& resolution, BusTarget bus)
        {
            std::vector<ChainStepSource> steps;
            const auto it = resolution.stepsByBus.find (bus);
            if (it != resolution.stepsByBus.end())
                for (const auto& step : it->second)
                    steps.push_back (toChainStep (step));
            return compileChain (steps);
        }

        /// The overlay-session export can only carry plugins the ChordStudio host loads.
        const OverlayPluginDef* hostPluginFor (const std::string& pluginId)
        {
            static const std::map<std::string, std::string> aliases {
                { "overlay-channel-strip", "Overlay Channel Strip" },
                { "overlay-delay", "Overlay Delay" },
                { "overlay-lo-fi", "Overlay Lo-Fi" },
                { "overlay-master", "Overlay Master" },
                { "overlay-modulator", "Overlay Modulator" },
                { "overlay-reverb", "Overlay Reverb" },
            };
            const auto it = aliases.find (pluginId);
            return it == aliases.end() ? nullptr : findOverlayPlugin (it->second);
        }

        std::vector<json::Value> hostInsertValues (const ChainCompileResult& compiled)
        {
            std::vector<json::Value> out;
            for (const auto& insert : compiled.inserts)
            {
                const OverlayPluginDef* def = hostPluginFor (insert.plugin);
                if (def == nullptr)
                    continue;
                OverlayInstanceSpec spec;
                spec.plugin = def->displayName;
                spec.purpose = insert.purpose;
                spec.params = insert.params;
                out.push_back (insertValue (spec));
            }
            return out;
        }
    }

    bool mapTechniqueToOverlay (const ResolvedChainStep& step, OverlayInstanceSpec& out, std::string& skipReason)
    {
        out = OverlayInstanceSpec { };
        const auto compiled = compileChain ({ toChainStep (step) }, false);
        for (const auto& insert : compiled.inserts)
        {
            const OverlayPluginDef* def = hostPluginFor (insert.plugin);
            if (def == nullptr)
                continue;
            out.plugin = def->displayName;
            out.purpose = insert.purpose;
            out.params = insert.params;
            return true;
        }

        if (! compiled.skippedReasons.empty())
            skipReason = compiled.skippedReasons.front();
        else if (! compiled.errors.empty())
            skipReason = compiled.errors.front();
        else
            skipReason = "no plugin in this chain is supported by the overlay-session host";
        return false;
    }

    bool hasVocalMaskingConflict (const ResolutionResult& resolution)
    {
        for (const auto& c : resolution.conflicts)
            if (c.id == "conflict_freq_808_vocal_masking")
                return true;
        return false;
    }

    json::Value buildOverlaySession (const ResolutionResult& resolution,
                                     const std::vector<OverlayChannelBinding>& bindings,
                                     double sampleRate,
                                     double hostMasterGain)
    {
        json::Value root = json::Value::object();
        root.set ("schema", json::Value::text (kOverlaySchema));
        root.set ("planProfile", json::Value::text ("mixology"));
        root.set ("sampleRate", json::Value::number (sampleRate));
        root.set ("hostMasterGain", json::Value::number (hostMasterGain));

        // Resolve the lead-vocal host track so an 808 duck can be keyed to it.
        int vocalTrackIndex = -1;
        for (const auto& b : bindings)
            if (b.bus == BusTarget::lead_vocal)
                vocalTrackIndex = b.hostTrackIndex;
        const bool duckOn = hasVocalMaskingConflict (resolution) && vocalTrackIndex >= 0;
        const auto& dd = duckDefaults();

        json::Value channels = json::Value::array();
        std::vector<json::Value> masterInserts;

        for (const auto& b : bindings)
        {
            if (b.bus == BusTarget::master)
            {
                // The compiler merges every technique per plugin, so the host
                // sees one coherent chain per plugin instead of duplicates.
                masterInserts = hostInsertValues (compileBus (resolution, BusTarget::master));
                continue;
            }

            json::Value ch = json::Value::object();
            ch.set ("trackId", json::Value::text (b.trackId));

            // Only the audited auto-trim is applied as channel gain so the
            // session is loudness-neutral by default.
            auto auditIt = resolution.headroomAudit.find (b.bus);
            const double trimDb = auditIt != resolution.headroomAudit.end() ? auditIt->second.appliedAutoTrimDb : 0.0;
            ch.set ("gainLinear", json::Value::number (std::min (1.5, std::max (0.0, std::pow (10.0, -trimDb / 20.0)))));
            ch.set ("pan01", json::Value::number (0.5));
            ch.set ("outputSubmix", json::Value::number (-1));

            json::Value inserts = json::Value::array();
            for (auto& value : hostInsertValues (compileBus (resolution, b.bus)))
                inserts.add (std::move (value));
            ch.set ("inserts", std::move (inserts));

            if (b.bus == BusTarget::bass808 && duckOn)
            {
                json::Value duck = json::Value::object();
                duck.set ("keyTrack", json::Value::number (vocalTrackIndex));
                duck.set ("keyDrumChannel", json::Value::number (-1));
                duck.set ("depthDb", json::Value::number (dd.depthDb));
                duck.set ("thresholdDb", json::Value::number (dd.thresholdDb));
                duck.set ("attackMs", json::Value::number (dd.attackMs));
                duck.set ("releaseMs", json::Value::number (dd.releaseMs));
                ch.set ("duck", std::move (duck));
            }

            channels.add (std::move (ch));
        }

        root.set ("channels", std::move (channels));

        json::Value master = json::Value::object();
        json::Value masterArray = json::Value::array();
        for (auto& insert : masterInserts)
            masterArray.add (std::move (insert));
        master.set ("inserts", std::move (masterArray));
        root.set ("master", std::move (master));

        // Empty but present, so the shape matches the parser's expectations.
        root.set ("submixes", json::Value::array());
        root.set ("drumChannels", json::Value::array());
        root.set ("files", json::Value::array());

        return root;
    }

    std::string buildOverlaySessionJson (const ResolutionResult& resolution,
                                         const std::vector<OverlayChannelBinding>& bindings,
                                         double sampleRate,
                                         double hostMasterGain)
    {
        return buildOverlaySession (resolution, bindings, sampleRate, hostMasterGain).dump();
    }
}
