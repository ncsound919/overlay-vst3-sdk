#pragma once

// Neural Capture: the embedded GRU + dense tape snapshot from Custom-Studio-
// Tape/native/Source/Plugin/NeuralCapture.cpp, re-expressed without RTNeural.
//
// The model graph is the same (torch state dict: gru.weight_ih_l0,
// gru.weight_hh_l0, gru.bias_ih_l0, gru.bias_hh_l0, out.weight, out.bias) and
// the linearly-interpolated recurrence correction matches RTNeural's
// SampleRateCorrectionMode::LinInterp, so a 44.1 kHz checkpoint runs at higher
// host rates without retraining.

#include <memory>
#include <string>

#include <nlohmann/json.hpp>

#include "TapeMachineApi.h"

namespace tape
{
    /* Builds the Neural Capture component for "maxell" or "scotch". Returns
       nullptr when the embedded checkpoint cannot be loaded. */
    std::unique_ptr<TapeComponent> makeNeuralCapture (const nlohmann::json& globals,
                                                      const std::string& tapeName);
} // namespace tape
