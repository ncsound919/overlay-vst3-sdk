// CLAP entry for the HelloAnalog example. One factory, one plugin.
// The OPK adapter does the work; this file only supplies identity.

#include <cstring>
#include <memory>

#include "HelloAnalog.h"
#include "OpkClapPlugin.h"
#include "clap/clap.h"
#include "opk/version.h"

namespace {

const char* const kFeatures[] = {
    CLAP_PLUGIN_FEATURE_AUDIO_EFFECT,
    CLAP_PLUGIN_FEATURE_STEREO,
    nullptr,
};

const clap_plugin_descriptor_t kDescriptor = {
    CLAP_VERSION_INIT,
    "com.overlay.hello-analog",
    "Hello Analog",
    "Overlay",
    "",
    "",
    "",
    OPK_VERSION_STRING,
    "OPK analog example",
    kFeatures,
};

std::uint32_t pluginCount(const clap_plugin_factory_t*)
{
    return 1;
}

const clap_plugin_descriptor_t* pluginDescriptor(const clap_plugin_factory_t*,
                                                 std::uint32_t index)
{
    return index == 0 ? &kDescriptor : nullptr;
}

const clap_plugin_t* createPlugin(const clap_plugin_factory_t*, const clap_host_t* host,
                                  const char* pluginId)
{
    if (!pluginId || std::strcmp(pluginId, kDescriptor.id) != 0) return nullptr;
    return opk::clap::OpkClapPlugin::create(
        host, &kDescriptor, std::make_unique<opk::examples::HelloAnalog>());
}

const clap_plugin_factory_t kFactory = {
    pluginCount,
    pluginDescriptor,
    createPlugin,
};

bool entryInit(const char*)
{
    return true;
}

void entryDeinit() {}

const void* entryGetFactory(const char* factoryId)
{
    return (factoryId && std::strcmp(factoryId, CLAP_PLUGIN_FACTORY_ID) == 0) ? &kFactory
                                                                             : nullptr;
}

} // namespace

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
    CLAP_VERSION_INIT,
    entryInit,
    entryDeinit,
    entryGetFactory,
};
