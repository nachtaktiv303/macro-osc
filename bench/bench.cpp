// SPDX-License-Identifier: MIT
//
// A tiny relative benchmark for Macro Osc: load the .clap, hold N notes (the worst case — every voice sounding every
// block), render many 64-frame blocks and report how long the audio work took against real time. This is the
// "desktop first" step of docs/performance.md: it says nothing about the unit's absolute timing, but it shows the
// per-voice cost and whether voices scale linearly. Build and run it on a native core, never under qemu.
//
//   bench <path.clap> <notes> <seconds>
#include <clap/clap.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <vector>

namespace
{
const void* hostGetExtension(const clap_host_t*, const char*) { return nullptr; }
void hostNoop(const clap_host_t*) {}

constexpr uint32_t kFrames = 64;
constexpr double kRate = 44100.0;

// An input event list over a plain buffer: a model-select parameter value, then the note-ons, all at block 0.
struct AnyEv
{
    union
    {
        clap_event_header_t h;
        clap_event_note_t note;
        clap_event_param_value_t param;
        clap_event_param_mod_t mod;
    };
};
std::vector<AnyEv> g_events;
uint32_t evSize(const clap_input_events_t*) { return static_cast<uint32_t>(g_events.size()); }
const clap_event_header_t* evGet(const clap_input_events_t*, uint32_t i) { return &g_events[i].h; }
bool outPush(const clap_output_events_t*, const clap_event_header_t*) { return true; }
} // namespace

int main(int argc, char** argv)
{
    if (argc < 4)
    {
        std::fprintf(stderr, "usage: %s <path.clap> <notes> <seconds>\n", argv[0]);
        return 2;
    }
    const char* path = argv[1];
    const int notes = std::atoi(argv[2]);
    const double seconds = std::atof(argv[3]);
    const int model = argc > 4 ? std::atoi(argv[4]) : 0;        // Plaits engine 0..23 (kModel param id = 1)
    const int modId = argc > 5 ? std::atoi(argv[5]) : 0;        // optional: param id to modulate (0 = none)
    const double modAmt = argc > 6 ? std::atof(argv[6]) : 0.0;  // optional: PARAM_MOD amount

    void* lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (! lib)
    {
        std::fprintf(stderr, "dlopen failed: %s\n", dlerror());
        return 1;
    }
    auto* entry = static_cast<const clap_plugin_entry_t*>(dlsym(lib, "clap_entry"));
    if (! entry)
    {
        std::fprintf(stderr, "no clap_entry\n");
        return 1;
    }
    entry->init(path);
    const auto* factory = static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    const clap_plugin_descriptor_t* desc = factory->get_plugin_descriptor(factory, 0);

    clap_host_t host{};
    host.clap_version = CLAP_VERSION_INIT;
    host.name = "bench";
    host.version = "1";
    host.vendor = "";
    host.url = "";
    host.get_extension = hostGetExtension;
    host.request_restart = hostNoop;
    host.request_process = hostNoop;
    host.request_callback = hostNoop;

    const clap_plugin_t* plugin = factory->create_plugin(factory, &host, desc->id);
    plugin->init(plugin);
    if (! plugin->activate(plugin, kRate, kFrames, kFrames))
    {
        std::fprintf(stderr, "activate failed\n");
        return 1;
    }
    plugin->start_processing(plugin);

    // Select the engine (kModel, param id 1), then hold `notes` keys from the first block on: every voice stays busy
    // for the whole run (worst case). All events sit at block 0.
    {
        AnyEv e{};
        e.param.header = {sizeof e.param, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
        e.param.param_id = 1; // kModel
        e.param.note_id = -1;
        e.param.port_index = -1;
        e.param.channel = -1;
        e.param.key = -1;
        e.param.value = model;
        g_events.push_back(e);
    }
    if (modId > 0)
    {
        AnyEv e{};
        e.mod.header = {sizeof e.mod, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_MOD, 0};
        e.mod.param_id = static_cast<clap_id>(modId);
        e.mod.note_id = -1;
        e.mod.port_index = -1;
        e.mod.channel = -1;
        e.mod.key = -1;
        e.mod.amount = modAmt;
        g_events.push_back(e);
    }
    for (int i = 0; i < notes; ++i)
    {
        AnyEv e{};
        e.note.header = {sizeof e.note, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_ON, 0};
        e.note.key = 36 + i; // spread across keys so the oscillators run at different rates
        e.note.channel = 0;
        e.note.port_index = 0;
        e.note.note_id = i;
        e.note.velocity = 1.0;
        g_events.push_back(e);
    }

    float left[kFrames], right[kFrames];
    float* chans[2] = {left, right};
    clap_audio_buffer_t out{};
    out.data32 = chans;
    out.channel_count = 2;

    clap_input_events_t in{nullptr, evSize, evGet};
    clap_output_events_t outEv{nullptr, outPush};

    clap_process_t p{};
    p.audio_outputs = &out;
    p.audio_outputs_count = 1;
    p.in_events = &in;
    p.out_events = &outEv;
    p.frames_count = kFrames;

    const uint64_t blocks = static_cast<uint64_t>(seconds * kRate / kFrames);
    double sink = 0.0; // keep the optimiser from dropping the render
    auto t0 = std::chrono::steady_clock::now();
    for (uint64_t b = 0; b < blocks; ++b)
    {
        p.steady_time = static_cast<int64_t>(b * kFrames);
        plugin->process(plugin, &p);
        g_events.clear(); // the note-ons applied in block 0; no more events after
        sink += left[0] + right[kFrames - 1];
    }
    auto t1 = std::chrono::steady_clock::now();

    plugin->stop_processing(plugin);
    plugin->deactivate(plugin);
    plugin->destroy(plugin);
    entry->deinit();
    dlclose(lib);

    const double elapsed = std::chrono::duration<double>(t1 - t0).count();
    const double audio = static_cast<double>(blocks) * kFrames / kRate;
    const double rt = elapsed / audio * 100.0;              // % of real time spent on audio work
    const double perVoice = notes > 0 ? rt / notes : 0.0;   // % of real time per sounding voice
    std::printf("model %2d, %2d voices: %6.3f%% RT  (%.4f%%/voice)  [%.3f s work, sink %.1f]\n", model, notes, rt,
                perVoice, elapsed, sink);
    return 0;
}
