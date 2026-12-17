// Re-expressed from Mixology `Source/Engine/OverlaySessionWriter.cpp` without
// JUCE: the session document is built with `mixology::json::Value` instead of
// `juce::var`/`juce::DynamicObject`. Structure, values and the technique ->
// Overlay FX mapping are unchanged.

#include "OverlaySessionWriter.h"

#include <algorithm>
#include <cmath>

#include "Data/TechniqueLibrary.h"

namespace mixology
{
    namespace
    {
        double round2 (double v) { return std::round (v * 100.0) / 100.0; }

        // Overlay Channel Strip band selection: the plugin has a low shelf, an
        // lmf and hmf peaking pair and a high shelf. Pick the band whose range
        // contains the technique's nominal frequency.
        void addChannelStripBand (OverlayInstanceSpec& inst, double freqHz, double gainDb, double q)
        {
            if (freqHz <= 0.0)
                return;

            inst.params["eqOn"] = 1.0;
            if (freqHz < 300.0)
            {
                inst.params["lowFreq"] = round2 (freqHz);
                inst.params["lowGain"] = round2 (gainDb);
            }
            else if (freqHz < 1500.0)
            {
                inst.params["lmfFreq"] = round2 (freqHz);
                inst.params["lmfGain"] = round2 (gainDb);
                inst.params["lmfQ"] = round2 (q > 0.0 ? q : 1.4);
            }
            else if (freqHz < 6000.0)
            {
                inst.params["hmfFreq"] = round2 (freqHz);
                inst.params["hmfGain"] = round2 (gainDb);
                inst.params["hmfQ"] = round2 (q > 0.0 ? q : 1.4);
            }
            else
            {
                inst.params["highFreq"] = round2 (freqHz);
                inst.params["highGain"] = round2 (gainDb);
            }
        }

        // Overlay Master exposes 8 EQ bands as eq<n>On/Type/Freq/Gain/Q. Use a
        // deterministic band slot by frequency so repeated resolutions are stable.
        int masterEqBandForFreq (double freqHz)
        {
            if (freqHz < 120.0)  return 1; // low shelf-ish
            if (freqHz < 350.0)  return 2;
            if (freqHz < 1000.0) return 3;
            if (freqHz < 3000.0) return 4;
            if (freqHz < 7000.0) return 5;
            if (freqHz < 12000.0) return 6;
            return 7; // high shelf-ish / air
        }

        void addMasterEqBand (OverlayInstanceSpec& inst, double freqHz, double gainDb, double q,
                              const std::string& approx)
        {
            if (freqHz <= 0.0)
                return;
            const int band = masterEqBandForFreq (freqHz);
            const std::string prefix = "eq" + std::to_string (band);
            inst.params["eqOn"] = 1.0;
            inst.params[prefix + "On"] = 1.0;
            // 0=Bell,1=LowShelf,2=HighShelf,3=LowPass,4=HighPass (Overlay Master enum order).
            double type = 0.0;
            if (approx == "biquad_lowshelf") type = 1.0;
            else if (approx == "biquad_highshelf") type = 2.0;
            else if (approx == "biquad_lowpass") type = 3.0;
            else if (approx == "biquad_highpass_resonant") type = 4.0;
            inst.params[prefix + "Type"] = type;
            inst.params[prefix + "Freq"] = round2 (freqHz);
            inst.params[prefix + "Gain"] = round2 (gainDb);
            inst.params[prefix + "Q"] = round2 (q > 0.0 ? q : 0.707);
        }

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
    }

    bool mapTechniqueToOverlay (const ResolvedChainStep& step, OverlayInstanceSpec& out, std::string& skipReason)
    {
        out = OverlayInstanceSpec { };
        const Technique* tech = findTechnique (step.techniqueId);
        if (tech == nullptr)
        {
            skipReason = "unknown technique id '" + step.techniqueId + "'";
            return false;
        }

        const double intensity = step.intensity;
        const double freq = tech->dspFreqHz;
        const double gain = tech->dspGainDb * intensity;
        const double q = tech->dspQFactor;
        const std::string& approx = tech->dspApproxType;
        const bool masterBus = step.bus == BusTarget::master;

        if (approx == "biquad_peaking" || approx == "biquad_highshelf" || approx == "biquad_lowshelf")
        {
            if (masterBus)
            {
                out.plugin = "Overlay Master";
                out.purpose = tech->name + " (master contour)";
                addMasterEqBand (out, freq, gain, q, approx);
            }
            else
            {
                out.plugin = "Overlay Channel Strip";
                out.purpose = tech->name + " (" + tech->signature + ")";
                addChannelStripBand (out, freq, gain, q);
            }
            return true;
        }

        if (approx == "biquad_lowpass")
        {
            if (masterBus)
            {
                out.plugin = "Overlay Master";
                out.purpose = tech->name + " (master top-end contour)";
                addMasterEqBand (out, freq > 0.0 ? freq : 16800.0, 0.0, 0.707, approx);
            }
            else
            {
                out.plugin = "Overlay Channel Strip";
                out.purpose = tech->name + " (master top-end contour)";
                out.params["lpfOn"] = 1.0;
                out.params["lpfFreq"] = round2 (freq > 0.0 ? freq : 16800.0);
            }
            return true;
        }

        if (approx == "biquad_highpass_resonant")
        {
            out.plugin = "Overlay Channel Strip";
            out.purpose = tech->name;
            out.params["hpfOn"] = 1.0;
            out.params["hpfFreq"] = round2 (freq > 0.0 ? freq : 110.0);
            return true;
        }

        if (approx == "dynamics_comp")
        {
            if (masterBus)
            {
                out.plugin = "Overlay Master";
                out.purpose = tech->name + " (master dynamics)";
                out.params["dynOn"] = 1.0;
                // Conservative single-band glue defaults on band 1; host can refine.
                out.params["dyn1On"] = 1.0;
                out.params["dyn1Thresh"] = round2 (-18.0 - 6.0 * intensity);
                out.params["dyn1Ratio"] = round2 (2.0 + 3.0 * intensity);
                out.params["dyn1Atk"] = 10.0;
                out.params["dyn1Rel"] = 100.0;
            }
            else
            {
                out.plugin = "Overlay Channel Strip";
                out.purpose = tech->name + " (" + tech->signature + ")";
                out.params["compOn"] = 1.0;
                out.params["compThresh"] = -18.0 - 6.0 * intensity;
                out.params["compRatio"] = round2 (2.0 + 3.0 * intensity);
                out.params["compAttack"] = 10.0;
                out.params["compRelease"] = 100.0;
                out.params["compMix"] = 1.0;
            }
            return true;
        }

        if (approx == "waveshaper_saturation")
        {
            if (masterBus)
            {
                out.plugin = "Overlay Master";
                out.purpose = tech->name + " (master exciter)";
                out.params["excOn"] = 1.0;
                out.params["exc1Drive"] = round2 (0.2 + 0.6 * intensity);
                out.params["exc1Mix"] = round2 (0.3 + 0.4 * intensity);
            }
            else
            {
                out.plugin = "Overlay Channel Strip";
                out.purpose = tech->name + " (harmonic drive)";
                out.params["satOn"] = 1.0;
                out.params["satDrive"] = round2 (0.2 + 0.6 * intensity);
                out.params["satMix"] = round2 (0.3 + 0.4 * intensity);
            }
            return true;
        }

        if (approx == "delay_feedback")
        {
            if (step.techniqueId == "delay_flow_timed")
            {
                out.plugin = "Overlay Delay";
                out.purpose = tech->name;
                out.params["mix"] = round2 (0.15 + 0.2 * intensity);
                out.params["timeMs"] = 350.0;
                out.params["feedback"] = round2 (0.2 + 0.2 * intensity);
                return true;
            }
            // The reverb throw is the only other delay_feedback technique.
            out.plugin = "Overlay Reverb";
            out.purpose = tech->name;
            out.params["mix"] = round2 (0.2 + 0.2 * intensity);
            out.params["predelay"] = 20.0;
            return true;
        }

        if (approx == "stereo_pan_width")
        {
            skipReason = "routing/width move; the host applies it as channel routing, not an insert";
            return false;
        }

        if (approx == "none")
        {
            skipReason = "utility/pitch move with no Overlay FX equivalent";
            return false;
        }

        skipReason = "no Overlay FX mapping for approx type '" + approx + "'";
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
                // Merge Overlay Master moves into a single insert so the host sees
                // one coherent master chain rather than many duplicate instances.
                OverlayInstanceSpec mergedMaster;
                bool hasMergedMaster = false;

                for (const auto& step : resolution.stepsByBus.at (BusTarget::master))
                {
                    OverlayInstanceSpec spec;
                    std::string skip;
                    if (! mapTechniqueToOverlay (step, spec, skip))
                        continue;

                    if (spec.plugin == "Overlay Master")
                    {
                        if (! hasMergedMaster)
                        {
                            mergedMaster = spec;
                            hasMergedMaster = true;
                        }
                        else
                        {
                            mergedMaster.purpose += "; " + spec.purpose;
                            for (const auto& kv : spec.params)
                                mergedMaster.params[kv.first] = kv.second;
                        }
                        continue;
                    }

                    masterInserts.push_back (insertValue (spec));
                }

                if (hasMergedMaster)
                {
                    // Put merged master EQ/dyn/exc first; other master inserts follow.
                    masterInserts.insert (masterInserts.begin(), insertValue (mergedMaster));
                }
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
            for (const auto& step : resolution.stepsByBus.at (b.bus))
            {
                OverlayInstanceSpec spec;
                std::string skip;
                if (! mapTechniqueToOverlay (step, spec, skip))
                    continue;
                inserts.add (insertValue (spec));
            }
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
