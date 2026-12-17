#pragma once

#include "TapeMachineApi.h"

namespace tape
{
    /* Per-slot factories. Each one reads only its ComponentSpec params plus the
       machine globals it is documented to scale by. */
    std::unique_ptr<TapeComponent> makeChassis (const ComponentSpec&, const nlohmann::json& globals);
    std::unique_ptr<TapeComponent> makeTransport (const ComponentSpec&, const nlohmann::json& globals);
    std::unique_ptr<TapeComponent> makeCapstan (const ComponentSpec&, const nlohmann::json& globals);
    std::unique_ptr<TapeComponent> makeEraseHead (const ComponentSpec&, const nlohmann::json& globals);
    std::unique_ptr<TapeComponent> makeRecordHead (const ComponentSpec&, const nlohmann::json& globals);
    std::unique_ptr<TapeComponent> makePlayHead (const ComponentSpec&, const nlohmann::json& globals);
    std::unique_ptr<TapeComponent> makePreampIn (const ComponentSpec&, const nlohmann::json& globals);
    std::unique_ptr<TapeComponent> makePreampOut (const ComponentSpec&, const nlohmann::json& globals);
    std::unique_ptr<TapeComponent> makeTapeFormula (const ComponentSpec&, const nlohmann::json& globals);
    std::unique_ptr<TapeComponent> makeMeterBridge (const ComponentSpec&, const nlohmann::json& globals);

    /* Replay de-emphasis for the eqStandard global. Not a swappable slot: the
       processor inserts it right after the play head. */
    std::unique_ptr<TapeComponent> makeReplayEq (const nlohmann::json& globals);

    /* Summing/master section: transformer stages, glue compressor, calibrated
       THD and the track-density noise/crosstalk model. Appended after the
       machine chain in Master role. */
    std::unique_ptr<TapeComponent> makeSummingMaster (const nlohmann::json& globals);

    /* Cosmetic slot: bit-exact bypass. */
    std::unique_ptr<TapeComponent> makeKnobSet (const ComponentSpec&, const nlohmann::json& globals);
} // namespace tape
