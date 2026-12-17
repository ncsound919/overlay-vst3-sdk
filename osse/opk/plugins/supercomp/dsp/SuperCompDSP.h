#pragma once

// Umbrella include for SuperComp DSP core.
// Public, JUCE-agnostic DSP surface for the circuit-based SuperComp engine.
// Keep this header stable: plugin/host layers may depend on it.

// Core utilities
#include "core/Decibels.h"
#include "core/DenormalGuard.h"
#include "core/PresetState.h"
#include "core/SmoothedParam.h"
#include "core/OversamplingManager.h"

// Dynamics/contracts
#include "dynamics/AutoGain.h"
#include "dynamics/CompressorTypes.h"
#include "dynamics/Detector.h"
#include "dynamics/GainComputer.h"
#include "dynamics/ICompressorModel.h"
#include "dynamics/LookaheadDelay.h"
#include "dynamics/SidechainFilter.h"

// Calibration
#include "calibration/CalibrationProfile.h"
#include "calibration/CalibrationSchema.h"
#include "calibration/CalibrationLoader.h"

// Metering
#include "metering/MeteringCollector.h"

// T2 device blocks
#include "elements/FetVvr.h"
#include "elements/OptoLdr.h"
#include "elements/VariMu.h"
#include "elements/VcaGain.h"
#include "elements/DiodeBridge.h"

// Color/saturation
#include "color/TransformerSaturator.h"

// Models
#include "models/ModelParamMap.h"
#include "models/ModelRegistry.h"
#include "models/Ua1176Model.h"
#include "models/La2aModel.h"
#include "models/La3aModel.h"
#include "models/Cl1bModel.h"
#include "models/Fairchild670Model.h"
#include "models/ManleyVariMuModel.h"
#include "models/SslGBusModel.h"
#include "models/Dbx160Model.h"
#include "models/Api2500Model.h"
#include "models/Neve33609Model.h"
