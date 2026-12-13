#pragma once

// Machine description: the embedded catalog and tape formulas, parsed once on
// the message thread, plus the slot helpers the parameter registry and the DSP
// chain share. Ported from Custom-Studio-Tape/native/Source/Plugin/
// PluginProcessor.cpp (catalog handling) and Slots.h.

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "TapeMachineApi.h"

namespace tape
{
    /* The UI's SlotName union, in the order the source processor builds the
       chain (knobSet is cosmetic and last). */
    namespace slots
    {
        inline constexpr int count = 11;

        const std::vector<std::string>& all();
        bool contains (const std::string& name);
    } // namespace slots

    struct MachineData
    {
        nlohmann::json catalog;
        nlohmann::json formulas;

        const nlohmann::json& machines() const;
    };

    /* Parses the embedded data on first use. Message thread only. */
    const MachineData& machineData();

    /* Registry id selected by default for a slot (the web product's
       DEFAULT_MACHINE_CONFIG). */
    std::string defaultIdFor (const std::string& slot);

    /* Every selectable id for a slot, in catalog order. */
    std::vector<std::string> componentIdsFor (const std::string& slot);

    /* Display label for a slot id (brand + model when the catalog has one). */
    std::string componentLabelFor (const std::string& slot, const std::string& id);

    /* The spec the DSP chain hands a component: family defaults merged with
       the component's own overrides (or the formula datasheet). */
    ComponentSpec makeSpecFor (const std::string& slot, const std::string& id);

    /* Choice helpers for the globals. */
    int indexOfSpeed (double speedIps);
    std::string eqStandardFromIndex (int index);
    int indexOfEqStandard (const std::string& text);
    int oversamplingFactorFor (int index);
} // namespace tape
