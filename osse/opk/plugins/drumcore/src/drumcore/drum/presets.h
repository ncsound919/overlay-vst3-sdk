// drum/presets.h - factory patches, compiled into the binary.
#pragma once

#include <string>
#include <vector>

#include "drum/spec.h"

namespace drum {

const std::vector<Patch>& factoryPresets();
const Patch* findPreset(const std::string& name);

}  // namespace drum
