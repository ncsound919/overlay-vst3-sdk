#pragma once

#include "mpc3000/commands.h"
#include "mpc3000/types.h"

#include <cstdint>
#include <string>
#include <vector>

namespace mpc3000 {

// Minimal JSON bridge for the UI protocol. This is intentionally narrow: it
// parses only the message shapes the engine needs and emits compact JSON for
// engine events. It has no third-party dependency so it can be tested in the
// engine test suite.
class ProtocolBridge {
public:
  // Parses a UI JSON message and returns zero or more EngineCommands.
  // Unknown/invalid messages are ignored (returns empty vector).
  std::vector<EngineCommand> parseUiMessage(const std::string& json) const;

  // Serializes an EngineEvent into a protocol JSON envelope.
  std::string serializeEvent(const EngineEvent& event, uint64_t seq, const std::string& protocolVersion) const;
};

} // namespace mpc3000
