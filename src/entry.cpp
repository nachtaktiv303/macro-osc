// SPDX-License-Identifier: MIT
//
// The .clap file's one exported symbol, clap_entry (SPEC 1, Format and binary). It hands out the plug-in factory,
// here with two plug-ins in one file, and the preset-discovery factory (SPEC 8, Presets).
#include "plugins.h"

#include <cstring>

namespace
{
const clap_plugin_descriptor_t* const kPlugins[] = {&tpl::kSynthDescriptor};
constexpr uint32_t kPluginCount = sizeof kPlugins / sizeof kPlugins[0];

uint32_t pluginCount(const clap_plugin_factory_t*)
{
    return kPluginCount;
}

const clap_plugin_descriptor_t* pluginDescriptor(const clap_plugin_factory_t*, uint32_t index)
{
    return index < kPluginCount ? kPlugins[index] : nullptr;
}

// A host may make any number of instances, from any number of hosts in one process, keep some that are never
// activated, and destroy them at any time: each instance keeps all of its state in its own object, nothing in globals.
const clap_plugin_t* createPlugin(const clap_plugin_factory_t*, const clap_host_t* host, const char* id)
{
    if (! host || ! id || ! clap_version_is_compatible(host->clap_version))
        return nullptr;
    if (! std::strcmp(id, tpl::kSynthDescriptor.id))
        return tpl::createSynth(host);
    return nullptr;
}

const clap_plugin_factory_t kPluginFactory = {pluginCount, pluginDescriptor, createPlugin};

// init and deinit come in pairs, once per process for the loaded file (SPEC 10, Threads and lifecycle).
// Nothing to set up here.
bool entryInit(const char*)
{
    return true;
}
void entryDeinit() {}

const void* entryFactory(const char* id)
{
    if (! std::strcmp(id, CLAP_PLUGIN_FACTORY_ID))
        return &kPluginFactory;
    if (! std::strcmp(id, CLAP_PRESET_DISCOVERY_FACTORY_ID) ||
        ! std::strcmp(id, CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT))
        return &tpl::kPresetDiscoveryFactory;
    return nullptr;
}
} // namespace

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = {CLAP_VERSION_INIT, entryInit, entryDeinit, entryFactory};
