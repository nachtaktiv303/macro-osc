// SPDX-License-Identifier: MIT
#include "synth.h"

#include "plugins.h"
#include "units.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

namespace tpl
{

// ---- What the host sees ---------------------------------------------------------------------------------------

namespace
{
// The Plaits engines in the order dsp/eurorack/plaits/dsp/voice.cc registers them (firmware 1.2, 24 engines): index
// 0..23 is the stored model value. The names are the ones the Plaits manual uses, shortened to fit the encoder label.
const char* const kModelNames[kModelCount] = {
    "Analog VCF",   "Phase Dist.", "6-OP FM A", "6-OP FM B",  "6-OP FM C",      "Wave Terrain",
    "String Mach.", "Chiptune",    "Analog",    "Waveshaper", "2-OP FM",        "Granular",
    "Harmonic",     "Wavetable",   "Chord",     "Speech",     "Swarm",          "Filtered Noise",
    "Particle",     "Inharm. Str", "Modal",     "Bass Drum",  "Snare Drum",     "Hi-Hat"};

void modelText(double v, char* out, uint32_t size)
{
    int m = static_cast<int>(v + 0.5);
    if (m < 0)
        m = 0;
    if (m > kModelCount - 1)
        m = kModelCount - 1;
    std::snprintf(out, size, "%s", kModelNames[m]);
}
bool modelFromText(const char* text, double* out)
{
    // A name the player sees (case-insensitive, leading spaces skipped), or a plain 1..24 index.
    while (*text == ' ')
        ++text;
    for (int m = 0; m < kModelCount; ++m)
    {
        const char* a = text;
        const char* b = kModelNames[m];
        while (*a && *b && std::tolower(static_cast<unsigned char>(*a)) == std::tolower(static_cast<unsigned char>(*b)))
        {
            ++a;
            ++b;
        }
        if (! *b && (! *a || *a == ' '))
        {
            *out = static_cast<double>(m);
            return true;
        }
    }
    char* end = nullptr;
    long m = std::strtol(text, &end, 10);
    if (end == text)
        return false;
    m -= 1; // typed as 1..24, stored 0..23
    if (m < 0)
        m = 0;
    if (m > kModelCount - 1)
        m = kModelCount - 1;
    *out = static_cast<double>(m);
    return true;
}

void octaveText(double v, char* out, uint32_t size)
{
    const int o = static_cast<int>(v > 0 ? v + 0.5 : v - 0.5);
    std::snprintf(out, size, "%+d oct", o);
}

// A bipolar attenuverter, -1..1 shown as a signed per-cent (the amount the internal envelope sweeps the parameter).
void modText(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, "%+.0f %%", v * 100);
}

constexpr uint32_t kAuto = CLAP_PARAM_IS_AUTOMATABLE;
constexpr uint32_t kStep = CLAP_PARAM_IS_STEPPED;
constexpr uint32_t kStepEnum = CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM;
// The continuous controls are modulation destinations too, so the host's LFOs and envelopes can drive them
// (CLAP_EVENT_PARAM_MOD, SPEC 6.1). Model is a stepped enum, an odd modulation target, so it stays automation-only.
constexpr uint32_t kAutoMod = CLAP_PARAM_IS_AUTOMATABLE | CLAP_PARAM_IS_MODULATABLE;

const ParamInfo kSynthParams[kSynthParamCount] = {
    {kModel, "Model", 0, kModelCount - 1, 0, kAuto | kStepEnum, modelText, modelFromText},
    {kHarmonics, "Harmonics", 0, 1, 0.5, kAutoMod, units::percentText, units::percentFromText},
    {kTimbre, "Timbre", 0, 1, 0.5, kAutoMod, units::percentText, units::percentFromText},
    {kMorph, "Morph", 0, 1, 0.5, kAutoMod, units::percentText, units::percentFromText},
    {kDecay, "Decay", 0, 1, 0.25, kAutoMod, units::percentText, units::percentFromText},
    {kLpg, "LPG colour", 0, 1, 0.5, kAutoMod, units::percentText, units::percentFromText},
    {kLevel, "Level", -48, 6, -6, kAutoMod, units::dbText, nullptr},
    {kOctave, "Octave", -4, 4, 0, kAuto | kStep, octaveText, nullptr},
    {kTimbreMod, "Timbre Mod", -1, 1, 0, kAutoMod, modText, nullptr},
    {kMorphMod, "Morph Mod", -1, 1, 0, kAutoMod, modText, nullptr},
};

constexpr clap_id kNone = CLAP_INVALID_ID;
// One page fills all eight slots: the six encoders carry the sound controls, slots 7 and 8 (SHIFT + encoder 1 and 2)
// carry Octave and Level. The two envelope attenuverters (Timbre Mod, Morph Mod) are not on a page: the unit's host
// cannot switch encoder pages while a plug-in screen is open, so they live on the screen instead (two touch sliders).
// Desktop hosts still reach them through their generic parameter list.
const RemotePage kSynthPages[] = {
    {"Macro", {kModel, kHarmonics, kTimbre, kMorph, kDecay, kLpg, kOctave, kLevel}},
};

const char* const kSynthFeatures[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER,
                                      CLAP_PLUGIN_FEATURE_STEREO, nullptr};
} // namespace

// The id never changes once released: projects store it (SPEC 1). Use a domain you own. (Working name — finalise it.)
const clap_plugin_descriptor_t kSynthDescriptor = {
    CLAP_VERSION_INIT, "org.nachtaktiv.macro-osc", "Macro Osc", "nachtaktiv", "", "", "", "0.1.0",
    "A lightweight polyphonic macro oscillator (Plaits engines) for the SP-16", kSynthFeatures};

namespace
{
const PluginDef kSynthDef = {&kSynthDescriptor, kSynthParams, paramCountOf(kSynthParams), kSynthPages, 1, false, 1};

constexpr float kInvShort = 1.0f / 32768.0f;
constexpr float kSilence = 2.0e-4f; // below this a released voice counts as quiet
constexpr int kSilentBlocksToFree = 2;
} // namespace

Synth::Synth(const clap_host_t* host) : PluginBase(host, kSynthDef) {}

const clap_plugin_t* createSynth(const clap_host_t* host)
{
    auto* s = new (std::nothrow) Synth(host);
    return s ? s->clapPlugin() : nullptr;
}

// ---- Activation -----------------------------------------------------------------------------------------------

bool Synth::onActivate(double sampleRate)
{
    // Plaits' oscillators assume 48 kHz. Playing their output at the host rate shifts the pitch; raise the note by
    // the same ratio so it lands right (frequency tracks, timbre/decay stay close enough for now).
    pitchCorrection_ = static_cast<float>(12.0 * std::log2(48000.0 / sampleRate));
    // A ~0.6 ms fade-in on every (re)start: short enough to keep an attack punchy, long enough that the jump from
    // silence (or from a stolen voice's tail) is not heard as a click. The FM engines have the sharpest attacks.
    startStep_ = 1.0f / std::max(1.0f, static_cast<float>(sampleRate * 0.0006));

    for (auto& v : voices_)
    {
        v.alloc.Init(v.pool, kPoolSize); // [main], allocation allowed here, never in process (SPEC 10/11)
        v.voice.Init(&v.alloc);
        std::memset(&v.mods, 0, sizeof v.mods);
        v.mods.trigger_patched = true; // Plaits' internal envelope + LPG shape every note
        v.mods.level_patched = false;  // amplitude follows the LPG/decay, not an external VCA
    }
    onReset();
    return true;
}

void Synth::onReset()
{
    for (auto& v : voices_)
    {
        v.used = v.held = v.triggerPending = v.trigGap = v.choking = false;
        v.fade = 1.0f;
        v.startGain = 1.0f;
        v.lastPeak = 0.0f;
        v.silentBlocks = 0;
        v.noteId = -1;
    }
    framesSeen_ = produced_ = 0;
    fifoHead_ = fifoCount_ = 0;
    carryHead_ = carryCount_ = 0;
    for (double& m : modOffset_)
        m = 0.0;
    voiceMask_.store(0, std::memory_order_relaxed);
    screenChanged(); // the voice lights go out
}

void Synth::onParamChanged(uint32_t, double)
{
    // Nothing to precompute: renderBlock reads the parameters straight each grid block. Just repaint the page, whose
    // panels show every parameter (a host edit, a preset load or an edit from the page itself all land here).
    screenChanged();
}

// ---- Processing -----------------------------------------------------------------------------------------------

clap_process_status Synth::onProcess(const clap_process_t* p)
{
    if (p->audio_outputs_count < 1 || p->audio_outputs[0].channel_count < 1 || ! p->audio_outputs[0].data32)
        return CLAP_PROCESS_ERROR;
    float* left = p->audio_outputs[0].data32[0];
    float* right = p->audio_outputs[0].channel_count > 1 ? p->audio_outputs[0].data32[1] : left;
    const clap_input_events_t* in = p->in_events;
    const uint32_t count = in ? in->size(in) : 0;
    const uint32_t frames = p->frames_count;

    // The grid is tied to the host's continuous timeline, not to how many frames we have processed. While asleep the
    // host does not call process, so steady_time jumps ahead of framesSeen_ on waking; realign to it so a note lands at
    // the same sample as if we had never slept (SPEC 11.6). The skipped span was silence (we only sleep with no voice,
    // nothing buffered and no pending event), so the frontier moves to the next grid block and the ring holds silence.
    if (p->steady_time >= 0 && static_cast<uint64_t>(p->steady_time) != framesSeen_)
    {
        framesSeen_ = static_cast<uint64_t>(p->steady_time);
        produced_ = ((framesSeen_ + kBlock - 1) / kBlock) * kBlock;
        fifoHead_ = 0;
        fifoCount_ = static_cast<uint32_t>(produced_ - framesSeen_);
        for (uint32_t i = 0; i < fifoCount_; ++i)
            fifo_[i] = 0.0f;
        carryHead_ = carryCount_ = 0;
    }

    // Apply every event (carried from last call first, then this call's) whose absolute time comes before the grid
    // position p0, in time order. An event is applied one block late at worst (control-rate), the same way regardless
    // of the host's blocking, so the sound stays bit-identical (SPEC 3.2). hostTime is the block's offset in this
    // buffer, used to stamp any NOTE_END the applied event triggers.
    uint32_t cur = 0;
    auto applyBefore = [&](uint64_t p0, uint32_t hostTime) {
        for (;;)
        {
            const bool haveCarry = carryHead_ < carryCount_;
            const clap_event_header_t* ce = cur < count ? in->get(in, cur) : nullptr;
            const uint64_t ca = haveCarry ? carry_[carryHead_].abs : UINT64_MAX;
            const uint64_t cu = ce ? framesSeen_ + ce->time : UINT64_MAX;
            const uint64_t a = std::min(ca, cu);
            if (a >= p0)
                return;
            if (ca <= cu) // the carried event is older (or ties): apply it first
            {
                const PendingEv& e = carry_[carryHead_++];
                if (e.h.type == CLAP_EVENT_PARAM_VALUE)
                    paramEvent(&e.param.header);
                else if (e.h.type == CLAP_EVENT_PARAM_MOD)
                    applyMod(e.mod);
                else if (e.h.type == CLAP_EVENT_NOTE_ON)
                    noteOn(e.note, hostTime, p->out_events);
                else
                    noteOff(e.note, e.h.type == CLAP_EVENT_NOTE_CHOKE);
            }
            else
            {
                applyCore(ce, hostTime, p->out_events);
                ++cur;
            }
        }
    };

    // Render grid blocks until the ring holds the frames this call must deliver, then hand them over.
    while (fifoCount_ < frames)
    {
        const uint32_t hostTime = static_cast<uint32_t>(produced_ - framesSeen_); // 0 <= this < frames in the loop
        applyBefore(produced_, hostTime);
        renderBlock(hostTime, p->out_events);
    }
    for (uint32_t i = 0; i < frames; ++i)
    {
        const float s = fifo_[(fifoHead_ + i) % kFifo];
        left[i] = s;
        right[i] = s;
    }
    fifoHead_ = (fifoHead_ + frames) % kFifo;
    fifoCount_ -= frames;
    framesSeen_ += frames;

    // Keep the events of the final, not-yet-rendered block for next call: the carried ones still ahead, then this
    // call's unapplied ones (all later in time), compacted to the front of the ring.
    uint32_t k = 0;
    for (uint32_t i = carryHead_; i < carryCount_ && k < kCarry; ++i)
        carry_[k++] = carry_[i];
    for (; cur < count && k < kCarry; ++cur)
    {
        const clap_event_header_t* e = in->get(in, cur);
        PendingEv& pe = carry_[k];
        pe.abs = framesSeen_ - frames + e->time; // framesSeen_ already advanced; undo it for the absolute time
        pe.h = *e;
        if (e->space_id != CLAP_CORE_EVENT_SPACE_ID)
            continue; // other spaces are ignored and not carried
        if (e->type == CLAP_EVENT_PARAM_VALUE)
        {
            pe.param = *reinterpret_cast<const clap_event_param_value_t*>(e);
            ++k;
        }
        else if (e->type == CLAP_EVENT_PARAM_MOD)
        {
            pe.mod = *reinterpret_cast<const clap_event_param_mod_t*>(e);
            ++k;
        }
        else if (e->type == CLAP_EVENT_NOTE_ON || e->type == CLAP_EVENT_NOTE_OFF || e->type == CLAP_EVENT_NOTE_CHOKE)
        {
            pe.note = *reinterpret_cast<const clap_event_note_t*>(e);
            ++k;
        }
        // other core events (note expressions, transport) are ignored and not carried
    }
    carryHead_ = 0;
    carryCount_ = k;

    bool anyUsed = false;
    for (const auto& v : voices_)
        anyUsed = anyUsed || v.used;
    bool buffered = false; // undelivered samples that are not silence must still reach the host before sleeping
    for (uint32_t i = 0; i < fifoCount_ && ! buffered; ++i)
        buffered = fifo_[(fifoHead_ + i) % kFifo] != 0.0f;
    // Sleep only when nothing sounds, nothing non-silent is buffered and no event is still waiting for its grid block
    // (a carried note-on would otherwise sound a block later, which the host would miss). Parameter changes are
    // instant, so no glide holds us awake. The host may then stop calling process until the next note or edit (SPEC 11).
    return (anyUsed || buffered || carryCount_ > 0) ? CLAP_PROCESS_CONTINUE : CLAP_PROCESS_SLEEP;
}

void Synth::applyCore(const clap_event_header_t* e, uint32_t hostTime, const clap_output_events_t* out)
{
    if (paramEvent(e) || e->space_id != CLAP_CORE_EVENT_SPACE_ID)
        return;
    switch (e->type)
    {
    case CLAP_EVENT_PARAM_MOD:
        applyMod(*reinterpret_cast<const clap_event_param_mod_t*>(e));
        break;
    case CLAP_EVENT_NOTE_ON:
        noteOn(*reinterpret_cast<const clap_event_note_t*>(e), hostTime, out);
        break;
    case CLAP_EVENT_NOTE_OFF:
        noteOff(*reinterpret_cast<const clap_event_note_t*>(e), false);
        break;
    case CLAP_EVENT_NOTE_CHOKE:
        noteOff(*reinterpret_cast<const clap_event_note_t*>(e), true);
        break;
    default: // MIDI, note expressions, transport: this minimal synth ignores them
        break;
    }
}

// A host routing an LFO or envelope to one of our parameters sends its current amount here (SPEC 6.1). There is no
// per-note modulation (no per-note flags), so one amount per parameter; render adds it on top of the set value.
void Synth::applyMod(const clap_event_param_mod_t& m)
{
    const int i = indexOf(m.param_id);
    if (i >= 0)
        modOffset_[i] = m.amount;
}

void Synth::noteOn(const clap_event_note_t& n, uint32_t hostTime, const clap_output_events_t* out)
{
    if (n.key < 0 || n.key > 127)
        return;
    // A free voice; else steal the quietest voice that is no longer held (its tail is least missed and the cut is
    // smallest); else, if every voice is still held, the oldest (SPEC 4, Notes).
    Voice* v = nullptr;
    for (auto& c : voices_)
        if (! c.used)
        {
            v = &c;
            break;
        }
    if (! v)
        for (auto& c : voices_)
            if (! c.held && (! v || c.lastPeak < v->lastPeak))
                v = &c;
    if (! v)
        for (auto& c : voices_)
            if (! v || c.order < v->order)
                v = &c;
    if (v->used)
        endVoice(*v, hostTime, out); // the stolen note ends for the host now; its slot is reused

    v->used = true;
    v->held = true;
    v->triggerPending = true; // fire Plaits' envelope...
    v->trigGap = true;        // ...after one block held low, so Plaits sees a rising edge (retrigger)
    v->choking = false;
    v->fade = 1.0f;
    v->startGain = 0.0f; // fade in from silence so the (re)start and any stolen tail do not click
    v->silentBlocks = 0;
    v->port = n.port_index;
    v->channel = n.channel;
    v->key = n.key;
    v->noteId = n.note_id;
    v->order = nextOrder_++;
    v->velocity = static_cast<float>(n.velocity);
}

void Synth::noteOff(const clap_event_note_t& n, bool choke)
{
    // -1 in port, channel, key or note_id is a wildcard that matches every voice (CLAP; SPEC 4). A note off lets the
    // LPG/decay release the note; a choke fades it out in ~1.5 ms and frees the slot, short enough to be "at once".
    for (auto& v : voices_)
    {
        if (! v.used || (n.port_index >= 0 && v.port != n.port_index) || (n.channel >= 0 && v.channel != n.channel) ||
            (n.key >= 0 && v.key != n.key) || (n.note_id >= 0 && v.noteId != n.note_id))
            continue;
        v.held = false;        // trigger goes low next block
        v.triggerPending = false;
        if (choke)
        {
            v.choking = true;
            v.fadeStep = v.fade / 64.0f; // 64 frames (~1.5 ms): a fade, not a cut, so it does not click
        }
    }
}

void Synth::endVoice(Voice& v, uint32_t hostTime, const clap_output_events_t* out)
{
    // Tell the host the voice is gone (CLAP NOTE_END) with the note's own port, channel, key and id.
    clap_event_note_t end{};
    end.header = {sizeof end, hostTime, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_END, 0};
    end.port_index = v.port;
    end.channel = v.channel;
    end.key = v.key;
    end.note_id = v.noteId;
    out->try_push(out, &end.header);
    v.used = v.held = v.choking = false;
    v.fade = 1.0f;
    v.noteId = -1;
}

// One fixed kBlock-sample grid block: mix the voices, apply the level, and push the samples into the output ring. The
// shared controls are read here, so a parameter change takes effect at the grid block it was applied in, the same way
// for every host block size. hostTime stamps any NOTE_END a voice ending in this block sends.
void Synth::renderBlock(uint32_t hostTime, const clap_output_events_t* out)
{
    int engine = static_cast<int>(valueOf(kModel) + 0.5f);
    engine = std::min(std::max(engine, 0), kModelCount - 1);
    const float harmonics = modValueOf(kHarmonics);
    const float timbre = modValueOf(kTimbre);
    const float morph = modValueOf(kMorph);
    const float decay = modValueOf(kDecay);
    const float lpg = modValueOf(kLpg);
    const float level = units::gain(modValueOf(kLevel));
    const float octave = 12.0f * valueOf(kOctave); // stepped, already rounded to a whole octave by the base clamp

    // The TIMBRE and MORPH attenuverters: how much Plaits' internal decay envelope sweeps timbre and morph each note
    // (the module's own modulation, SPEC 6). Zero = none (the knob values hold).
    float timbreMod = modValueOf(kTimbreMod);
    const float morphMod = modValueOf(kMorphMod);
    // Chiptune (engine 7) bypasses the shared LPG and runs its own decay envelope, whose rate Plaits takes from this
    // same TIMBRE attenuverter. A zero there leaves that envelope at full level forever: the note never decays and,
    // with the LPG bypassed, nothing closes the gate — it hangs. So when Timbre Mod is near zero on chiptune, drive the
    // shape from the Decay knob instead (more decay = slower, always above zero so a note always ends); a non-zero
    // Timbre Mod lets the player set the chiptune envelope shape directly.
    if (engine == 7 && std::fabs(timbreMod) < 0.03f)
        timbreMod = 0.03f + (1.0f - decay) * 0.55f;

    float mix[kBlock];
    for (uint32_t i = 0; i < kBlock; ++i)
        mix[i] = 0.0f;

    for (auto& v : voices_)
    {
        if (! v.used)
            continue;

        v.patch.engine = engine;
        v.patch.harmonics = harmonics;
        v.patch.timbre = timbre;
        v.patch.morph = morph;
        v.patch.decay = decay;
        v.patch.lpg_colour = lpg;
        v.patch.note = static_cast<float>(v.key) + pitchCorrection_ + octave;
        v.patch.frequency_modulation_amount = 0;
        v.patch.timbre_modulation_amount = timbreMod;
        v.patch.morph_modulation_amount = morphMod;

        if (v.trigGap)
        {
            v.mods.trigger = 0.0f; // one block low first, so the next block is a rising edge
            v.trigGap = false;
        }
        else if (v.triggerPending)
        {
            v.mods.trigger = 1.0f;
            v.triggerPending = false;
        }
        else
            v.mods.trigger = v.held ? 1.0f : 0.0f;

        v.voice.Render(v.patch, v.mods, v.frames, kBlock);

        float peak = 0.0f;
        bool choked = false;
        for (uint32_t j = 0; j < kBlock; ++j)
        {
            float s = static_cast<float>(v.frames[j].out) * kInvShort * v.velocity;
            if (v.startGain < 1.0f) // de-click fade-in after a (re)start
            {
                s *= v.startGain;
                v.startGain += startStep_;
                if (v.startGain > 1.0f)
                    v.startGain = 1.0f;
            }
            if (v.choking)
            {
                s *= v.fade;
                v.fade -= v.fadeStep;
                if (v.fade <= 0.0f)
                {
                    v.fade = 0.0f;
                    choked = true;
                }
            }
            mix[j] += s;
            peak = std::max(peak, std::fabs(s));
        }
        v.lastPeak = peak; // remembered so the quietest voice is stolen first

        if (choked)
            endVoice(v, hostTime, out);
        else if (! v.held && ! v.triggerPending && peak < kSilence)
        {
            if (++v.silentBlocks >= kSilentBlocksToFree)
                endVoice(v, hostTime, out);
        }
        else
            v.silentBlocks = 0;
    }

    for (uint32_t i = 0; i < kBlock; ++i)
        fifo_[(fifoHead_ + fifoCount_ + i) % kFifo] = mix[i] * level;
    fifoCount_ += kBlock;
    produced_ += kBlock;

    // One light per sounding voice (SPEC 9): only repaint the page when the set of active voices changed.
    uint32_t mask = 0;
    for (uint32_t i = 0; i < kVoices; ++i)
        if (voices_[i].used)
            mask |= 1u << i;
    if (mask != voiceMask_.load(std::memory_order_relaxed))
    {
        voiceMask_.store(mask, std::memory_order_relaxed);
        screenChanged();
    }
}

// ---- Extensions -----------------------------------------------------------------------------------------------

namespace
{
Synth& synth(const clap_plugin_t* p)
{
    return static_cast<Synth&>(*PluginBase::from(p));
}

uint32_t notePortCount(const clap_plugin_t*, bool input)
{
    return input ? 1 : 0;
}
bool notePort(const clap_plugin_t*, uint32_t index, bool input, clap_note_port_info_t* info)
{
    if (! input || index != 0)
        return false;
    *info = {};
    info->id = 0;
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP;
    info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    std::snprintf(info->name, sizeof info->name, "Notes");
    return true;
}
const clap_plugin_note_ports_t kNotePorts = {notePortCount, notePort};

bool presetFromLocation(const clap_plugin_t* p, uint32_t kind, const char* location, const char* key)
{
    if (kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN || location || ! key)
        return false;
    return synth(p).loadPreset(key);
}
const clap_plugin_preset_load_t kPresetLoad = {presetFromLocation};
} // namespace

bool Synth::loadPreset(const char* key)
{
    for (uint32_t i = 0; i < kSynthPresetCount; ++i)
        if (! std::strcmp(kSynthPresets[i].key, key))
        {
            setAllFromMain(kSynthPresets[i].values);
            if (hostParams_)
                hostParams_->rescan(host_, CLAP_PARAM_RESCAN_VALUES);
            if (hostPresetLoad_)
                hostPresetLoad_->loaded(host_, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key);
            return true;
        }
    if (hostPresetLoad_)
        hostPresetLoad_->on_error(host_, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key, 0, "no such preset");
    return false;
}

const void* Synth::onExtension(const char* id)
{
    if (! std::strcmp(id, CLAP_EXT_NOTE_PORTS))
        return &kNotePorts;
    if (! std::strcmp(id, CLAP_EXT_PRESET_LOAD) || ! std::strcmp(id, CLAP_EXT_PRESET_LOAD_COMPAT))
        return &kPresetLoad;
    if (! std::strcmp(id, SIXTEEN_EXT_SCREEN))
        return &SynthScreen::kVersion2;
    if (! std::strcmp(id, SIXTEEN_EXT_SCREEN_V1))
        return &SynthScreen::kVersion1;
    return nullptr;
}

} // namespace tpl
