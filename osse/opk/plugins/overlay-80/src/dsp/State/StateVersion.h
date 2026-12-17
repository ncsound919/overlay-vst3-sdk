#pragma once

namespace overlay80::state
{
// Schema version of the APVTS state XML written by getStateInformation().
//
// Files saved before versioning existed have no "stateVersion" property and
// are treated as version 1. Bump kCurrentVersion when a parameter is renamed
// or removed, or when a non-parameter child tree (MODULATION, ARP) changes
// shape, and add the matching migration step to migrateState() in
// PluginProcessor.cpp. A build refuses states newer than it understands
// instead of silently misreading them.
inline constexpr int kCurrentVersion = 1;
inline constexpr const char* kVersionProperty = "stateVersion";
} // namespace overlay80::state
