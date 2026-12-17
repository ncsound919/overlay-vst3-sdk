#include "ChainCompiler.h"

#include <algorithm>
#include <cmath>

namespace mixology
{
    namespace
    {
#include "ChainTemplates.generated.inc"

        struct TemplateCache
        {
            std::vector<TechniqueTemplate> templates;
            std::vector<std::string> order;
        };

        const TemplateCache& cache()
        {
            static const TemplateCache value = [] {
                TemplateCache c;
                addTemplates (c.templates);
                addPluginOrder (c.order);
                return c;
            }();
            return value;
        }

        const TechniqueTemplate* findTemplate (const std::string& id)
        {
            for (const auto& t : cache().templates)
                if (t.id == id)
                    return &t;
            return nullptr;
        }

        double clampValue (double v, double lo, double hi)
        {
            return std::max (lo, std::min (hi, v));
        }

        bool resolveExpr (const ParamExpr& expr, const ChainStepSource& step, double& out)
        {
            if (expr.kind == ParamExpr::Kind::Constant)
            {
                out = expr.a;
                return true;
            }

            if (expr.kind == ParamExpr::Kind::Intensity)
            {
                const double t = std::max (0.0, std::min (1.0, step.intensity));
                out = expr.a + (expr.b - expr.a) * t;
            }
            else
            {
                double raw = 0.0;
                switch (expr.src)
                {
                    case ParamExpr::Source::Freq:      raw = step.freqHz; break;
                    case ParamExpr::Source::Gain:      raw = step.gainDb; break;
                    case ParamExpr::Source::Q:         raw = step.qFactor; break;
                    case ParamExpr::Source::Instances: raw = step.instances; break;
                }
                if (! std::isfinite (raw))
                    return false;
                out = raw * expr.a + expr.b;
            }

            if (expr.hasClamp)
                out = clampValue (out, expr.clampLo, expr.clampHi);
            return true;
        }

        bool accumulates (const std::string& paramId)
        {
            constexpr const char* suffix = "_gain";
            const size_t suffixLen = 5;
            const bool endsWithGain = paramId.size() >= suffixLen
                && paramId.compare (paramId.size() - suffixLen, suffixLen, suffix) == 0;
            return endsWithGain || paramId == "sat_drive" || paramId == "input";
        }

        void mergePurpose (std::string& into, const std::string& purpose)
        {
            if (purpose.empty() || into.find (purpose) != std::string::npos)
                return;
            into = into.empty() ? purpose : into + "; " + purpose;
        }
    }

    const std::vector<std::string>& chainPluginOrder()
    {
        return cache().order;
    }

    bool hasChainTemplate (const std::string& techniqueId)
    {
        return findTemplate (techniqueId) != nullptr;
    }

    bool lookupPluginParamRange (const std::string& plugin, const std::string& param, double& min, double& max)
    {
        return lookupRange (plugin, param, min, max);
    }

    ChainCompileResult compileChain (const std::vector<ChainStepSource>& input, bool includeOptional)
    {
        ChainCompileResult result;
        std::vector<ChainStepSource> steps = input;
        std::stable_sort (steps.begin(), steps.end(), [] (const ChainStepSource& a, const ChainStepSource& b) {
            return a.orderWeight < b.orderWeight;
        });

        std::vector<ChainInsert> grouped;
        auto findGrouped = [&grouped] (const std::string& plugin) -> ChainInsert* {
            for (auto& g : grouped)
                if (g.plugin == plugin)
                    return &g;
            return nullptr;
        };

        for (const auto& step : steps)
        {
            const auto* t = findTemplate (step.techniqueId);
            if (t == nullptr)
            {
                result.errors.push_back (step.techniqueId + ": no chain template");
                continue;
            }
            if (! t->skip.empty())
            {
                result.skippedReasons.push_back (t->skip);
                continue;
            }

            for (const auto& insert : t->inserts)
            {
                if (! insert.buses.empty()
                    && std::find (insert.buses.begin(), insert.buses.end(), step.bus) == insert.buses.end())
                    continue;
                if (insert.optional && ! includeOptional)
                    continue;

                ChainInsert* group = findGrouped (insert.plugin);
                if (group == nullptr)
                {
                    ChainInsert fresh;
                    fresh.plugin = insert.plugin;
                    grouped.push_back (std::move (fresh));
                    group = &grouped.back();
                }

                if (std::find (group->techniqueIds.begin(), group->techniqueIds.end(), step.techniqueId) == group->techniqueIds.end())
                    group->techniqueIds.push_back (step.techniqueId);
                mergePurpose (group->purpose, insert.purpose);

                for (const auto& [paramId, expr] : insert.params)
                {
                    double value = 0.0;
                    if (! resolveExpr (expr, step, value))
                        continue;

                    double lo = 0.0, hi = 0.0;
                    const bool ranged = lookupRange (insert.plugin, paramId, lo, hi);
                    if (ranged)
                        value = clampValue (value, lo, hi);

                    auto it = group->params.find (paramId);
                    if (it != group->params.end())
                    {
                        double merged = accumulates (paramId) ? it->second + value : value;
                        if (ranged)
                            merged = clampValue (merged, lo, hi);
                        it->second = merged;
                    }
                    else
                    {
                        group->params.emplace (paramId, value);
                    }
                }

                for (const auto& enableId : insert.enables)
                {
                    double lo = 0.0, hi = 0.0;
                    double value = 1.0;
                    if (lookupRange (insert.plugin, enableId, lo, hi) && lo > 1.0)
                        value = lo;
                    group->params[enableId] = value;
                }

                if (insert.isSend)
                {
                    group->isSend = true;
                    if (insert.hasSendLevel)
                    {
                        double level = 0.0;
                        if (resolveExpr (insert.sendLevel, step, level))
                            group->sendLevel = std::max (group->sendLevel, clampValue (level, 0.0, 1.0));
                    }
                }
            }
        }

        const auto& order = cache().order;
        std::stable_sort (grouped.begin(), grouped.end(), [&order] (const ChainInsert& a, const ChainInsert& b) {
            const auto ia = std::find (order.begin(), order.end(), a.plugin);
            const auto ib = std::find (order.begin(), order.end(), b.plugin);
            const size_t ra = ia == order.end() ? order.size() : static_cast<size_t> (ia - order.begin());
            const size_t rb = ib == order.end() ? order.size() : static_cast<size_t> (ib - order.begin());
            return ra < rb;
        });

        result.inserts = std::move (grouped);
        return result;
    }
}
