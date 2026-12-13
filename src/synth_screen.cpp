// SPDX-License-Identifier: MIT
//
// Macro Osc's page. Four panels: a Timbre x Morph touch pad (left), the engine name with its Harmonics bar, the
// internal Decay/LPG shape, and one light per sounding voice with the level and octave. render compares what each
// panel shows with the current values and repaints only the panels that changed, each clipped to its own rectangle,
// which it then reports as dirty (SPEC 9, The plug-in's screen).
#include "synth.h"
#include "units.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace tpl
{

namespace
{
// Colours, 0xAARRGGBB. Light text on a dark ground, one warm accent: legible at arm's length.
constexpr uint32_t kGround = 0xFF11151A, kPanel = 0xFF1C232B, kGrid = 0xFF2D3843, kInk = 0xFFE9EEF2,
                   kDim = 0xFF8C9AA8, kAccent = 0xFFFFB04A, kLit = 0xFF6FE08F, kUnlit = 0xFF2B343D;
constexpr int kGap = 12;  // between panels and around the edge
constexpr int kLabel = 2; // font scale of labels (14 px tall)
constexpr int kValue = 3; // font scale of the main values (21 px tall)

void text(char* out, uint32_t size, const ParamInfo& p, double v)
{
    if (p.toText)
        p.toText(v, out, size);
    else
        std::snprintf(out, size, "%g", v); // a plain number, as the host shows it (plugin_base.cpp)
}
} // namespace

void SynthScreen::open(int width, int height)
{
    // The host chose the canvas within its limits (SPEC 9); lay the panels out to fit it. The pad takes the left two
    // fifths; the right column stacks the engine name (tallest, for the big label), the two mod sliders, and the voices.
    width_ = width;
    height_ = height;
    const int padW = width * 2 / 5 - kGap;
    rect_[kPadPanel] = {kGap, kGap, padW, height - 2 * kGap};
    const int x = kGap + padW + kGap, w = width - x - kGap;
    // The right column, three panels with a gap between them: the engine name is the tallest, the mod sliders and the
    // voice lights each need room for their labels and values, so split the available height by share.
    const int innerGap = 8;
    const int avail = height - 2 * kGap - 2 * innerGap;
    const int engineH = avail * 41 / 100;
    const int modH = avail * 29 / 100;
    rect_[kEnginePanel] = {x, kGap, w, engineH};
    const int modY = kGap + engineH + innerGap;
    rect_[kModPanel] = {x, modY, w, modH};
    const int voicesY = modY + modH + innerGap;
    rect_[kVoicePanel] = {x, voicesY, w, height - voicesY - kGap};
    valid_ = false;
    endDrag(); // a new canvas: the pad is somewhere else now
    synth_.screenRendered(); // a request made while the page was closed must not block the next one
}

void SynthScreen::endDrag()
{
    // A drag ends with its gestures, also when the page closes or the canvas changes under the finger: after on_close
    // no touch UP arrives (SPEC 9.7). End the gesture for whichever control held the drag.
    auto end = [&](SynthParam id) {
        synth_.editFromScreen(synthIndex(id), synth_.value(synthIndex(id)), PluginBase::Gesture::End);
    };
    switch (drag_)
    {
    case kDragPad:
        end(kTimbre);
        end(kMorph);
        break;
    case kDragTimbreMod:
        end(kTimbreMod);
        break;
    case kDragMorphMod:
        end(kMorphMod);
        break;
    default:
        break;
    }
    drag_ = kDragNone;
}

bool SynthScreen::differs(Panel panel, const View& a, const View& b) const
{
    auto same = [&](SynthParam id) { return a.v[synthIndex(id)] == b.v[synthIndex(id)]; };
    switch (panel)
    {
    case kPadPanel:
        return ! same(kTimbre) || ! same(kMorph) || a.dragging != b.dragging;
    case kEnginePanel:
        return ! same(kModel) || ! same(kHarmonics);
    case kModPanel:
        return ! same(kTimbreMod) || ! same(kMorphMod);
    case kVoicePanel:
        return a.voices != b.voices || ! same(kLevel) || ! same(kOctave);
    default:
        return false;
    }
}

uint32_t SynthScreen::paint(Canvas& c, bool full, sixteen_screen_rect_t* dirty, uint32_t maxDirty)
{
    synth_.screenRendered(); // from here on, a change asks for a new render
    if (maxDirty == 0)
    {
        // No room to report a rectangle: paint nothing, so that no pixel changes unreported. What changed is painted
        // at the next render.
        if (full)
            valid_ = false;
        return 0;
    }
    if (c.width() != width_ || c.height() != height_)
        open(c.width(), c.height());
    View now{};
    for (uint32_t i = 0; i < kSynthParamCount; ++i)
        now.v[i] = synth_.value(i);
    now.voices = synth_.voiceMask();
    now.dragging = drag_ == kDragPad;

    full = full || ! valid_;
    Rect painted[kPanelCount];
    uint32_t count = 0;
    if (full)
    {
        c.setClip({0, 0, c.width(), c.height()});
        c.fill({0, 0, c.width(), c.height()}, kGround);
    }
    for (int p = 0; p < kPanelCount; ++p)
    {
        const auto panel = static_cast<Panel>(p);
        if (! full && ! differs(panel, now, shown_))
            continue;
        const Rect r = rect_[p].intersect({0, 0, c.width(), c.height()});
        if (r.empty())
            continue;
        c.setClip(r); // this panel cannot paint outside its own rectangle
        draw(c, panel, now);
        painted[count++] = r;
    }
    shown_ = now;
    valid_ = true;

    // Report what was painted: one rectangle for a full paint (screen.h), else one per panel, or their union when the
    // host has room for fewer.
    auto out = [&](const Rect& r) {
        return sixteen_screen_rect_t{static_cast<int16_t>(r.x), static_cast<int16_t>(r.y),
                                     static_cast<uint16_t>(r.w), static_cast<uint16_t>(r.h)};
    };
    if (full)
    {
        dirty[0] = out({0, 0, c.width(), c.height()});
        return 1;
    }
    if (count > maxDirty)
    {
        Rect all;
        for (uint32_t i = 0; i < count; ++i)
            all = all.unite(painted[i]);
        dirty[0] = out(all);
        return 1;
    }
    for (uint32_t i = 0; i < count; ++i)
        dirty[i] = out(painted[i]);
    return count;
}

void SynthScreen::draw(Canvas& c, Panel panel, const View& v)
{
    const Rect r = rect_[panel];
    char a[32], b[32], line[96];
    auto val = [&](SynthParam id) { return v.v[synthIndex(id)]; };
    auto info = [&](SynthParam id) -> const ParamInfo& { return synth_.param(synthIndex(id)); };
    c.fill(r, kPanel);
    switch (panel)
    {
    case kPadPanel:
    {
        // The sound pad: timbre left to right, morph bottom to top. A large target, easy to hit by finger.
        c.text(r.x + 10, r.y + 10, "TIMBRE / MORPH", kLabel, kDim);
        const Rect area = {r.x + 12, r.y + 30, r.w - 24, r.h - 62};
        for (int k = 1; k < 4; ++k)
        {
            c.fill({area.x + area.w * k / 4, area.y, 1, area.h}, kGrid);
            c.fill({area.x, area.y + area.h * k / 4, area.w, 1}, kGrid);
        }
        c.outline(area, kGrid, 1);
        const int px = area.x + static_cast<int>(val(kTimbre) * (area.w - 1));
        const int py = area.y + static_cast<int>((1 - val(kMorph)) * (area.h - 1));
        if (v.dragging)
            c.disc(px, py, 16, kInk);
        c.disc(px, py, 11, kAccent);
        // One decimal, so the readout shows the pad is finer than whole per-cent (its real step is the pad's pixels).
        std::snprintf(line, sizeof line, "TIM %.1f  MOR %.1f", val(kTimbre) * 100, val(kMorph) * 100);
        c.text(r.x + 10, r.y + r.h - 28, line, kLabel, kInk);
        break;
    }
    case kEnginePanel:
    {
        // The engine's name, big: the big knob steps through the 24 Plaits models. Below it, the Harmonics bar.
        c.text(r.x + 10, r.y + 10, "ENGINE", kLabel, kDim);
        text(a, sizeof a, info(kModel), val(kModel));
        c.text(r.x + 10, r.y + 32, a, kValue, kAccent);
        const int barH = 16, barY = r.y + r.h - 8 - barH;
        c.text(r.x + 10, barY - Canvas::textHeight(kLabel) - 6, "HARMONICS", kLabel, kDim);
        text(a, sizeof a, info(kHarmonics), val(kHarmonics));
        const int charW = 6 * kLabel; // the font cell is 5 px wide with 1 px of space, scaled
        c.text(r.x + r.w - 10 - static_cast<int>(std::strlen(a)) * charW, barY - Canvas::textHeight(kLabel) - 6, a,
               kLabel, kInk);
        const Rect bar = {r.x + 10, barY, r.w - 20, barH};
        c.fill(bar, kGrid);
        c.fill({bar.x, bar.y, static_cast<int>(val(kHarmonics) * bar.w), bar.h}, kAccent);
        break;
    }
    case kModPanel:
    {
        // The two envelope attenuverters, bipolar sliders: how much the internal decay envelope sweeps timbre / morph.
        // Centre is zero; the handle moves left (negative) or right (positive). Page 2 is out of reach over a canvas on
        // the unit, so these live here instead of on the encoders.
        const char* const names[2] = {"TMOD", "MMOD"};
        const SynthParam ids[2] = {kTimbreMod, kMorphMod};
        for (int i = 0; i < 2; ++i)
        {
            const Rect bar = modBar(i);
            const int cy = bar.y + bar.h / 2;
            c.text(r.x + 10, cy - Canvas::textHeight(kLabel) / 2, names[i], kLabel, kDim);
            const int trackY = cy - 1;
            c.fill({bar.x, trackY, bar.w, 3}, kGrid);
            const int cx = bar.x + bar.w / 2;
            c.fill({cx, bar.y, 1, bar.h}, kGrid); // the centre (zero) tick
            const double vv = val(ids[i]);        // -1 .. 1
            const int hx = bar.x + static_cast<int>((vv + 1.0) * 0.5 * (bar.w - 1));
            if (hx >= cx)
                c.fill({cx, trackY, hx - cx, 3}, kAccent);
            else
                c.fill({hx, trackY, cx - hx, 3}, kAccent);
            c.disc(hx, cy, 7, kAccent);
            text(a, sizeof a, info(ids[i]), vv);
            c.text(bar.x + bar.w + 8, cy - Canvas::textHeight(kLabel) / 2, a, kLabel, kInk);
        }
        break;
    }
    case kVoicePanel:
    {
        c.text(r.x + 10, r.y + 10, "VOICES", kLabel, kDim);
        const int lightsY = r.y + 10 + Canvas::textHeight(kLabel) + 8;
        const int size = std::max(8, std::min(18, (r.w - 20) / static_cast<int>(Synth::kVoices) - 8));
        for (uint32_t i = 0; i < Synth::kVoices; ++i)
            c.fill({r.x + 10 + static_cast<int>(i) * (size + 8), lightsY, size, size},
                   (v.voices >> i) & 1 ? kLit : kUnlit);
        text(a, sizeof a, info(kLevel), val(kLevel));
        text(b, sizeof b, info(kOctave), val(kOctave));
        std::snprintf(line, sizeof line, "LEVEL %s  %s", a, b);
        c.text(r.x + 10, r.y + r.h - Canvas::textHeight(kLabel) - 8, line, kLabel, kDim);
        break;
    }
    default:
        break;
    }
}

// ---- Input ----------------------------------------------------------------------------------------------------

void SynthScreen::padValues(int32_t x, int32_t y, double& timbre, double& morph) const
{
    const Rect r = rect_[kPadPanel];
    const Rect area = {r.x + 12, r.y + 30, r.w - 24, r.h - 62};
    timbre = std::min(1.0, std::max(0.0, double(x - area.x) / std::max(1, area.w - 1)));
    morph = std::min(1.0, std::max(0.0, 1.0 - double(y - area.y) / std::max(1, area.h - 1)));
}

Rect SynthScreen::modBar(int which) const
{
    // Two rows in the mod panel; the bar leaves room for a short label on the left and the value on the right.
    const Rect r = rect_[kModPanel];
    const int rowH = r.h / 2;
    const int cy = r.y + which * rowH + rowH / 2;
    const int barX = r.x + 60, barW = r.w - 60 - 84, barH = 18;
    return {barX, cy - barH / 2, barW, barH};
}

bool SynthScreen::touch(int32_t phase, int32_t x, int32_t y)
{
    // A drag belongs to whichever control it started on until the finger lifts, even if it leaves it. Each parameter is
    // one gesture, so the host records a move as one (SPEC 6, Parameters and the encoders; SPEC 9.7).
    using G = PluginBase::Gesture;
    auto hits = [&](const Rect& b) { // a generous band around a slider: fingers are wide
        return x >= b.x - 12 && x < b.x + b.w + 12 && y >= b.y - 8 && y < b.y + b.h + 8;
    };
    if (phase == SIXTEEN_TOUCH_DOWN)
    {
        if (rect_[kPadPanel].contains(x, y))
            drag_ = kDragPad;
        else if (hits(modBar(0)))
            drag_ = kDragTimbreMod;
        else if (hits(modBar(1)))
            drag_ = kDragMorphMod;
        else
            return false;
    }
    else if (drag_ == kDragNone)
        return false;
    const G g = phase == SIXTEEN_TOUCH_DOWN ? G::Begin : phase == SIXTEEN_TOUCH_UP ? G::End : G::None;
    if (drag_ == kDragPad)
    {
        double timbre, morph;
        padValues(x, y, timbre, morph);
        synth_.editFromScreen(synthIndex(kTimbre), timbre, g);
        synth_.editFromScreen(synthIndex(kMorph), morph, g);
    }
    else
    {
        const bool isTimbre = drag_ == kDragTimbreMod;
        const Rect bar = modBar(isTimbre ? 0 : 1);
        double vv = double(x - bar.x) / std::max(1, bar.w - 1) * 2.0 - 1.0; // -1 .. 1 across the bar
        vv = std::min(1.0, std::max(-1.0, vv));
        synth_.editFromScreen(synthIndex(isTimbre ? kTimbreMod : kMorphMod), vv, g);
    }
    if (phase == SIXTEEN_TOUCH_UP)
        drag_ = kDragNone;
    return true; // consumed: the host renders on its next frame
}

bool SynthScreen::selectorTurn(int32_t delta)
{
    // The big knob steps through the engines.
    const uint32_t i = synthIndex(kModel);
    const double now = synth_.value(i);
    const double next = std::min(double(kModelCount - 1), std::max(0.0, now + (delta > 0 ? 1 : delta < 0 ? -1 : 0)));
    if (next == now)
        return false;
    synth_.editFromScreen(i, next, PluginBase::Gesture::Single);
    return true;
}

// ---- The two versions of the extension ------------------------------------------------------------------------

namespace
{
SynthScreen& screenOf(const void* plugin)
{
    return static_cast<Synth*>(PluginBase::from(plugin))->screen();
}

// Version 2 (sixteen/screen.h).
bool preferredSize(const void*, uint16_t* w, uint16_t* h)
{
    *w = SIXTEEN_SCREEN_DEFAULT_WIDTH;
    *h = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
    return true;
}
void open2(const void* p, uint16_t w, uint16_t h)
{
    screenOf(p).open(w, h);
}
void close2(const void* p)
{
    screenOf(p).close();
}
uint32_t render2(const void* p, const sixteen_screen_surface_t* s, bool full, sixteen_screen_rect_t* dirty,
                 uint32_t max)
{
    Canvas c(s->pixels, s->width, s->height, s->stride);
    return screenOf(p).paint(c, full, dirty, max);
}
bool touch2(const void* p, int32_t phase, int32_t x, int32_t y)
{
    return screenOf(p).touch(phase, x, y);
}
bool turn2(const void* p, int32_t delta)
{
    return screenOf(p).selectorTurn(delta);
}

// Version 1 (sixteen/screen-v1.h): a fixed 780 x 285 canvas, rendered at the host's frame rate; render says whether
// anything changed. The same painting, with the dirty list thrown away.
void open1(const void* p)
{
    screenOf(p).open(SIXTEEN_SCREEN_V1_WIDTH, SIXTEEN_SCREEN_V1_HEIGHT);
}
bool render1(const void* p, const sixteen_screen_surface_v1_t* s, bool full)
{
    Canvas c(s->pixels, s->width, s->height, s->stride);
    sixteen_screen_rect_t dirty[SIXTEEN_SCREEN_MAX_DIRTY];
    return screenOf(p).paint(c, full, dirty, SIXTEEN_SCREEN_MAX_DIRTY) > 0;
}
} // namespace

const sixteen_plugin_screen_t SynthScreen::kVersion2 = {sizeof(sixteen_plugin_screen_t),
                                                        SIXTEEN_SCREEN_VERSION,
                                                        preferredSize,
                                                        open2,
                                                        close2,
                                                        render2,
                                                        touch2,
                                                        turn2,
                                                        nullptr}; // the selector's push does nothing here

// knobs is null: a version 1 host then pages through the parameters six at a time in their order, which this plug-in
// arranged to match its two remote-controls pages (SPEC 6, Parameters and the encoders).
const sixteen_plugin_screen_v1_t SynthScreen::kVersion1 = {open1, close2, render1, touch2, turn2, nullptr, nullptr};

} // namespace tpl
