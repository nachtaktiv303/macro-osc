// SPDX-License-Identifier: MIT
//
// Bundled presets (SPEC 8, Presets). They live inside the .clap, so the preset-discovery provider declares one
// location of kind PLUGIN (no path), lists each preset with a load key, and names the plug-in it belongs to. The host
// passes the load key back to clap.preset-load (Synth::loadPreset). User presets are the host's business.
#include "plugins.h"
#include "synth.h"

#include <cstring>
#include <new>

namespace tpl
{

// Values in parameter-id order: Model (0-based engine index), Harmonics, Timbre, Morph, Decay, LPG colour, Level (dB).
// The later parameters (Octave, Timbre Mod, Morph Mod) are left out below, so they default to 0. Keys are stored by
// hosts: keep them once released, even if you rename a preset. Levels stay moderate on purpose.
const SynthPreset kSynthPresets[] = {
    {"soft-keys", "Soft Keys", {0, 0.40, 0.45, 0.30, 0.55, 0.40, -7}},       // Analog VCF (engine 0): the default voice
    {"lush-chords", "Lush Chords", {14, 0.50, 0.40, 0.60, 0.88, 0.55, -9}},  // Chord: slow, wide, soft
    {"fm-keys", "FM Keys", {10, 0.30, 0.35, 0.28, 0.50, 0.45, -8}},          // 2-OP FM: warm bell/key, low mod index
    {"modal-pluck", "Modal Pluck", {20, 0.45, 0.50, 0.40, 0.30, 0.30, -6}},  // Modal resonator: short plucked tone
    {"wave-pad", "Wave Pad", {13, 0.50, 0.50, 0.55, 0.85, 0.55, -9}},        // Wavetable: evolving sustained pad
    {"glass-bells", "Glass Bells", {12, 0.55, 0.60, 0.45, 0.65, 0.45, -9}},  // Harmonic: shimmering bell
};
const uint32_t kSynthPresetCount = sizeof kSynthPresets / sizeof kSynthPresets[0];

namespace
{
const clap_preset_discovery_provider_descriptor_t kProvider = {CLAP_VERSION_INIT, "org.nachtaktiv.macro-osc-presets",
                                                               "Macro Osc presets", "nachtaktiv"};

struct Provider
{
    clap_preset_discovery_provider_t clap;
    const clap_preset_discovery_indexer_t* indexer;
};

bool providerInit(const clap_preset_discovery_provider_t* p)
{
    const auto* indexer = static_cast<Provider*>(p->provider_data)->indexer;
    const clap_preset_discovery_location_t location = {CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT, "Macro Osc",
                                                       CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr};
    return indexer->declare_location(indexer, &location);
}

void providerDestroy(const clap_preset_discovery_provider_t* p)
{
    delete static_cast<Provider*>(p->provider_data);
}

bool providerMetadata(const clap_preset_discovery_provider_t*, uint32_t kind, const char* location,
                      const clap_preset_discovery_metadata_receiver_t* receiver)
{
    if (kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN || location)
        return false;
    const clap_universal_plugin_id_t synth = {"clap", kSynthDescriptor.id};
    for (uint32_t i = 0; i < kSynthPresetCount; ++i)
    {
        if (! receiver->begin_preset(receiver, kSynthPresets[i].name, kSynthPresets[i].key))
            break; // the host wants no more
        receiver->add_plugin_id(receiver, &synth); // only for Template Synth (a host lists it there alone)
        receiver->set_flags(receiver, CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
    }
    return true;
}

const void* providerExtension(const clap_preset_discovery_provider_t*, const char*)
{
    return nullptr;
}

uint32_t factoryCount(const clap_preset_discovery_factory_t*)
{
    return 1;
}

const clap_preset_discovery_provider_descriptor_t* factoryDescriptor(const clap_preset_discovery_factory_t*,
                                                                     uint32_t index)
{
    return index == 0 ? &kProvider : nullptr;
}

const clap_preset_discovery_provider_t* factoryCreate(const clap_preset_discovery_factory_t*,
                                                      const clap_preset_discovery_indexer_t* indexer, const char* id)
{
    if (! indexer || std::strcmp(id, kProvider.id) != 0)
        return nullptr;
    auto* p = new (std::nothrow) Provider{};
    if (! p)
        return nullptr;
    p->indexer = indexer;
    p->clap = {&kProvider, p, providerInit, providerDestroy, providerMetadata, providerExtension};
    return &p->clap;
}
} // namespace

const clap_preset_discovery_factory_t kPresetDiscoveryFactory = {factoryCount, factoryDescriptor, factoryCreate};

} // namespace tpl
