// SPDX-License-Identifier: MIT
//
// A tiny off-target screenshot of Macro Osc's page: load the .clap, set a few parameters, hold three notes and run
// one block (so the voice lights come on), then call the org.sixteen.screen/2 render into a buffer and write it as a
// PPM. For eyeballing the layout on a desktop only — the real look is on the unit (docs/screen.md).
//
//   screenshot <path.clap> <out.ppm>
#include <clap/clap.h>
#include <sixteen/screen.h>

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

struct AnyEv
{
    union
    {
        clap_event_header_t h;
        clap_event_note_t note;
        clap_event_param_value_t param;
    };
};
std::vector<AnyEv> g_events;
uint32_t evSize(const clap_input_events_t*) { return static_cast<uint32_t>(g_events.size()); }
const clap_event_header_t* evGet(const clap_input_events_t*, uint32_t i) { return &g_events[i].h; }
bool outPush(const clap_output_events_t*, const clap_event_header_t*) { return true; }

void pushParam(clap_id id, double value)
{
    AnyEv e{};
    e.param.header = {sizeof e.param, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
    e.param.param_id = id;
    e.param.note_id = -1;
    e.param.port_index = -1;
    e.param.channel = -1;
    e.param.key = -1;
    e.param.value = value;
    g_events.push_back(e);
}
void pushNote(int key, int id)
{
    AnyEv e{};
    e.note.header = {sizeof e.note, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_ON, 0};
    e.note.key = key;
    e.note.channel = 0;
    e.note.port_index = 0;
    e.note.note_id = id;
    e.note.velocity = 1.0;
    g_events.push_back(e);
}
} // namespace

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: %s <path.clap> <out.ppm>\n", argv[0]);
        return 2;
    }
    const char* path = argv[1];
    const char* outPath = argv[2];

    void* lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (! lib)
    {
        std::fprintf(stderr, "dlopen failed: %s\n", dlerror());
        return 1;
    }
    auto* entry = static_cast<const clap_plugin_entry_t*>(dlsym(lib, "clap_entry"));
    entry->init(path);
    const auto* factory = static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    const clap_plugin_descriptor_t* desc = factory->get_plugin_descriptor(factory, 0);

    clap_host_t host{};
    host.clap_version = CLAP_VERSION_INIT;
    host.name = "screenshot";
    host.version = "1";
    host.vendor = "";
    host.url = "";
    host.get_extension = hostGetExtension;
    host.request_restart = hostNoop;
    host.request_process = hostNoop;
    host.request_callback = hostNoop;

    const clap_plugin_t* plugin = factory->create_plugin(factory, &host, desc->id);
    plugin->init(plugin);
    plugin->activate(plugin, 44100.0, 64, 64);
    plugin->start_processing(plugin);

    // A representative patch: a long engine name, an off-centre pad, a part-full harmonics bar and a decay ramp.
    pushParam(1, 17);   // kModel = Filtered Noise (a long name)
    pushParam(2, 0.70); // kHarmonics
    pushParam(3, 0.30); // kTimbre
    pushParam(4, 0.80); // kMorph
    pushParam(5, 0.60); // kDecay
    pushParam(6, 0.40); // kLpg
    pushParam(8, 1);     // kOctave +1
    pushParam(9, 0.45);  // kTimbreMod +45 %
    pushParam(10, -0.30); // kMorphMod -30 %
    pushNote(48, 0);
    pushNote(55, 1);
    pushNote(60, 2);

    float left[64], right[64];
    float* chans[2] = {left, right};
    clap_audio_buffer_t ab{};
    ab.data32 = chans;
    ab.channel_count = 2;
    clap_input_events_t in{nullptr, evSize, evGet};
    clap_output_events_t outEv{nullptr, outPush};
    clap_process_t p{};
    p.audio_outputs = &ab;
    p.audio_outputs_count = 1;
    p.in_events = &in;
    p.out_events = &outEv;
    p.frames_count = 64;
    p.steady_time = 0;
    plugin->process(plugin, &p); // applies the params and the note-ons; the voice lights come on

    const auto* screen = static_cast<const sixteen_plugin_screen_t*>(plugin->get_extension(plugin, SIXTEEN_EXT_SCREEN));
    if (! screen)
    {
        std::fprintf(stderr, "no screen extension\n");
        return 1;
    }
    const uint16_t W = SIXTEEN_SCREEN_DEFAULT_WIDTH, H = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
    std::vector<uint32_t> pixels(static_cast<size_t>(W) * H, 0xFF000000);
    if (screen->on_open)
        screen->on_open(plugin, W, H);
    sixteen_screen_surface_t surf{};
    surf.struct_size = sizeof surf;
    surf.version = SIXTEEN_SCREEN_VERSION;
    surf.pixels = pixels.data();
    surf.width = W;
    surf.height = H;
    surf.stride = W;
    sixteen_screen_rect_t dirty[SIXTEEN_SCREEN_MAX_DIRTY];
    screen->render(plugin, &surf, true, dirty, SIXTEEN_SCREEN_MAX_DIRTY);

    FILE* f = std::fopen(outPath, "wb");
    if (! f)
    {
        std::fprintf(stderr, "cannot write %s\n", outPath);
        return 1;
    }
    std::fprintf(f, "P6\n%u %u\n255\n", W, H);
    for (size_t i = 0; i < pixels.size(); ++i)
    {
        const uint32_t px = pixels[i];
        const unsigned char rgb[3] = {static_cast<unsigned char>((px >> 16) & 0xFF),
                                      static_cast<unsigned char>((px >> 8) & 0xFF),
                                      static_cast<unsigned char>(px & 0xFF)};
        std::fwrite(rgb, 1, 3, f);
    }
    std::fclose(f);

    plugin->stop_processing(plugin);
    plugin->deactivate(plugin);
    plugin->destroy(plugin);
    entry->deinit();
    dlclose(lib);
    std::printf("wrote %s (%ux%u)\n", outPath, W, H);
    return 0;
}
