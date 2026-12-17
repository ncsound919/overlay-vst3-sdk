#include "MachineData.h"

#include <algorithm>
#include <cmath>

#include "CatalogData.h"

namespace tape
{
    namespace slots
    {
        const std::vector<std::string>& all()
        {
            static const std::vector<std::string> names {
                "chassis",
                "transport",
                "capstan",
                "eraseHead",
                "recordHead",
                "playHead",
                "preampIn",
                "preampOut",
                "tapeFormula",
                "meterBridge",
                "knobSet"
            };
            return names;
        }

        bool contains (const std::string& name)
        {
            const auto& list = all();
            return std::find (list.begin(), list.end(), name) != list.end();
        }
    } // namespace slots

    const MachineData& machineData()
    {
        static const MachineData data = []
        {
            MachineData parsed;
            parsed.catalog = nlohmann::json::parse (data::kCatalogJson);
            parsed.formulas = nlohmann::json::parse (data::kTapeFormulasJson);
            return parsed;
        }();

        return data;
    }

    const nlohmann::json& MachineData::machines() const
    {
        static const nlohmann::json empty = nlohmann::json::array();

        if (! catalog.is_object())
            return empty;

        const auto it = catalog.find ("machines");
        return it == catalog.end() ? empty : *it;
    }

    std::string defaultIdFor (const std::string& slot)
    {
        if (slot == "chassis")    return "helvetia-s80";
        if (slot == "transport")  return "helvetia-s80";
        if (slot == "capstan")    return "pacific-m350";
        if (slot == "eraseHead")  return "atlantic-c110";
        if (slot == "recordHead") return "pacific-m350";
        if (slot == "playHead")   return "kuroda-kr90";
        if (slot == "preampIn")   return "britannia-73";
        if (slot == "preampOut")  return "klangwerk-v76";
        if (slot == "tapeFormula") return "mtc-456";
        if (slot == "meterBridge") return "pacific-350-vu";
        if (slot == "knobSet")    return "helvetia-machined";
        return {};
    }

    std::vector<std::string> componentIdsFor (const std::string& slot)
    {
        std::vector<std::string> ids;
        const auto& data = machineData();

        if (slot == "tapeFormula")
        {
            if (const auto it = data.formulas.find ("formulas");
                it != data.formulas.end() && it->is_array())
                for (const auto& entry : *it)
                    ids.push_back (entry.value ("id", std::string()));
        }
        else if (data.catalog.is_object())
        {
            const auto components = data.catalog.find ("components");

            if (components != data.catalog.end() && components->is_object())
            {
                const auto list = components->find (slot);

                if (list != components->end() && list->is_array())
                    for (const auto& entry : *list)
                        ids.push_back (entry.value ("id", std::string()));
            }
        }

        if (ids.empty())
            ids.push_back ("default");

        return ids;
    }

    std::string componentLabelFor (const std::string& slot, const std::string& id)
    {
        const auto& data = machineData();

        if (slot == "tapeFormula")
        {
            if (const auto it = data.formulas.find ("formulas");
                it != data.formulas.end() && it->is_array())
                for (const auto& entry : *it)
                    if (entry.value ("id", std::string()) == id)
                    {
                        const auto maker = entry.value ("manufacturer", std::string());
                        const auto model = entry.value ("model", std::string());
                        return maker.empty() && model.empty() ? id : maker + " " + model;
                    }

            return id;
        }

        if (data.catalog.is_object())
        {
            const auto components = data.catalog.find ("components");

            if (components != data.catalog.end() && components->is_object())
            {
                const auto list = components->find (slot);

                if (list != components->end() && list->is_array())
                    for (const auto& entry : *list)
                        if (entry.value ("id", std::string()) == id)
                        {
                            const auto brand = entry.value ("brand", std::string());
                            const auto model = entry.value ("model", std::string());
                            return brand.empty() && model.empty() ? id : brand + " " + model;
                        }
            }
        }

        return id;
    }

    ComponentSpec makeSpecFor (const std::string& slot, const std::string& id)
    {
        ComponentSpec spec;
        spec.slot = slot;
        spec.id = id;

        const auto& data = machineData();

        if (slot == "tapeFormula")
        {
            if (const auto it = data.formulas.find ("formulas");
                it != data.formulas.end() && it->is_array() && ! it->empty())
            {
                const nlohmann::json* chosen = nullptr;

                for (const auto& entry : *it)
                    if (entry.value ("id", std::string()) == id)
                    {
                        chosen = &entry;
                        break;
                    }

                if (chosen != nullptr)
                    spec.params = *chosen;
                else
                {
                    spec.params = it->front();
                    spec.id = spec.params.value ("id", std::string ("formula"));
                }
            }

            return spec;
        }

        nlohmann::json component;
        const nlohmann::json* familyDefaults = nullptr;

        if (data.catalog.is_object())
        {
            if (const auto components = data.catalog.find ("components");
                components != data.catalog.end() && components->is_object())
            {
                if (const auto list = components->find (slot);
                    list != components->end() && list->is_array())
                {
                    for (const auto& entry : *list)
                        if (entry.value ("id", std::string()) == id)
                        {
                            component = entry;
                            break;
                        }

                    if (component.is_null() && ! list->empty())
                        component = list->front();
                }
            }

            if (const auto families = data.catalog.find ("families");
                families != data.catalog.end() && families->is_object())
            {
                const std::string family = component.value ("family", std::string ("classic-ss"));

                if (const auto slotFamilies = families->find (slot);
                    slotFamilies != families->end() && slotFamilies->is_object())
                {
                    if (const auto found = slotFamilies->find (family); found != slotFamilies->end())
                        familyDefaults = &*found;
                }
            }
        }

        if (familyDefaults != nullptr && familyDefaults->is_object())
            spec.params = *familyDefaults;

        if (component.is_object())
        {
            if (! spec.params.is_object())
                spec.params = nlohmann::json::object();

            for (const auto& [key, value] : component.items())
                spec.params[key] = value;
        }

        return spec;
    }

    int indexOfSpeed (double speed)
    {
        constexpr double speeds[] = { 3.75, 7.5, 15.0, 30.0 };
        int best = 2;

        for (int i = 0; i < 4; ++i)
            if (std::abs (speeds[i] - speed) < std::abs (speeds[best] - speed))
                best = i;

        return best;
    }

    std::string eqStandardFromIndex (int index)
    {
        static const char* const standards[] = { "nab", "iec", "ccir", "aes" };
        return standards[(size_t) juce::jlimit (0, 3, index)];
    }

    int indexOfEqStandard (const std::string& text)
    {
        const auto lower = [&text]
        {
            std::string out = text;
            std::transform (out.begin(), out.end(), out.begin(),
                            [] (unsigned char c) { return (char) std::tolower (c); });
            return out;
        }();

        for (int i = 0; i < 4; ++i)
            if (eqStandardFromIndex (i) == lower)
                return i;

        return 0;
    }

    int oversamplingFactorFor (int index)
    {
        // Exactly the source mapping: the parameter offers 2x/4x/8x/16x but the
        // engine caps the cascade at 8x, so the fourth choice resolves to 8x.
        const int factors[] = { 2, 4, 8 };
        return factors[(size_t) juce::jlimit (0, 2, index)];
    }
} // namespace tape
