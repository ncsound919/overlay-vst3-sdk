# SuperComp DSP static library.
# JUCE-agnostic circuit-based dynamics core; plugin layer bridges JUCE/APVTS.

set(SUPERCOMP_DSP_HEADERS
    SuperCompDSP.h
    core/Decibels.h
    core/DenormalGuard.h
    core/PresetState.h
    core/SmoothedParam.h
    core/OversamplingManager.h
    dynamics/AutoGain.h
    dynamics/CompressorTypes.h
    dynamics/Detector.h
    dynamics/GainComputer.h
    dynamics/ICompressorModel.h
    dynamics/LookaheadDelay.h
    dynamics/SidechainFilter.h
    calibration/CalibrationProfile.h
    calibration/CalibrationLoader.h
    calibration/CalibrationSchema.h
    metering/MeteringCollector.h
    elements/FetVvr.h
    elements/OptoLdr.h
    elements/VariMu.h
    elements/VcaGain.h
    elements/DiodeBridge.h
    color/TransformerSaturator.h
    models/ModelParamMap.h
    models/ModelModeTables.h
    models/ModelRegistry.h
    models/Ua1176Model.h
    models/La2aModel.h
    models/La3aModel.h
    models/Cl1bModel.h
    models/Fairchild670Model.h
    models/ManleyVariMuModel.h
    models/SslGBusModel.h
    models/Dbx160Model.h
    models/Api2500Model.h
    models/Neve33609Model.h
)

set(SUPERCOMP_DSP_SOURCES
    core/OversamplingManager.cpp
    calibration/CalibrationLoader.cpp
    calibration/CalibrationSchema.cpp
    dynamics/GainComputer.cpp
    dynamics/Detector.cpp
    dynamics/LookaheadDelay.cpp
    dynamics/SidechainFilter.cpp
    elements/FetVvr.cpp
    elements/OptoLdr.cpp
    elements/VariMu.cpp
    elements/VcaGain.cpp
    elements/DiodeBridge.cpp
    color/TransformerSaturator.cpp
    models/ModelModeTables.cpp
    models/ModelRegistry.cpp
    models/Ua1176Model.cpp
    models/La2aModel.cpp
    models/La3aModel.cpp
    models/Cl1bModel.cpp
    models/Fairchild670Model.cpp
    models/ManleyVariMuModel.cpp
    models/SslGBusModel.cpp
    models/Dbx160Model.cpp
    models/Api2500Model.cpp
    models/Neve33609Model.cpp
)

add_library(supercomp_dsp STATIC ${SUPERCOMP_DSP_HEADERS} ${SUPERCOMP_DSP_SOURCES})
add_library(SuperComp::dsp ALIAS supercomp_dsp)

target_include_directories(supercomp_dsp
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>
        $<INSTALL_INTERFACE:include>
)

target_compile_features(supercomp_dsp PUBLIC cxx_std_17)

if (MSVC)
    target_compile_options(supercomp_dsp PRIVATE /W4 /permissive- /Zc:__cplusplus)
else()
    target_compile_options(supercomp_dsp PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Phase 2/T3 blocks land here: metering FIFO, richer calibration, HD device models.
set_target_properties(supercomp_dsp PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_EXTENSIONS OFF
)
