#pragma once

// Port-local parameter ids for the OPK vocal-prep build.
//
// They mirror the lowercase OPK parameter names. The Vox parameters that do
// not exist in this port's params.json yet are reserved here so the shared DSP
// (SmartEngine) compiles unchanged; they become real parameters when the Vox
// surface is ported.
namespace vocalprep::ids
{
inline constexpr const char* Gain     = "gain";
inline constexpr const char* InAuto   = "in_auto";
inline constexpr const char* Amount   = "amount";
inline constexpr const char* NrAuto   = "nr_auto";
inline constexpr const char* ResDepth = "res_depth";
inline constexpr const char* RideAuto = "ride_auto";
inline constexpr const char* Target   = "ride_target";
inline constexpr const char* PreModel = "pre_model";
inline constexpr const char* PreChar  = "pre_char";
} // namespace vocalprep::ids
