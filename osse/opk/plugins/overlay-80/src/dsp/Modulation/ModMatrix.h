#pragma once
#include "../Compat.h"
#include <algorithm>
#include <vector>
#include "ModulationTypes.h"

namespace overlay80::mod {

class ModMatrix
{
public:
    void setRoutings (std::vector<ModulationRouting> r)
    {
        routings = std::move (r);
        rebuildIndex();
    }

    const std::vector<ModulationRouting>& getRoutings() const noexcept { return routings; }

    void upsert (const ModulationRouting& routing)
    {
        for (auto& r : routings)
        {
            if (r.id == routing.id || (r.source == routing.source && r.targetParamKey == routing.targetParamKey))
            {
                r = routing;
                r.enabled = true;
                rebuildIndex();
                return;
            }
        }
        routings.push_back (routing);
        rebuildIndex();
    }

    void removeById (const juce::String& id)
    {
        routings.erase (std::remove_if (routings.begin(), routings.end(),
                                        [&] (const auto& r) { return r.id == id; }),
                        routings.end());
        rebuildIndex();
    }

    void removeByTarget (const juce::String& targetKey)
    {
        routings.erase (std::remove_if (routings.begin(), routings.end(),
                                        [&] (const auto& r) { return r.targetParamKey == targetKey; }),
                        routings.end());
        rebuildIndex();
    }

    void setEnabled (const juce::String& id, bool enabled)
    {
        for (auto& r : routings)
            if (r.id == id) { r.enabled = enabled; break; }
        rebuildIndex();
    }

    // Compute total modulation offset for a target param.
    // depth is interpreted as percent of full parameter range.
    // For unipolar sources (0..1) this gives 0..depth% range.
    // For bipolar sources (-1..+1) this gives -depth%..+depth% range.
    float computeOffset (juce::StringRef targetParamKey,
                         const SourceValues& sources,
                         float rangeMin,
                         float rangeMax) const noexcept
    {
        const float fullRange = rangeMax - rangeMin;
        if (fullRange <= 0.0f) return 0.0f;

        float offset = 0.0f;
        for (const auto& r : routings)
        {
            if (! r.enabled) continue;
            if (! (r.targetParamKey == targetParamKey)) continue;

            const float src = sourceValue (sources, r.source);
            const float depthNorm = juce::jlimit (-1.0f, 1.0f, r.depth / 100.0f);
            offset += src * depthNorm * fullRange;
        }
        return offset;
    }

    float apply (juce::StringRef targetParamKey,
                 float baseValue,
                 const SourceValues& sources,
                 float rangeMin,
                 float rangeMax) const noexcept
    {
        const float offset = computeOffset (targetParamKey, sources, rangeMin, rangeMax);
        return juce::jlimit (rangeMin, rangeMax, baseValue + offset);
    }

private:
    void rebuildIndex()
    {
        // Index reserved for future optimization (per-target lookup).
        // Current size is small (UI matrix), linear scan is fine.
    }

    std::vector<ModulationRouting> routings;
};

} // namespace overlay80::mod
