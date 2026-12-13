#include "OpkAaxProcessor.h"

#include <cstring>
#include <span>
#include <utility>

#include "AAX_CBinaryDisplayDelegate.h"
#include "AAX_CBinaryTaperDelegate.h"
#include "AAX_CLinearTaperDelegate.h"
#include "AAX_CNumberDisplayDelegate.h"
#include "AAX_CParameter.h"
#include "AAX_CString.h"
#include "AAX_Errors.h"
#include "AAX_IController.h"
#include "opk/defaults.h"

namespace opk::aax {

Shared::Shared() noexcept {
    for (int i = 0; i < opk::kMaxParams; ++i) {
        values[i].store(0.0f, std::memory_order_relaxed);
        dirty[i].store(false, std::memory_order_relaxed);
    }
}

// ---------------------------------------------------------------------------
// Algorithm callback: audio thread, no allocation, no locks.
// ---------------------------------------------------------------------------
void RenderBlock(Shared& shared, const float* const* input, float* const* output,
                 const std::int32_t frames, const std::int32_t* bypass,
                 const AAX_CSampleRate* sampleRate) noexcept {
    if (!shared.plugin || frames <= 0 || !input || !output) return;

    // AAX hands input and output as separate buffers; OPK processes in place.
    // Copy first so bypass still leaves valid output.
    const int channels = shared.numChannels;
    for (int channel = 0; channel < channels; ++channel) {
        float* const out = output[channel];
        const float* const in = input[channel];
        if (out && in && out != in) {
            std::memcpy(out, in, sizeof(float) * static_cast<std::size_t>(frames));
        }
    }

    if (bypass && *bypass != 0) return;

    // Apply parameter changes once per block. paramChanged() is noexcept and
    // RT-safe by contract.
    for (int i = 0; i < shared.numParams; ++i) {
        if (shared.dirty[i].exchange(false, std::memory_order_acquire)) {
            shared.plugin->paramChanged(i, shared.values[i].load(std::memory_order_relaxed));
        }
    }

    float* channelPointers[2] = {output[0], channels > 1 ? output[1] : nullptr};
    if (!channelPointers[0]) return;
    const opk::AudioBlock audio{channelPointers, channels, frames};

    opk::ProcessContext processContext;
    processContext.sampleRate = sampleRate ? static_cast<double>(*sampleRate) : kDefaultSampleRate;
    processContext.maxBlockSize = frames;
    processContext.samplePosition =
        shared.samplePosition.fetch_add(frames, std::memory_order_relaxed);

    shared.plugin->process(processContext, audio, {});
}

void AAX_CALLBACK ProcessFunction(AlgorithmContext* const instances[], const void* instancesEnd) {
    auto* end = static_cast<AlgorithmContext* const*>(instancesEnd);
    for (AlgorithmContext* const* walk = instances; walk < end; ++walk) {
        AlgorithmContext* const context = *walk;
        if (!context || !context->mSharedP || !context->mInputPP || !context->mOutputPP ||
            !context->mBufferSizeP) {
            continue;
        }
        Shared* const shared = *context->mSharedP;
        if (!shared) continue;

        RenderBlock(*shared, context->mInputPP, context->mOutputPP, *context->mBufferSizeP,
                    context->mBypassP, context->mSampleRateP);
    }
}

// ---------------------------------------------------------------------------
// Data model
// ---------------------------------------------------------------------------
OpkAaxProcessor::OpkAaxProcessor(std::unique_ptr<opk::Plugin> plugin)
    : plugin_(std::move(plugin)) {
    shared_.plugin = plugin_.get();
    shared_.numParams = plugin_ ? plugin_->params().size() : 0;
    for (int i = 0; i < shared_.numParams; ++i) {
        const opk::ParamInfo& info = plugin_->params().info(i);
        paramIds_[static_cast<std::size_t>(i)] = "opk." + std::string(info.id);
        paramNames_[static_cast<std::size_t>(i)] =
            std::string(info.name.empty() ? info.id : info.name);
        shared_.values[i].store(plugin_->paramValue(i), std::memory_order_relaxed);
    }
}

OpkAaxProcessor::~OpkAaxProcessor() = default;

AAX_Result OpkAaxProcessor::EffectInit() {
    if (!plugin_) return AAX_ERROR_NULL_OBJECT;

    AAX_Result result = AAX_CEffectParameters::EffectInit();
    if (result != AAX_SUCCESS) return result;

    // Master bypass. The same parameter also carries the Shared pointer to the
    // algorithm side: bypass is always dispatched before audio starts.
    {
        AAX_CString id = cDefaultMasterBypassID;
        std::unique_ptr<AAX_IParameter> parameter(new AAX_CParameter<bool>(
            id, AAX_CString("Master Bypass"), false, AAX_CBinaryTaperDelegate<bool>(),
            AAX_CBinaryDisplayDelegate<bool>("bypass", "on"), true));
        parameter->SetNumberOfSteps(2);
        parameter->SetType(AAX_eParameterType_Discrete);
        mParameterManager.AddParameter(parameter.release());
        mPacketDispatcher.RegisterPacket(id.CString(), eAlgPortID_BypassIn);
        mPacketDispatcher.RegisterPacket(id.CString(), eAlgPortID_SharedIn, this,
                                         &OpkAaxProcessor::UpdatePacket_Shared);
    }

    const opk::ParamRegistry& registry = plugin_->params();
    for (int i = 0; i < registry.size(); ++i) {
        const opk::ParamInfo& info = registry.info(i);
        AAX_CString id(paramIds_[static_cast<std::size_t>(i)].c_str());
        const AAX_CString name(paramNames_[static_cast<std::size_t>(i)].c_str());
        std::unique_ptr<AAX_IParameter> parameter(new AAX_CParameter<float>(
            id, name, info.defaultValue, AAX_CLinearTaperDelegate<float>(info.min, info.max),
            AAX_CNumberDisplayDelegate<float>(), info.automatable));
        parameter->SetNumberOfSteps(1000);
        parameter->SetType(AAX_eParameterType_Continuous);
        mParameterManager.AddParameter(parameter.release());
        mPacketDispatcher.RegisterPacket(id.CString(), eAlgPortID_ParamIn, this,
                                         &OpkAaxProcessor::UpdatePacket_Param);
    }

    // Prepare the DSP once at the host sample rate. The algorithm callback
    // passes the live sample rate on every block, so rate changes stay correct
    // for stateless/rate-parameterised DSP.
    AAX_CSampleRate sampleRate = static_cast<AAX_CSampleRate>(kDefaultSampleRate);
    if (Controller()) Controller()->GetSampleRate(&sampleRate);
    plugin_->prepare(opk::PrepareContext{static_cast<double>(sampleRate), kAdapterMaxBlockSize});

    return AAX_SUCCESS;
}

AAX_Result OpkAaxProcessor::UpdatePacket_Shared(AAX_CPacket& ioPacket) {
    *ioPacket.GetPtr<Shared*>() = &shared_;
    return AAX_SUCCESS;
}

AAX_Result OpkAaxProcessor::UpdatePacket_Param(AAX_CParamID paramID, AAX_CPacket&) {
    const opk::ParamIndex index = findParam(paramID);
    if (index == opk::kInvalidParam) return AAX_SUCCESS;

    AAX_IParameter* parameter = mParameterManager.GetParameterByID(paramID);
    if (!parameter) return AAX_SUCCESS;

    float value = 0.0f;
    if (parameter->GetValueAsFloat(&value)) {
        shared_.values[index].store(value, std::memory_order_relaxed);
        shared_.dirty[index].store(true, std::memory_order_release);
    }
    return AAX_SUCCESS;
}

opk::ParamIndex OpkAaxProcessor::findParam(const char* paramID) const noexcept {
    if (!paramID) return opk::kInvalidParam;
    const int count = plugin_ ? plugin_->params().size() : 0;
    for (int i = 0; i < count; ++i) {
        if (paramIds_[static_cast<std::size_t>(i)] == paramID) return i;
    }
    return opk::kInvalidParam;
}

bool OpkAaxProcessor::savePluginState(std::byte* destination, std::size_t capacity,
                                      std::size_t& written) const noexcept {
    if (!plugin_ || !destination) return false;
    opk::StateWriter writer(std::span<std::byte>(destination, capacity));
    plugin_->saveState(writer);
    if (!writer.finalize()) return false;
    written = writer.bytesWritten();
    return true;
}

AAX_Result OpkAaxProcessor::GetChunkSize(AAX_CTypeID chunkID, uint32_t* oSize) const {
    if (chunkID != kOpkChunkID || !oSize) return AAX_ERROR_INVALID_CHUNK_ID;

    std::array<std::byte, kMaxChunkSize> buffer{};
    std::size_t written = 0;
    if (!savePluginState(buffer.data(), buffer.size(), written)) {
        return AAX_ERROR_MALFORMED_CHUNK;
    }
    *oSize = static_cast<uint32_t>(written);
    return AAX_SUCCESS;
}

AAX_Result OpkAaxProcessor::GetChunk(AAX_CTypeID chunkID, AAX_SPlugInChunk* oChunk) const {
    if (chunkID != kOpkChunkID || !oChunk) return AAX_ERROR_INVALID_CHUNK_ID;

    std::array<std::byte, kMaxChunkSize> buffer{};
    std::size_t written = 0;
    if (!savePluginState(buffer.data(), buffer.size(), written)) {
        return AAX_ERROR_MALFORMED_CHUNK;
    }

    oChunk->fSize = static_cast<int32_t>(written);
    oChunk->fVersion = 1;
    oChunk->fManufacturerID = kManufacturerID;
    oChunk->fProductID = kProductID;
    oChunk->fPlugInID = kNativePlugInID;
    oChunk->fChunkID = kOpkChunkID;
    oChunk->fName[0] = 0;
    std::memcpy(oChunk->fData, buffer.data(), written);
    return AAX_SUCCESS;
}

AAX_Result OpkAaxProcessor::SetChunk(AAX_CTypeID chunkID, const AAX_SPlugInChunk* iChunk) {
    if (chunkID != kOpkChunkID || !iChunk) return AAX_ERROR_INVALID_CHUNK_ID;
    if (iChunk->fSize <= 0 || iChunk->fVersion > 1) return AAX_ERROR_MALFORMED_CHUNK;

    const auto* data = reinterpret_cast<const std::byte*>(iChunk->fData);
    opk::StateReader reader(
        std::span<const std::byte>(data, static_cast<std::size_t>(iChunk->fSize)));
    if (!reader.ok() || !plugin_->loadState(reader)) {
        return AAX_ERROR_MALFORMED_CHUNK;
    }

    // Reflect the restored state back into the host's parameter values.
    for (int i = 0; i < plugin_->params().size(); ++i) {
        const double normalised = plugin_->params().normalise(i, plugin_->paramValue(i));
        SetParameterNormalizedValue(paramIds_[static_cast<std::size_t>(i)].c_str(), normalised);
    }
    return AAX_SUCCESS;
}

} // namespace opk::aax
