#include "TapeMachineApi.h"

#include <cmath>
#include <cstdlib>

namespace tape
{
    const nlohmann::json* ComponentSpec::get (std::string_view key) const
    {
        if (! params.is_object())
            return nullptr;

        const auto it = params.find (std::string (key));
        return it == params.end() ? nullptr : &*it;
    }

    double ComponentSpec::getD (std::string_view key, double fallback) const
    {
        const auto* value = get (key);

        if (value == nullptr || value->is_null())
            return fallback;

        if (value->is_number())
            return value->get<double>();

        if (value->is_boolean())
            return *value ? 1.0 : 0.0;

        if (value->is_string())
        {
            const auto& text = value->get_ref<const std::string&>();
            char* end = nullptr;
            const double parsed = std::strtod (text.c_str(), &end);
            return end != text.c_str() ? parsed : fallback;
        }

        return fallback;
    }

    int ComponentSpec::getI (std::string_view key, int fallback) const
    {
        const auto* value = get (key);

        if (value == nullptr || value->is_null())
            return fallback;

        return (int) std::lround (getD (key, (double) fallback));
    }

    std::string ComponentSpec::getS (std::string_view key, const std::string& fallback) const
    {
        const auto* value = get (key);

        if (value == nullptr || value->is_null())
            return fallback;

        if (value->is_string())
            return value->get<std::string>();

        return value->dump();
    }

    double globalValue (const nlohmann::json& globals, std::string_view key, double fallback)
    {
        if (! globals.is_object())
            return fallback;

        const auto it = globals.find (std::string (key));

        if (it == globals.end() || it->is_null())
            return fallback;

        if (it->is_number())
            return it->get<double>();

        if (it->is_boolean())
            return *it ? 1.0 : 0.0;

        if (it->is_string())
        {
            const auto& text = it->get_ref<const std::string&>();
            char* end = nullptr;
            const double parsed = std::strtod (text.c_str(), &end);
            return end != text.c_str() ? parsed : fallback;
        }

        return fallback;
    }
} // namespace tape
