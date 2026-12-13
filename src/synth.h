// SPDX-License-Identifier: MIT
//
// Macro Osc: a small polyphonic macro-oscillator synth for the SP-16. Each voice is a Mutable Instruments Plaits
// macro oscillator (Émilie Gillet, MIT), shaped by Plaits' own internal decay envelope and low-pass gate — no
// extra modulation, no effects. Six encoders drive the oscillator; a second page holds the level (and room for
// Plaits' modulation attenuverters later).
#pragma once

#include "canvas.h"
#include "plugin_base.h"

#include "plaits/dsp/voice.h"
#include "stmlib/utils/buffer_allocator.h"

#include <sixteen/screen-v1.h>

namespace tpl
{

// Parameter ids. Their order is also the order a host without clap.remote-controls pages through, six per encoder
// page (SPEC 6): the first six are the "Macro" page, the rest the "Voice" page.
enum SynthParam : clap_id
{
    kModel = 1,
    kHarmonics,
    kTimbre,
    kMorph,
    kDecay,
    kLpg,
    kLevel,
    kOctave,
    kTimbreMod, // Plaits' TIMBRE attenuverter: how much the internal decay envelope sweeps timbre (bipolar)
    kMorphMod   // Plaits' MORPH attenuverter: how much the internal decay envelope sweeps morph (bipolar)
};
constexpr uint32_t kSynthParamCount = 10;
inline uint32_t synthIndex(SynthParam id)
{
    return id - 1;
}

// All 24 Plaits engines are selectable (0..23). The model parameter is stepped and enumerated.
constexpr int kModelCount = 24;

// A bundled preset (SPEC 8): a load key the host passes back, a name it shows, and one value per parameter.
struct SynthPreset
{
    const char* key;
    const char* name;
    double values[kSynthParamCount];
};
extern const SynthPreset kSynthPresets[];
extern const uint32_t kSynthPresetCount;

class Synth;

// The plug-in's own page (SPEC 9, The plug-in's screen): org.sixteen.screen/2, and /1 for hosts that only have
// version 1. Both versions share the drawing; version 2 reports which panels it repainted. Every call is on the main
// thread. Four panels: a Timbre x Morph touch pad (the macro oscillator's signature jam), the engine name with its
// Harmonics bar, the internal Decay/LPG shape, and one light per sounding voice with the level and octave.
class SynthScreen
{
  public:
    explicit SynthScreen(Synth& synth) : synth_(synth) {}
    void open(int width, int height);
    void close() { endDrag(); }
    // Paints what changed (everything when full) and lists the rectangles it painted. Returns how many.
    uint32_t paint(Canvas& c, bool full, sixteen_screen_rect_t* dirty, uint32_t maxDirty);
    bool touch(int32_t phase, int32_t x, int32_t y);
    bool selectorTurn(int32_t delta);

    static const sixteen_plugin_screen_t kVersion2;
    static const sixteen_plugin_screen_v1_t kVersion1;

  private:
    enum Panel
    {
        kPadPanel,    // Timbre (x) x Morph (y), a large touch target
        kEnginePanel, // the engine name (the selector steps it) and the Harmonics bar
        kModPanel,    // the two envelope attenuverters: Timbre Mod and Morph Mod, bipolar touch sliders
        kVoicePanel,  // one light per sounding voice, plus level and octave
        kPanelCount
    };
    // What the finger is dragging: the page's controls own the touch until it lifts (SPEC 9.7).
    enum Drag
    {
        kDragNone,
        kDragPad,       // the Timbre x Morph pad
        kDragTimbreMod, // the Timbre Mod slider
        kDragMorphMod   // the Morph Mod slider
    };
    struct View // what the page shows; a panel is repainted when its part of this changes
    {
        double v[kSynthParamCount];
        uint32_t voices;
        bool dragging; // the pad is being dragged (its dot grows)
    };
    bool differs(Panel panel, const View& a, const View& b) const;
    void draw(Canvas& c, Panel panel, const View& v);
    void padValues(int32_t x, int32_t y, double& timbre, double& morph) const;
    Rect modBar(int which) const; // which: 0 = Timbre Mod, 1 = Morph Mod; shared by draw and touch
    void endDrag();

    Synth& synth_;
    int width_ = 0, height_ = 0;
    Rect rect_[kPanelCount];
    View shown_{};
    bool valid_ = false; // false: the canvas holds nothing of ours yet
    Drag drag_ = kDragNone;
};

class Synth final : public PluginBase
{
  public:
    explicit Synth(const clap_host_t* host);
    uint32_t voiceMask() const { return voiceMask_.load(std::memory_order_relaxed); }
    SynthScreen& screen() { return screen_; }
    bool loadPreset(const char* key); // [main]

#ifndef MACRO_OSC_MAX_VOICES
#define MACRO_OSC_MAX_VOICES 4 // Cortex-A9 budget: start small, measure on the unit (override at build time to bench)
#endif
    static constexpr uint32_t kVoices = MACRO_OSC_MAX_VOICES;
    static constexpr int kPoolSize = 32768; // 32 KB per Plaits voice (as in the MPC port)

  protected:
    bool onActivate(double sampleRate) override;
    void onReset() override;
    clap_process_status onProcess(const clap_process_t* p) override;
    const void* onExtension(const char* id) override;
    void onParamChanged(uint32_t index, double value) override;

  private:
    struct Voice
    {
        plaits::Voice voice;
        stmlib::BufferAllocator alloc;
        plaits::Patch patch{};
        plaits::Modulations mods{};
        plaits::Voice::Frame frames[plaits::kMaxBlockSize];
        alignas(8) uint8_t pool[kPoolSize];

        bool used = false;           // slot sounding or ringing out
        bool held = false;           // key still down
        bool triggerPending = false; // fire Plaits' internal envelope next block
        bool trigGap = false;        // force one block low first, so Plaits sees a rising edge (retrigger)
        bool choking = false;        // a choke: fade out fast (not the LPG's natural release) and free
        float fade = 1.0f, fadeStep = 0.0f;
        float startGain = 1.0f; // de-click fade-in after a (re)start: ramps 0 -> 1 so an instant attack cannot click
        float lastPeak = 0.0f;  // the voice's output level last block: the quietest voice is stolen first
        int16_t port = 0, channel = 0, key = 0;
        int32_t noteId = -1;
        uint32_t order = 0; // when it started: a tie-breaker for stealing
        float velocity = 0;
        int silentBlocks = 0; // blocks it has been silent after release; frees the slot when it stays quiet
    };

    // Block-size invariance (SPEC 3.2): Plaits is a block DSP, so its output depends on where its blocks fall. To make
    // the sound independent of how the host splits a buffer, the engine always renders fixed kBlock-sample blocks on a
    // grid of absolute sample positions (0, kBlock, 2*kBlock, ...), a ring buffer bridges that grid to the host's
    // block, and every event is applied at the grid block that holds its absolute sample time. Everything then depends
    // only on the absolute position, not the blocking. Latency is effectively zero (no output delay, only control-rate
    // quantisation up to one block).
    static constexpr uint32_t kBlock = plaits::kMaxBlockSize; // 24: Plaits' internal block
    static constexpr uint32_t kFifo = 256;                    // output ring, holds < kFrames + kBlock undelivered
    static constexpr uint32_t kCarry = 128;                   // events of the last partial block, kept for next call

    // A copy of an input event, kept so events of a not-yet-rendered block survive to the next process call. The
    // header type (set in `h`) says which member is live: a note on/off/choke, a parameter value, or a parameter
    // modulation (an LFO or envelope the host routes to one of our parameters, SPEC 6.1).
    struct PendingEv
    {
        uint64_t abs; // its absolute sample time (frames seen so far + its time in the block)
        clap_event_header_t h;
        union
        {
            clap_event_note_t note;
            clap_event_param_value_t param;
            clap_event_param_mod_t mod;
        };
    };

    void applyCore(const clap_event_header_t* e, uint32_t hostTime, const clap_output_events_t* out);
    void applyMod(const clap_event_param_mod_t& m); // store a PARAM_MOD offset for a parameter
    void noteOn(const clap_event_note_t& n, uint32_t hostTime, const clap_output_events_t* out);
    void noteOff(const clap_event_note_t& n, bool choke);
    void renderBlock(uint32_t hostTime, const clap_output_events_t* out); // one kBlock grid block into the ring
    void endVoice(Voice& v, uint32_t hostTime, const clap_output_events_t* out);
    float valueOf(SynthParam id) const { return static_cast<float>(value(synthIndex(id))); }
    // The set value plus the host's modulation, clamped to the parameter's range (SPEC 6.1).
    float modValueOf(SynthParam id) const
    {
        const uint32_t idx = synthIndex(id);
        const ParamInfo& pi = param(idx);
        const double v = value(idx) + modOffset_[idx];
        return static_cast<float>(std::min(pi.max, std::max(pi.min, v)));
    }

    Voice voices_[kVoices];
    uint32_t nextOrder_ = 0;
    float pitchCorrection_ = 0; // Plaits runs at 48 kHz internally; shift the note so pitch is right at the host rate
    float startStep_ = 1.0f;    // per-sample step of a voice's de-click fade-in (set in onActivate from the rate)
    double modOffset_[kSynthParamCount] = {}; // the host's current PARAM_MOD amount per parameter, added to its value

    uint64_t framesSeen_ = 0; // input samples consumed; an event's absolute time is this plus its time in the block
    uint64_t produced_ = 0;   // samples the engine has generated, always a multiple of kBlock (the grid)
    float fifo_[kFifo];       // generated samples waiting to go to the host (mono, already at output level)
    uint32_t fifoHead_ = 0, fifoCount_ = 0;
    PendingEv carry_[kCarry]; // events of the final partial block, applied first next call
    uint32_t carryHead_ = 0, carryCount_ = 0;

    std::atomic<uint32_t> voiceMask_{0}; // bit i: voice i is sounding; the screen lights one square per set bit
    SynthScreen screen_{*this};
};

} // namespace tpl
