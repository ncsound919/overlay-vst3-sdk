#include "Components.h"

namespace tape
{
std::unique_ptr<TapeComponent> ComponentFactory::create (const ComponentSpec& spec,
                                                         const nlohmann::json& globals)
{
    if (spec.slot == "chassis")
        return makeChassis (spec, globals);

    if (spec.slot == "transport")
        return makeTransport (spec, globals);

    if (spec.slot == "capstan")
        return makeCapstan (spec, globals);

    if (spec.slot == "eraseHead")
        return makeEraseHead (spec, globals);

    if (spec.slot == "recordHead")
        return makeRecordHead (spec, globals);

    if (spec.slot == "playHead")
        return makePlayHead (spec, globals);

    if (spec.slot == "preampIn")
        return makePreampIn (spec, globals);

    if (spec.slot == "preampOut")
        return makePreampOut (spec, globals);

    if (spec.slot == "tapeFormula")
        return makeTapeFormula (spec, globals);

    if (spec.slot == "meterBridge")
        return makeMeterBridge (spec, globals);

    if (spec.slot == "knobSet")
        return makeKnobSet (spec, globals);

    return nullptr;
}
} // namespace tape
