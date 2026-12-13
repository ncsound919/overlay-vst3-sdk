#pragma once

// AAX adapter for opk::Plugin. The data model (OpkAaxProcessor) owns the OPK
// instance; the algorithm callback (ProcessFunction) renders it. The two sides
// share only atomics through Shared, so the audio thread never allocates.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "AAX.h"
#include "AAX_CEffectParameters.h"
#include "opk/params.h"
#include "opk/plugin.h"

namespace opk::aax {

// Identity used by the effect descriptor and the state chunk.
inline constexpr AAX_CTypeID kManufacturerID = 'OvlY';
inline constexpr AAX_CTypeID kProductID = 'OSSE';
inline constexpr AAX_CTypeID kNativePlugInID = 'HAaX';
inline constexpr AAX_CTypeID kOpkChunkID = 'OPKS';
inline constexpr std::size_t kMaxChunkSize = 16 * 1024;
// AAX Native buffer sizes are host-defined; prepare for the largest common
// HDX/Native block so block-size changes never exceed the prepared maximum.
inline constexpr int kAdapterMaxBlockSize = 4096;

// Shared between the data model and the algorithm callback.
struct Shared {
    Shared() noexcept;

    opk::Plugin* plugin = nullptr;
    int numParams = 0;
    int numChannels = 2;

    std::atomic<float> values[opk::kMaxParams];
    std::atomic<bool> dirty[opk::kMaxParams];
    std::atomic<std::int64_t> samplePosition{0};
};

// Fields the AAX host fills for the algorithm callback. Data-port fields are
// pointers to host-managed packet buffers.
struct AlgorithmContext {
    const std::int32_t* mBypassP = nullptr;
    float* mParamP = nullptr; // packet payload; values are applied via Shared
    Shared** mSharedP = nullptr;
    const float* const* mInputPP = nullptr;
    float* const* mOutputPP = nullptr;
    const std::int32_t* mBufferSizeP = nullptr;
    const AAX_CSampleRate* mSampleRateP = nullptr;
};

enum PortID : AAX_CFieldIndex {
    eAlgPortID_BypassIn = AAX_FIELD_INDEX(AlgorithmContext, mBypassP),
    eAlgPortID_ParamIn = AAX_FIELD_INDEX(AlgorithmContext, mParamP),
    eAlgPortID_SharedIn = AAX_FIELD_INDEX(AlgorithmContext, mSharedP),
    eAlgFieldID_AudioIn = AAX_FIELD_INDEX(AlgorithmContext, mInputPP),
    eAlgFieldID_AudioOut = AAX_FIELD_INDEX(AlgorithmContext, mOutputPP),
    eAlgFieldID_BufferSize = AAX_FIELD_INDEX(AlgorithmContext, mBufferSizeP),
    eAlgFieldID_SampleRate = AAX_FIELD_INDEX(AlgorithmContext, mSampleRateP),
};

// Algorithm callback registered with AddProcessProc_Native.
void AAX_CALLBACK ProcessFunction(AlgorithmContext* const instances[], const void* instancesEnd);

// Core of the algorithm callback, separated so it can be unit-tested without
// an AAX host. Audio thread only: no allocation, no locks.
void RenderBlock(Shared& shared, const float* const* input, float* const* output,
                 std::int32_t frames, const std::int32_t* bypass,
                 const AAX_CSampleRate* sampleRate) noexcept;

// AAX data model around one opk::Plugin.
class OpkAaxProcessor final : public AAX_CEffectParameters {
  public:
    explicit OpkAaxProcessor(std::unique_ptr<opk::Plugin> plugin);
    ~OpkAaxProcessor() override;

    AAX_Result EffectInit() AAX_OVERRIDE;

    AAX_Result GetChunkSize(AAX_CTypeID chunkID, uint32_t* oSize) const AAX_OVERRIDE;
    AAX_Result GetChunk(AAX_CTypeID chunkID, AAX_SPlugInChunk* oChunk) const AAX_OVERRIDE;
    AAX_Result SetChunk(AAX_CTypeID chunkID, const AAX_SPlugInChunk* iChunk) AAX_OVERRIDE;

    opk::Plugin& plugin() noexcept { return *plugin_; }
    const opk::Plugin& plugin() const noexcept { return *plugin_; }

  private:
    AAX_Result UpdatePacket_Param(AAX_CParamID paramID, AAX_CPacket& ioPacket);
    AAX_Result UpdatePacket_Shared(AAX_CPacket& ioPacket);

    opk::ParamIndex findParam(const char* paramID) const noexcept;
    bool savePluginState(std::byte* destination, std::size_t capacity,
                         std::size_t& written) const noexcept;

    std::unique_ptr<opk::Plugin> plugin_;
    mutable Shared shared_;

    // Owns the strings handed to AAX as C strings.
    std::array<std::string, opk::kMaxParams> paramIds_{};
    std::array<std::string, opk::kMaxParams> paramNames_{};
};

} // namespace opk::aax
