#pragma once

#include <map>
#include <string>
#include <vector>

namespace mixology
{
    /// One resolved technique entering the chain compiler. Values default to
    /// NaN when the technique does not define them, so param expressions can
    /// skip missing sources instead of emitting zeros.
    struct ChainStepSource
    {
        std::string techniqueId;
        std::string bus;
        double intensity { 0.0 };
        double freqHz { 0.0 };
        double gainDb { 0.0 };
        double qFactor { 0.0 };
        double instances { 1.0 };
        double orderWeight { 0.0 };
    };

    /// One compiled Overlay-six insert for a bus. Multiple techniques targeting
    /// the same plugin are merged into a single insert.
    struct ChainInsert
    {
        std::string plugin;
        std::string purpose;
        std::map<std::string, double> params;
        bool isSend { false };
        double sendLevel { 0.0 };
        std::vector<std::string> techniqueIds;
    };

    struct ChainCompileResult
    {
        std::vector<ChainInsert> inserts;
        std::vector<std::string> skippedReasons;
        std::vector<std::string> errors;
    };

    /// Compile techniques into ordered, merged, facts-clamped inserts.
    ChainCompileResult compileChain (const std::vector<ChainStepSource>& steps, bool includeOptional = false);

    /// Documented insert order per bus.
    const std::vector<std::string>& chainPluginOrder();

    bool hasChainTemplate (const std::string& techniqueId);

    /// Parameter range from the generated plugin facts. False when unknown.
    bool lookupPluginParamRange (const std::string& plugin, const std::string& param, double& min, double& max);
}
