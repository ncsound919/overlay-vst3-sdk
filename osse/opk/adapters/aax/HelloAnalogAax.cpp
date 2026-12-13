// Hello Analog as an AAX Native plug-in. Registers the algorithm component,
// the OPK data model and the effect metadata with Avid's host.

#include <cstdint>
#include <memory>

#include "AAX.h"
#include "AAX_Errors.h"
#include "AAX_Exception.h"
#include "AAX_ICollection.h"
#include "AAX_IComponentDescriptor.h"
#include "AAX_IEffectDescriptor.h"
#include "AAX_IPropertyMap.h"

#include "HelloAnalog.h"
#include "OpkAaxProcessor.h"

namespace {

const AAX_CEffectID kEffectID = "com.overlay.opk.helloanalog";

// AAX stores proc pointers as void*; the SDK examples do the same cast.
AAX_CEffectParameters* AAX_CALLBACK CreateHelloAnalog() {
    return new opk::aax::OpkAaxProcessor(std::make_unique<opk::examples::HelloAnalog>());
}

AAX_Result DescribeAlgorithmComponent(AAX_IComponentDescriptor* outDesc) {
    AAX_CheckedResult err;

    err = outDesc->AddAudioIn(opk::aax::eAlgFieldID_AudioIn);
    err = outDesc->AddAudioOut(opk::aax::eAlgFieldID_AudioOut);
    err = outDesc->AddAudioBufferLength(opk::aax::eAlgFieldID_BufferSize);
    err = outDesc->AddSampleRate(opk::aax::eAlgFieldID_SampleRate);

    err = outDesc->AddDataInPort(opk::aax::eAlgPortID_BypassIn, sizeof(std::int32_t));
    err = outDesc->AddDataInPort(opk::aax::eAlgPortID_ParamIn, sizeof(float));
    err = outDesc->AddDataInPort(opk::aax::eAlgPortID_SharedIn, sizeof(opk::aax::Shared*));

    AAX_IPropertyMap* const properties = outDesc->NewPropertyMap();
    if (!properties) return AAX_ERROR_NULL_OBJECT;

    err = properties->AddProperty(AAX_eProperty_ManufacturerID, opk::aax::kManufacturerID);
    err = properties->AddProperty(AAX_eProperty_ProductID, opk::aax::kProductID);
    err = properties->AddProperty(AAX_eProperty_CanBypass, true);
    err = properties->AddProperty(AAX_eProperty_UsesClientGUI, false);
    err = properties->AddProperty(AAX_eProperty_InputStemFormat, AAX_eStemFormat_Stereo);
    err = properties->AddProperty(AAX_eProperty_OutputStemFormat, AAX_eStemFormat_Stereo);
    err = properties->AddProperty(AAX_eProperty_PlugInID_Native, opk::aax::kNativePlugInID);

    err = outDesc->AddProcessProc_Native(opk::aax::ProcessFunction, properties);

    return err;
}

AAX_Result DescribeEffect(AAX_IEffectDescriptor* outDescriptor) {
    AAX_CheckedResult err;

    AAX_IComponentDescriptor* const component = outDescriptor->NewComponentDescriptor();
    if (!component) return AAX_ERROR_NULL_OBJECT;

    err = outDescriptor->AddName("Hello Analog");
    err = outDescriptor->AddName("HelloAnalog");
    err = outDescriptor->AddCategory(AAX_ePlugInCategory_Harmonic);

    err = component->Clear();
    err = DescribeAlgorithmComponent(component);
    err = outDescriptor->AddComponent(component);

    err = outDescriptor->AddProcPtr(reinterpret_cast<void*>(CreateHelloAnalog),
                                    kAAX_ProcPtrID_Create_EffectParameters);

    return err;
}

} // namespace

// Called by AAXLibrary's AAX_Init.cpp.
AAX_Result GetEffectDescriptions(AAX_ICollection* outCollection) {
    AAX_CheckedResult err;

    AAX_IEffectDescriptor* const descriptor = outCollection->NewDescriptor();
    if (!descriptor) return AAX_ERROR_NULL_OBJECT;

    AAX_SWALLOW_MULT(err = DescribeEffect(descriptor);
                     err = outCollection->AddEffect(kEffectID, descriptor););

    err = outCollection->SetManufacturerName("Overlay");
    err = outCollection->AddPackageName("Hello Analog");
    err = outCollection->SetPackageVersion(0x000100);

    return err;
}
