// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
//
// render compares what each panel shows with the current values and repaints only the panels that changed, each clipped
// to its own rectangle, which it then reports as dirty.
#include "screen.h"

#include "spirals.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace spirals
{

namespace
{
using Ink = uint32_t;
// Night violet, and two colours with one meaning each: what goes up is ember, what goes down is ice, and what does both is
// the lilac between them. Each is a colour that a 16-bit screen shows without a change.
constexpr Ink kGround = 0xff181021, kWell = 0xff211431, kLine = 0xff423452, kLit = 0xff4a3c73, kInk = 0xfff7eff7, kSoft = 0xffa596bd, kUp = 0xffff794a,
              kDown = 0xff42cbe7, kBoth = 0xffc69aef;
constexpr int kSlop = 25;
constexpr int kRound = 5, kPanelRound = 9; // the corners of a key that is on, and of the two large panels
constexpr const char* const kTabNames[kPages] = {"Play", "Shift", "Echo", "LFO"};
constexpr const char* const kNoteNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

Ink mix(Ink a, Ink b, float amount)
{
    const auto t = static_cast<unsigned>(std::clamp(amount, 0.0f, 1.0f) * 256.0f);
    auto channel = [=](unsigned mask) { return (((a & mask) * (256 - t) + (b & mask) * t) >> 8) & mask; };
    return 0xff000000 | channel(0xff00ff) | channel(0xff00);
}
// Ice to lilac to ember
Ink between(float up) { return up < 0.0f ? mix(kBoth, kDown, -up) : mix(kBoth, kUp, up); }

float F(int v) { return static_cast<float>(v); }
float F(double v) { return static_cast<float>(v); }
int choice(double v) { return static_cast<int>(v + 0.5); }
int rounded(float v) { return static_cast<int>(v + (v < 0.0f ? -0.5f : 0.5f)); }
Rect inset(Rect r, int dx, int dy) { return {r.x + dx, r.y + dy, r.w - 2 * dx, r.h - 2 * dy}; }
// Cell (i, j) of a grid of n by m with gaps.
Rect cell(Rect r, int i, int n, int j = 0, int m = 1, int gap = 4)
{
    const int x0 = r.x + (r.w + gap) * i / n, x1 = r.x + (r.w + gap) * (i + 1) / n - gap;
    const int y0 = r.y + (r.h + gap) * j / m, y1 = r.y + (r.h + gap) * (j + 1) / m - gap;
    return {x0, y0, x1 - x0, y1 - y0};
}

// Words get smaller when they do not fit. Returns where they end.
int say(Canvas& c, int x, int y, const char* s, int height, Ink ink, int most = 999)
{
    int h = height;
    while (h > 8 && Canvas::textWidth(s, h) > most)
        --h;
    c.text(x, y + height - h, s, h, ink);
    return x + Canvas::textWidth(s, h);
}
void sayMiddle(Canvas& c, Rect r, const char* s, int height, Ink ink)
{
    while (height > 8 && Canvas::textWidth(s, height) > r.w - 6)
        --height;
    c.text(r.x + (r.w - Canvas::textWidth(s, height)) / 2, r.y + (r.h - height) / 2, s, height, ink);
}
// Only what is on has a shape. The rest is a word.
void key(Canvas& c, Rect r, bool on)
{
    if (! on)
        return;
    c.fill(r, kLit);
    c.corners(r, kRound, kGround);
}
void button(Canvas& c, Rect r, const char* name, bool on, int height = 12)
{
    key(c, r, on);
    sayMiddle(c, r, name, height, on ? kInk : kSoft);
}

// The top row: four ranges, and the three switches that change the way through the plug-in.
Rect rangeButton(Rect r, int i) { return cell({r.x, r.y, r.w * 250 / 504, r.h}, i, kRanges); }
constexpr Param kSwitches[3] = {pAntiReflect, pCross, pDelaySync};
constexpr const char* const kSwitchNames[3] = {"Anti Refl", "Cross", "Delay Sync"};
Rect switchButton(Rect r, int i)
{
    static constexpr int kEdges[4] = {262, 346, 408, 508};
    const int x = r.x + r.w * kEdges[i] / 504;
    return {x, r.y, r.x + r.w * kEdges[i + 1] / 504 - x - 4, r.h};
}

// Where a time that is no step of DELAY would be on its scale. Behind the end it is more than 1.
double delayPlace(double beats)
{
    int i = 0;
    while (i < kDelaySteps - 1 && kDelayBeats[i + 1] <= beats)
        ++i;
    if (i == kDelaySteps - 1)
        return beats > kDelayBeats[i] ? 2.0 : 1.0;
    return (i + std::log2(beats / kDelayBeats[i]) / std::log2(kDelayBeats[i + 1] / kDelayBeats[i])) / (kDelaySteps - 1);
}

Rect padArea(Rect r) { return inset(r, r.w * 16 / 504, r.h * 16 / 148); }

// How far the repeats wind, -1 .. 1. A note only shifts up, the more the higher it is.
double winding(const double* v) { return choice(v[pRange]) == kNote ? 0.5 + 0.5 * v[pShift] : v[pShift]; }

// The LFO's side: shapes, a pad with the rate across and the amount up and down, targets, and two switches.
struct LfoLayout
{
    Rect shapes, pad, targets, switches;
};
LfoLayout lfoLayout(Rect r)
{
    const int row = r.h * 34 / 184, gap = r.h * 6 / 184;
    const int pad = r.h - 3 * (row + gap);
    // The wave is on top: hosts put a button of their own over the page's top right corner.
    return {{r.x, r.y + pad + gap, r.w, row}, {r.x, r.y, r.w, pad}, {r.x, r.y + row + pad + 2 * gap, r.w, row}, {r.x, r.y + 2 * row + pad + 3 * gap, r.w, r.h - 2 * row - pad - 3 * gap}};
}

// Where the wave is now: a dot near its right end, which has the height of the pad to move in.
constexpr int kDotReach = 7;
int dotPlace(Rect pad) { return pad.x + pad.w - 14; }
Rect dotArea(Rect pad) { return {dotPlace(pad) - kDotReach, pad.y, 2 * kDotReach + 1, pad.h}; }

Rect targetButton(Rect r, int i) // the longest name has the widest button
{
    static constexpr int kEdges[kTargets + 1] = {0, 59, 121, 201, 262};
    const int x = r.x + r.w * kEdges[i] / 258;
    return {x, r.y, r.x + r.w * kEdges[i + 1] / 258 - x - 4, r.h};
}

// The filter curve goes from 20 Hz to 40 kHz. What is lower stands at its left end.
constexpr double kOctaves = 10.965784;
double hertzAt(Rect r, int x) { return 20.0 * std::exp2(kOctaves * std::clamp(static_cast<double>(x - r.x) / std::max(r.w - 1, 1), 0.0, 1.0)); }
int placeOf(Rect r, double hertz) { return r.x + static_cast<int>(std::log2(std::max(hertz, 20.0) / 20.0) / kOctaves * (r.w - 1) + 0.5); }

float shapeAt(int shape, float p) // one turn of an LFO, for its picture
{
    p -= std::floor(p);
    switch (shape)
    {
    case kSaw: return 1.0f - 2.0f * p;
    case kSquare: return p < 0.5f ? 1.0f : -1.0f;
    case kRandom:
    {
        static constexpr float kPicture[6] = {0.3f, -0.7f, 0.95f, -0.2f, 0.5f, -0.9f};
        return kPicture[static_cast<int>(p * 5.999f)];
    }
    default: return Around(p).across;
    }
}
void drawShape(Canvas& c, Rect r, int shape, Ink ink, float weight)
{
    const float mid = F(r.y) + 0.5f * F(r.h - 1), high = 0.5f * F(r.h - 1);
    // Steps, or pieces of the curve
    const bool steps = shape == kSquare || shape == kRandom;
    const int n = shape == kSquare ? 2 : shape == kRandom ? 6 : shape == kSaw ? 1 : 14;
    float x0 = F(r.x), y0 = mid - high * shapeAt(shape, 0.0f);
    for (int i = 1; i <= n; ++i)
    {
        const float p = F(i) / F(n), x = F(r.x) + p * F(r.w - 1), y = mid - high * shapeAt(shape, std::min(steps ? p + 0.01f : p, 0.9999f));
        if (steps)
        {
            c.stroke(x0, y0, x, y0, ink, weight);
            if (std::fabs(y - y0) > 0.5f)
                c.stroke(x, y0, x, y, ink, weight);
        }
        else
            c.thread(x0, y0, x, y, ink, weight);
        x0 = x;
        y0 = y;
    }
}
} // namespace

// ---- What there is to show --------------------------------------------------------------------------------------

void SpiralsScreen::open(int width, int height)
{
    width_ = width;
    height_ = height;
    // Laid out for 780 x 285, stretched to whatever the host gives.
    auto place = [&](int x, int y, int w, int h) {
        const int x0 = x * width / 780, y0 = y * height / 285;
        return Rect{x0, y0, (x + w) * width / 780 - x0, (y + h) * height / 285 - y0};
    };
    rect_[kTop] = place(6, 6, 504, 32);
    rect_[kPad] = place(6, 42, 504, 148);
    rect_[kSide] = place(516, 6, 258, 184);
    for (int i = 0; i < kSix; ++i)
        rect_[kFirstKnob + i] = place(6 + 128 * i, 194, 128, 54);
    rect_[kTabs] = place(6, 252, 560, 33);
    // The name stays, and the level beside it moves all the time.
    const Rect both = place(576, 252, 198, 33);
    const int name = 4 + Canvas::textWidth("Spirals", 16) + 6;
    rect_[kName] = {both.x, both.y, name, both.h};
    rect_[kLamp] = {both.x + name, both.y, both.w - name, both.h};
    valid_ = false;
    clock_ = 0;
    endDrag(); // a new canvas: everything is somewhere else now
    plugin_.screenOpen(true);
    plugin_.suggestPage(static_cast<uint32_t>(page_));
}

void SpiralsScreen::close()
{
    endDrag();
    plugin_.screenOpen(false);
}

SpiralsScreen::Look SpiralsScreen::look() const
{
    const Engine::View& view = plugin_.view();
    Look v = {};
    for (uint32_t i = 0; i < kParams; ++i)
        v.v[i] = plugin_.value(i);
    v.page = page_;
    v.turn = static_cast<int>(turn_ * 512.0f);
    v.lfo = rounded(100.0f * view.lfo.load(std::memory_order_relaxed));
    const float level = view.level.load(std::memory_order_relaxed);
    v.level = level < 0.001f ? 0 : std::clamp(static_cast<int>(20.0f + log2Of(level) * 2.0f), 0, 22);
    v.tempo = rounded(100.0f * view.tempo.load(std::memory_order_relaxed));
    if (valid_ && v.v[pDelay] == shown_.v[pDelay] && v.v[pDelaySync] == shown_.v[pDelaySync] && v.tempo == shown_.tempo)
        v.tenths = shown_.tenths;
    else
    {
        const bool sync = v.v[pDelaySync] > 0.5;
        const double seconds = sync ? kDelayBeats[stepOf(v.v[pDelay], kDelaySteps)] * 6000.0 / std::max(v.tempo, 100) : delaySeconds(v.v[pDelay]);
        v.tenths = static_cast<int>(std::lround(seconds * 10000.0));
    }
    v.note = static_cast<int>(view.note.load(std::memory_order_relaxed));
    return v;
}

bool SpiralsScreen::movesLfo(const Look& a, const Look& b)
{
    for (const int p : {pShape, pRate, pRateSync, pAmount, pStereo, pTarget})
        if (a.v[p] != b.v[p])
            return true;
    return false;
}

bool SpiralsScreen::differs(int panel, const Look& a, const Look& b) const
{
    const auto moved = [&](std::initializer_list<int> params) {
        for (const int p : params)
            if (a.v[p] != b.v[p])
                return true;
        return false;
    };
    switch (panel)
    {
    case kTop: return moved({pRange, pAntiReflect, pCross, pDelaySync});
    case kPad: return moved({pRange, pShift, pDelay, pDelaySync, pFeedback}) || a.tenths != b.tenths || (choice(a.v[pRange]) == kNote && a.note != b.note);
    case kSide:
        if (a.page != b.page)
            return true;
        switch (a.page)
        {
        case kPagePlay: return moved({pRange, pShift, pSideband, pFeedback, pSmear}) || a.turn != b.turn || (winding(a.v) != 0.0 && a.level != b.level);
        case kPageShift: return moved({pPhase, pSideband});
        case kPageEcho: return moved({pHighPass, pLowPass});
        default: return movesLfo(a, b) || a.lfo != b.lfo;
        }
    case kTabs: return a.page != b.page;
    case kName: return false;
    case kLamp: return a.level != b.level;
    default:
    {
        const int p = plugin_.indexOf(kPageTable[a.page].params[panel - kFirstKnob]);
        return a.page != b.page || moved({p}) || (p == pShift && moved({pRange})) || (p == pDelay && moved({pDelaySync})) || (p == pRate && moved({pRateSync}));
    }
    }
}

// ---- Painting ----------------------------------------------------------------------------------------------------

uint32_t SpiralsScreen::paint(Canvas& c, bool full, sixteen_screen_rect_t* dirty, uint32_t most, uint32_t clock)
{
    plugin_.screenRendered(); // from here on, a change asks for a new render
    if (most == 0)
    {
        // No room to report a rectangle: paint nothing, so that no pixel changes unreported.
        if (full)
            valid_ = false;
        return 0;
    }
    if (c.width() != width_ || c.height() != height_)
        open(c.width(), c.height());
    // The spiral turns the way the repeats go, faster for a wider shift.
    if (clock != 0 && clock_ != 0)
    {
        const float passed = 0.001f * F(static_cast<int>(std::min(clock - clock_, 100u)));
        double v[kParams] = {};
        v[pRange] = plugin_.value(pRange);
        v[pShift] = plugin_.value(pShift);
        turn_ += passed * 0.9f * F(winding(v));
        turn_ -= std::floor(turn_);
    }
    clock_ = clock;

    const Look now = look();
    full = full || ! valid_;
    const Rect whole = {0, 0, c.width(), c.height()};
    Rect painted[kPanels];
    uint32_t count = 0;
    if (full)
    {
        c.setClip(whole);
        c.fill(whole, kGround);
    }
    for (int p = 0; p < kPanels; ++p)
    {
        if (! full && ! differs(p, now, shown_))
            continue;
        Rect r = rect_[p].intersect(whole);
        if (r.empty())
            continue;
        // On very small canvases the wave insets overlap the controls. Repaint the whole panel there.
        if (p == kSide && ! full && now.page == kPageLfo && now.page == shown_.page && ! movesLfo(now, shown_) &&
            r.w > 20 && lfoLayout(r).pad.h > 16)
        {
            // The LFO goes on all the time, and only its dot moves.
            const Rect pad = lfoLayout(rect_[kSide]).pad;
            r = r.intersect(dotArea(pad));
            c.setClip(r);
            drawWave(c, pad, now, r);
            painted[count++] = r;
            continue;
        }
        c.setClip(r); // a panel cannot paint outside its own rectangle
        // Most of the picture beside the pad moves all the time. The large panels have a ground of their own.
        if (p != kPad && (p != kSide || now.page == kPageLfo))
            c.fill(r, kGround);
        draw(c, p, now);
        painted[count++] = r;
    }
    shown_ = now;
    valid_ = true;

    auto out = [](const Rect& r) {
        return sixteen_screen_rect_t{static_cast<int16_t>(r.x), static_cast<int16_t>(r.y), static_cast<uint16_t>(r.w),
                                     static_cast<uint16_t>(r.h)};
    };
    if (full)
    {
        dirty[0] = out(whole);
        return 1;
    }
    if (count > most)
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

void SpiralsScreen::draw(Canvas& c, int panel, const Look& v)
{
    switch (panel)
    {
    case kTop: drawTop(c, v); break;
    case kPad: drawPad(c, v); break;
    case kSide:
        switch (v.page)
        {
        case kPagePlay: drawSpiral(c, rect_[kSide], v); break;
        case kPageShift: drawSidebands(c, rect_[kSide], v); break;
        case kPageEcho: drawFilters(c, rect_[kSide], v); break;
        default: drawLfo(c, rect_[kSide], v); break;
        }
        break;
    case kTabs: drawTabs(c); break;
    case kName: drawName(c); break;
    case kLamp: drawLamp(c, v); break;
    default: drawKnob(c, panel - kFirstKnob, v); break;
    }
}

void SpiralsScreen::drawTop(Canvas& c, const Look& v)
{
    for (int i = 0; i < kRanges; ++i)
        button(c, rangeButton(rect_[kTop], i), choiceText(pRange, i), choice(v.v[pRange]) == i);
    for (int i = 0; i < 3; ++i)
        button(c, switchButton(rect_[kTop], i), kSwitchNames[i], v.v[kSwitches[i]] > 0.5);
}

void SpiralsScreen::drawPad(Canvas& c, const Look& v)
{
    const Rect r = rect_[kPad], a = padArea(r);
    const int range = choice(v.v[pRange]), mid = a.y + a.h / 2;
    const bool sync = v.v[pDelaySync] > 0.5;
    const double shift = v.v[pShift], delay = v.v[pDelay];
    // Dusk: the sky above the horizon glows warmer the higher it is, the water below it colder the deeper.
    for (int y = r.y; y < r.y + r.h; ++y)
    {
        const float d = 2.0f * F(y < mid ? mid - y : y - mid) / F(a.h), glow = 0.24f * d * (0.35f + 0.65f * d);
        const bool up = y < mid;
        c.shade({r.x, y, r.w, 1}, range == kNote ? mix(kWell, kUp, up ? 0.08f + glow : 0.08f * (1.0f - d)) : mix(kWell, up ? kUp : kDown, glow));
    }
    // Times across
    char s[40];
    static constexpr struct
    {
        double ms;
        const char* name;
    } kTimes[] = {{0.1, "0.1"}, {1.0, "1 ms"}, {10.0, "10"}, {100.0, "100"}};
    const auto across = [&](double at) { return a.x + static_cast<int>(at * (a.w - 1) + 0.5); };
    const auto time = [&](double at, const char* name) {
        const int x = across(at);
        c.fill({x - 1, mid - 4, 2, 8}, kSoft);
        c.text(x - Canvas::textWidth(name, 9) / 2, r.y + r.h - 15, name, 9, kSoft);
    };
    if (sync)
        for (const int i : {2, 5, 8, 11, 14})
            time(knobOf(i, kDelaySteps), delayStepText(i));
    else
        for (const auto& t : kTimes)
            time(delayKnob(t.ms * 0.001), t.name);
    // Shifts up and down, on the right
    for (const int i : {-4, -2, 2, 4})
    {
        const int steps = std::abs(i);
        static constexpr const char* const kNames[2][2] = {{"10 Hz", "80 Hz"}, {"1 kHz", "8 kHz"}};
        const int y = mid - a.h * i / 10;
        const char* name = range == kBeat ? cycleText(steps == 2 ? 4 : 8) : range == kNote ? (steps == 2 ? "10 st" : "19 st") : kNames[range][steps / 2 - 1];
        c.text(r.x + r.w - 12 - Canvas::textWidth(name, 9), y - 4, name, 9, kSoft);
    }

    // Where it stands, and its light on the horizon
    const int x = across(delay);
    const auto upwards = [&](double at) { return a.y + static_cast<int>((1.0 - at) * 0.5 * (a.h - 1) + 0.5); };
    const int y = upwards(shift);
    const double wind = winding(v.v);
    const Ink ink = between(wind > 0.0 ? 1.0f : wind < 0.0 ? -1.0f : 0.0f);
    for (int at = 0; at < r.w; at += 8)
    {
        const float far = F(std::abs(r.x + at + 4 - x)) / 170.0f, light = far < 1.0f ? (1.0f - far) * (1.0f - far) : 0.0f;
        c.fill({r.x + at, mid - 1, std::min(8, r.w - at), 2}, mix(mix(kLine, kSoft, 0.35f), ink, light));
    }
    c.glow(x, y, 34, ink, 0.45f);
    // The repeats that follow: each one later than the one before, and shifted once more.
    const double hertz = shiftHertz(shift, range == kWide), beats = kDelayBeats[stepOf(delay, kDelaySteps)], seconds = delaySeconds(delay);
    float level = 1.0f;
    for (int k = 2; k <= 16; ++k)
    {
        level *= F(v.v[pFeedback]);
        const double later = sync ? delayPlace(k * beats) : delayKnob(std::min(k * seconds, 4.0)), octaves = std::log2(static_cast<double>(k));
        const double higher = shift == 0.0 && range != kNote ? 0.0
                              : range == kNote               ? shift + 12.0 * octaves / kNoteReach
                              : range == kBeat               ? (shift < 0.0 ? -1.0 : 1.0) * (std::fabs(shift) + octaves / kCycles)
                                                             : std::fabs(k * hertz) > (range == kWide ? 20000.0 : 200.0) ? 2.0
                                                             : shiftKnob(k * hertz, range == kWide);
        if (level < 0.05f || later > 1.0 || std::fabs(higher) > 1.0 || across(later) > r.x + r.w - 64)
            break;
        c.dot(F(across(later)), F(upwards(higher)), 2.0f + 5.0f * std::sqrt(level), mix(kWell, ink, 0.2f + 0.75f * level));
    }
    c.dot(F(x), F(y), 11.0f, ink);

    // In numbers, on the left, out of the way of the finger when that is there
    char more[24];
    const bool low = x < r.x + 170 && y < r.y + r.h / 2;
    const int top = low ? r.y + r.h - 56 : r.y + 9;
    shiftText(shift, range, s, sizeof s);
    int end = say(c, r.x + 12, top, s, 16, kInk);
    if (range == kNote)
    {
        const int key = v.note + nearestStep(shift * kNoteReach);
        std::snprintf(more, sizeof more, "%s%d", kNoteNames[(key + 120) % 12], (key + 120) / 12 - 11);
        say(c, end + 12, top, more, 16, ink);
    }
    const double ms = v.tenths * 0.1;
    std::snprintf(more, sizeof more, ms < 100.0 ? "%.1f ms" : "%.0f ms", ms);
    delayText(delay, sync, s, sizeof s);
    end = say(c, r.x + 12, top + 23, s, 13, kInk);
    if (sync)
        say(c, end + 12, top + 23, more, 13, kSoft);
    c.corners(r, kPanelRound, kGround);
}

// The repeats on a spiral, from the outside in: how many there are is FEEDBACK, how far they wind is SHIFT, and SMEAR
// draws each of them out.
void SpiralsScreen::drawSpiral(Canvas& c, Rect r, const Look& v)
{
    c.fill(r, kWell);
    const float cx = F(r.x) + 0.5f * F(r.w), cy = F(r.y) + 0.5f * F(r.h), radius = 0.5f * F(std::min(r.w, r.h)) - 12.0f;
    const float shift = F(winding(v.v)), side = F(v.v[pSideband]), feedback = F(v.v[pFeedback]), smear = F(v.v[pSmear]);
    constexpr int kRepeats = 16;
    const float base = F(v.turn) / 512.0f;
    if (shift == 0.0f)
    {
        // Nothing winds: rings, each inside the one before.
        float level = 1.0f;
        for (int k = 0; k < 5 && level > 0.04f; ++k, level *= feedback)
        {
            const float at = radius * (1.0f - 0.19f * F(k)), blur = std::min(smear * F(2 * k + 3), 11.0f);
            if (blur > 1.0f)
                c.arc(cx, cy, at, 0.0f, 1.0f, mix(kWell, kBoth, 0.3f * level), blur);
            c.arc(cx, cy, at, 0.0f, 1.0f, mix(kWell, kBoth, (0.1f + 0.75f * level) * (1.0f - 0.7f * smear)), 2.2f);
        }
    }
    for (int arm = 0; arm < 2 && shift != 0.0f; ++arm)
    {
        // The arm of what goes against the shift is behind the other.
        const float way = (arm == 0) == (side >= 0.0f) ? -1.0f : 1.0f, share = 0.5f * (1.0f + way * side);
        if (share < 0.02f)
            continue;
        const float wind = way * shift * 0.21f;
        const Ink ink = between(wind > 0.0f ? 1.0f : -1.0f);
        const auto place = [&](float k, float& x, float& y) {
            const Around a(way * base + wind * k);
            const float at = radius * (1.0f - 0.92f * k / F(kRepeats));
            x = cx + at * a.across;
            y = cy - at * a.up;
        };
        // The thread
        float x0, y0, x1, y1;
        place(0.0f, x0, y0);
        for (int k = 1; k <= 4 * kRepeats; ++k)
        {
            place(0.25f * F(k), x1, y1);
            c.thread(x0, y0, x1, y1, mix(kWell, ink, 0.36f - 0.004f * F(k)), 2.0f);
            x0 = x1;
            y0 = y1;
        }
        float level[kRepeats];
        int many = 0;
        for (float now = std::sqrt(share); many < kRepeats && now > 0.04f; now *= feedback)
            level[many++] = now;
        const auto shade = [&](int k) { return mix(kWell, ink, (0.25f + 0.75f * level[k]) * (1.0f - 0.3f * smear)); };
        const auto size = [&](int k) { return (2.0f + 8.0f * std::sqrt(level[k])) * (1.0f - 0.3f * smear); };
        // From the quietest to the loudest: first what each is drawn out to, along the thread as far as that has room.
        const float step = 0.92f * radius / F(kRepeats), room = 0.8f * step + 60.0f * std::fabs(wind);
        for (int k = many - 1; k >= 0 && smear > 0.005f; --k)
        {
            const float half = std::min(smear * (0.03f + 0.025f * F(k + 1)), 0.48f), broad = std::max(std::min(1.7f * size(k), room) - 2.0f, 0.0f);
            const float along = std::min(half / std::fabs(wind), 0.8f) / half * (wind > 0.0f ? 1.0f : -1.0f);
            const int n = 4 + static_cast<int>(half * 36.0f);
            const Ink faint = mix(kWell, shade(k), 0.5f);
            for (int i = 0; i <= n; ++i)
            {
                const float t = F(2 * i) / F(n) - 1.0f, far = radius - step * (F(k) + along * half * t);
                const Around angle(way * base + wind * F(k) + half * t);
                x1 = cx + far * angle.across;
                y1 = cy - far * angle.up;
                const float weight = 2.0f + broad * (1.0f - std::fabs(t - 1.0f / F(n))); // it runs thin at both ends
                if (i > 0 && weight < 4.0f)
                    c.thread(x0, y0, x1, y1, faint, weight);
                else if (i > 0) // where it is broad, a bend needs round ends
                    c.stroke(x0, y0, x1, y1, faint, weight);
                x0 = x1;
                y0 = y1;
            }
        }
        for (int k = many - 1; k >= 0; --k)
        {
            place(F(k), x0, y0);
            if (k == 0) // the first repeat shines as loud as the sound is
                c.glow(static_cast<int>(x0 + 0.5f), static_cast<int>(y0 + 0.5f), 24, ink, share * (0.2f + 0.03f * F(std::min(v.level, 20))));
            c.dot(x0, y0, size(k), shade(k));
        }
    }
    c.text(r.x + 10, r.y + 9, "Feedback", 10, kSoft);
    c.text(r.x + r.w - 10 - Canvas::textWidth("Smear", 10), r.y + r.h - 18, "Smear", 10, kSoft);
    c.corners(r, kPanelRound, kGround);
}

// The two sidebands beside the input's own pitch, and the oscillator's hand.
void SpiralsScreen::drawSidebands(Canvas& c, Rect r, const Look& v)
{
    c.fill(r, kWell);
    const float side = F(v.v[pSideband]);
    const int cx = r.x + r.w / 2, floor = r.y + r.h - 26, high = r.h - 52, wide = std::max(r.w * 8 / 258, 2), off = r.w * 82 / 258;
    const auto bar = [&](int x, float level, Ink ink, const char* name) {
        const float half = 0.5f * F(wide), top = F(floor - high) + half, foot = F(floor) - half;
        c.stroke(F(x), top, F(x), foot, kLine, F(wide));
        if (level > 0.002f) // all the way up or down: a full pill, or a dot that shrinks to nothing
            c.stroke(F(x), foot - level * (foot - top), F(x), foot, mix(kLine, ink, std::min(4.0f * level, 1.0f)), F(wide));
        c.text(x - Canvas::textWidth(name, 11) / 2, floor + 8, name, 11, level > 0.02f ? ink : kSoft);
    };
    bar(cx - off, 0.5f * (1.0f - side), kDown, "Down");
    bar(cx + off, 0.5f * (1.0f + side), kUp, "Up");
    // PHASE
    const float y = F(floor) - 0.5f * F(high), radius = 40.0f * F(r.w) / 258.0f;
    const Around a(F(v.v[pPhase]));
    c.arc(F(cx), y, radius, 0.0f, 1.0f, kLine, 3.0f);
    if (std::fabs(v.v[pPhase]) > 0.0016)
        c.arc(F(cx), y, radius, 0.0f, F(v.v[pPhase]), kBoth, 4.0f);
    c.stroke(F(cx), y, F(cx) + (radius - 6.0f) * a.across, y - (radius - 6.0f) * a.up, kInk, 4.0f);
    c.dot(F(cx), y, 5.0f, kInk);
    c.text(cx - Canvas::textWidth("Phase", 11) / 2, floor + 8, "Phase", 11, kSoft);
    c.corners(r, kPanelRound, kGround);
}

void SpiralsScreen::drawFilters(Canvas& c, Rect r, const Look& v)
{
    c.fill(r, kWell);
    const Rect g = inset(r, 10, 10);
    for (const auto& [hertz, name] : {std::pair<double, const char*>{100.0, "100"}, {1000.0, "1 kHz"}, {10000.0, "10"}})
    {
        const int x = placeOf(g, hertz);
        c.text(x - Canvas::textWidth(name, 9) / 2, r.y + r.h - 15, name, 9, kSoft);
    }
    const double low = highPassHertz(v.v[pHighPass]), high = lowPassHertz(v.v[pLowPass]);
    const int floor = r.y + r.h - 24, top = r.y + 34;
    // Both filters fall by 12 dB for each octave. f4 is the fourth power of a frequency, low4 and high4 are what it is
    // multiplied by to compare it with each of them.
    const auto fourth = [](double x) { return F(x * x * x * x); };
    const float low4 = fourth(1.0 / low), high4 = v.v[pLowPass] >= 0.9995 ? 0.0f : fourth(1.0 / high);
    const auto heightAt = [&](float f4) {
        const float a = f4 * low4, level = 3.0103f * log2Of(a / ((1.0f + a) * (1.0f + f4 * high4)));
        return static_cast<int>(std::clamp((level + 36.0f) / 36.0f, 0.0f, 1.0f) * F(floor - top) + 0.5f);
    };
    // Out to the edges of the panel, by a step of the same size from column to column. The curve has one top, so what is
    // under it is one piece in each row.
    const double octaves = kOctaves / std::max(g.w - 1, 1);
    const auto at = [&](int x) { return fourth(20.0 * std::exp2(octaves * (x - g.x))); };
    const float next = fourth(std::exp2(2.0 * octaves)), before = 1.0f / next, sixth = next * next * next;
    int left = r.x, right = r.x + (r.w - 1) / 2 * 2;
    float fromLeft = at(left), fromRight = at(right);
    int leftHeight = heightAt(fromLeft), rightHeight = heightAt(fromRight);
    for (int h = 1;; ++h)
    {
        for (; leftHeight < h && left <= right; left += 2)
            leftHeight = heightAt(fromLeft *= next);
        for (; rightHeight < h && right >= left; right -= 2)
            rightHeight = heightAt(fromRight *= before);
        if (left > right)
            break;
        c.fill({left, floor - h, right + 2 - left, 1}, mix(kWell, kBoth, 0.26f));
    }
    float f4 = at(r.x);
    int last = heightAt(f4);
    for (int x = r.x; x < r.x + r.w; x += 6)
    {
        f4 *= sixth;
        const int h = heightAt(f4);
        if (h > 0 || last > 0)
            c.thread(F(x), F(floor - last), F(x + 6), F(floor - h), kBoth, 2.6f);
        last = h;
    }
    c.fill({r.x, floor, r.w, 2}, mix(kLine, kSoft, 0.35f));
    char s[24];
    for (int i = 0; i < 2; ++i)
    {
        const int p = i == 0 ? pHighPass : pLowPass, x = placeOf(g, i == 0 ? low : high);
        const int y = floor - heightAt(fourth(i == 0 ? std::max(low, 20.0) : high));
        c.dot(F(x), F(y), 7.0f, kInk);
        plugin_.valueText(static_cast<uint32_t>(p), v.v[p], s, sizeof s);
        c.text(i == 0 ? r.x + 10 : r.x + r.w - 46 - Canvas::textWidth(s, 12), r.y + 10, s, 12, kInk);
    }
    c.corners(r, kPanelRound, kGround);
}

void SpiralsScreen::drawLfo(Canvas& c, Rect r, const Look& v)
{
    const LfoLayout at = lfoLayout(r);
    const int shape = choice(v.v[pShape]);
    for (int i = 0; i < kShapes; ++i)
    {
        const Rect b = cell(at.shapes, i, kShapes);
        key(c, b, i == shape);
        drawShape(c, inset(b, b.w / 4, b.h * 10 / 34), i, i == shape ? kInk : kSoft, 2.2f);
    }
    drawWave(c, at.pad, v, at.pad);
    for (int i = 0; i < kTargets; ++i)
        button(c, targetButton(at.targets, i), choiceText(pTarget, i), choice(v.v[pTarget]) == i);
    button(c, cell(at.switches, 0, 2), "Sync", v.v[pRateSync] > 0.5);
    button(c, cell(at.switches, 1, 2), "Stereo", v.v[pStereo] > 0.5);
}

// The wave as tall as the amount, upside down below 0, and where it is now. `only` is what will be seen of it.
void SpiralsScreen::drawWave(Canvas& c, Rect pad, const Look& v, Rect only)
{
    const int shape = choice(v.v[pShape]);
    c.fill(pad, kWell);
    const float amount = F(v.v[pAmount]), mid = F(pad.y) + 0.5f * F(pad.h);
    c.fill({pad.x, static_cast<int>(mid) - 1, pad.w, 2}, kLine);
    const Rect wave = inset(pad, 10, 8);
    const int turns = 1 + static_cast<int>(v.v[pRate] * 5.0);
    const Ink ink = between(amount > 0.0f ? 1.0f : amount < 0.0f ? -1.0f : 0.0f);
    const float high = 0.5f * F(wave.h) * amount;
    const int n = 96;
    float x0 = 0.0f, y0 = 0.0f;
    const int from = std::clamp((only.x - 4 - wave.x) * n / std::max(wave.w - 1, 1) - 1, 0, n);
    for (int i = from; i <= n; ++i)
    {
        const float p = F(i) / F(n), x = F(wave.x) + p * F(wave.w - 1);
        const float y = mid - high * (shape == kRandom ? shapeAt(shape, p * F(turns) * 0.33f) : shapeAt(shape, p * F(turns) * 0.9999f));
        if (i > from)
            c.thread(x0, y0, x, y, ink, 2.6f);
        x0 = x;
        y0 = y;
    }
    c.dot(F(dotPlace(pad)), mid - high * 0.01f * F(v.lfo), 5.0f, kInk);
    c.text(pad.x + 8, pad.y + 6, "Amount", 9, kSoft);
    c.text(pad.x + pad.w - 8 - Canvas::textWidth("Rate", 9), pad.y + pad.h - 14, "Rate", 9, kSoft);
    c.corners(pad, kPanelRound, kGround);
}

void SpiralsScreen::drawKnob(Canvas& c, int i, const Look& v)
{
    const Rect r = rect_[kFirstKnob + i];
    const int p = plugin_.indexOf(kPageTable[page_].params[i]);
    if (p < 0)
        return;
    const ParamInfo& d = kParamTable[p];
    const double x = v.v[p], at = (x - d.min) / (d.max - d.min);
    const float cx = F(r.x + 24), cy = F(r.y) + 0.5f * F(r.h) + 1.0f;
    constexpr float kSweep = 0.375f, kRadius = 18.0f; // turns to either side of the top
    const bool list = (d.flags & CLAP_PARAM_IS_ENUM) != 0;
    const Ink ink = d.min < 0.0 && p != pPhase ? between(x > 0.0 ? 1.0f : x < 0.0 ? -1.0f : 0.0f) : kBoth;
    c.arc(cx, cy, kRadius, -kSweep, kSweep, kLine, 5.0f);
    if (list)
    {
        const int n = static_cast<int>(d.max) + 1;
        const float half = kSweep / F(n), to = (F(2 * choice(x) + 1) / F(n) - 1.0f) * kSweep;
        if (! (n == 2 && x < 0.5))
            c.arc(cx, cy, kRadius, n == 2 ? -kSweep : to - half + 0.01f, n == 2 ? kSweep : to + half - 0.01f, kBoth, 5.0f);
    }
    else
    {
        const double zero = d.min < 0.0 ? 0.5 : 0.0;
        const float from = F(2.0 * std::min(at, zero) - 1.0) * kSweep, to = F(2.0 * std::max(at, zero) - 1.0) * kSweep;
        if (to - from > 0.004f)
            c.arc(cx, cy, kRadius, from, to, ink, 5.0f);
        const Around a(F(2.0 * at - 1.0) * kSweep);
        c.stroke(cx + 6.0f * a.across, cy - 6.0f * a.up, cx + 14.0f * a.across, cy - 14.0f * a.up, kInk, 4.0f);
    }
    char s[32];
    plugin_.valueText(static_cast<uint32_t>(p), x, s, sizeof s);
    const int words = r.x + 51, most = r.x + r.w - 2 - words;
    say(c, words, r.y + 11, d.name, 10, kSoft, most);
    say(c, words, r.y + 29, s, 14, kInk, most);
}

void SpiralsScreen::drawTabs(Canvas& c)
{
    for (int i = 0; i < kPages; ++i)
    {
        button(c, cell(rect_[kTabs], i, kPages), kTabNames[i], i == page_, 13);
    }
}

void SpiralsScreen::drawName(Canvas& c)
{
    const Rect r = rect_[kName];
    say(c, r.x + 4, r.y + (r.h - 16) / 2, "Spirals", 16, kInk);
}

// How loud the repeats are
void SpiralsScreen::drawLamp(Canvas& c, const Look& v)
{
    const Rect r = rect_[kLamp], line = {r.x + 6, r.y + r.h / 2 - 2, r.w - 10, 4};
    c.fill(line, kLine);
    c.fill({line.x, line.y, line.w * std::min(v.level, 20) / 20, line.h}, v.level > 18 ? kUp : kBoth);
    c.corners(line, 2, kGround);
}

// ---- The finger -------------------------------------------------------------------------------------------------

SpiralsScreen::Target SpiralsScreen::hitSide(int x, int y) const
{
    using T = Target;
    const Rect r = rect_[kSide];
    switch (page_)
    {
    case kPagePlay: return {T::kPlace, pSmear, pFeedback, 0, inset(r, 12, 12)};
    case kPageShift: return {T::kPlace, pSideband, pPhase, 0, inset(r, 24, 12)};
    case kPageEcho:
    {
        const Rect g = inset(r, 10, 10);
        const int low = placeOf(g, highPassHertz(plugin_.value(pHighPass))), high = placeOf(g, lowPassHertz(plugin_.value(pLowPass)));
        // The corner that is nearer; where they meet, the one that can move there.
        const bool first = std::abs(x - low) != std::abs(x - high) ? std::abs(x - low) < std::abs(x - high) : x < low;
        return {T::kFilter, first ? int{pHighPass} : int{pLowPass}, -1, 0, g};
    }
    default: break;
    }
    const LfoLayout at = lfoLayout(r);
    for (int i = 0; i < 4; ++i)
    {
        if (cell(at.shapes, i, kShapes, 0, 1, 0).contains(x, y))
            return {T::kChoose, pShape, -1, i, {}};
        if (targetButton(at.targets, i).contains(x, y))
            return {T::kChoose, pTarget, -1, i, {}};
    }
    if (at.switches.contains(x, y))
        return {T::kStep, x < r.x + r.w / 2 ? int{pRateSync} : int{pStereo}, -1, 0, {}};
    if (at.pad.contains(x, y))
        return {T::kPlace, pRate, pAmount, 0, inset(at.pad, 10, 8)};
    return {};
}

SpiralsScreen::Target SpiralsScreen::hit(int x, int y) const
{
    using T = Target;
    for (int i = 0; i < kRanges; ++i)
        if (rangeButton(rect_[kTop], i).contains(x, y))
            return {T::kChoose, pRange, -1, i, {}};
    for (int i = 0; i < 3; ++i)
        if (switchButton(rect_[kTop], i).contains(x, y))
            return {T::kStep, static_cast<int>(kSwitches[i]), -1, 0, {}};
    if (rect_[kPad].contains(x, y))
        return {T::kPlace, pDelay, pShift, 0, padArea(rect_[kPad])};
    if (rect_[kSide].contains(x, y))
        return hitSide(x, y);
    for (int i = 0; i < kSix; ++i)
        if (rect_[kFirstKnob + i].contains(x, y))
            if (const int p = plugin_.indexOf(kPageTable[page_].params[i]); p >= 0)
                return {T::kKnob, p, -1, 0, rect_[kFirstKnob + i]};
    for (int i = 0; i < kPages; ++i)
        if (cell(rect_[kTabs], i, kPages, 0, 1, 0).contains(x, y))
            return {T::kTab, -1, -1, i, {}};
    return {};
}

// Turning SYNC on or off keeps the time, or the length that is nearest to it.
void SpiralsScreen::toggle(int param)
{
    using G = PluginBase::Gesture;
    const auto p = static_cast<uint32_t>(param);
    const bool on = plugin_.value(p) <= 0.5;
    const double beat = 60.0 / std::max(static_cast<double>(plugin_.view().tempo.load(std::memory_order_relaxed)), 1.0);
    const auto nearest = [](const float* list, int count, double beats) {
        int best = 0;
        for (int i = 1; i < count; ++i)
            if (std::fabs(std::log(list[i] / beats)) < std::fabs(std::log(list[best] / beats)))
                best = i;
        return knobOf(best, count);
    };
    plugin_.editFromScreen(p, on ? 1.0 : 0.0, G::Single);
    if (p == pDelaySync)
    {
        const double v = plugin_.value(pDelay);
        plugin_.editFromScreen(pDelay, on ? nearest(kDelayBeats, kDelaySteps, delaySeconds(v) / beat) : delayKnob(kDelayBeats[stepOf(v, kDelaySteps)] * beat), G::Single);
    }
    if (p == pRateSync)
    {
        const double v = plugin_.value(pRate), hertz = std::max(rateHertz(v), 1e-3);
        plugin_.editFromScreen(pRate, on ? nearest(kRateBeats, kRateSteps, 1.0 / (hertz * beat)) : rateKnob(1.0 / (kRateBeats[stepOf(v, kRateSteps)] * beat)), G::Single);
    }
}

void SpiralsScreen::act(const Target& t)
{
    using G = PluginBase::Gesture;
    using T = Target;
    const auto p = static_cast<uint32_t>(t.param);
    switch (t.kind)
    {
    case T::kChoose:
        if (choice(plugin_.value(p)) != t.value)
            plugin_.editFromScreen(p, t.value, G::Single);
        break;
    case T::kStep: toggle(t.param); break;
    case T::kKnob:
        // A tap goes to the next choice.
        if (p == pDelaySync || p == pRateSync)
            toggle(t.param);
        else if (kParamTable[p].flags & CLAP_PARAM_IS_ENUM)
            plugin_.editFromScreen(p, (choice(plugin_.value(p)) + 1) % (static_cast<int>(kParamTable[p].max) + 1), G::Single);
        break;
    case T::kTab:
        page_ = t.value;
        plugin_.suggestPage(static_cast<uint32_t>(page_));
        break;
    default: break;
    }
}

void SpiralsScreen::slide(const Target& t, int x, int y, int phase)
{
    using G = PluginBase::Gesture;
    const G g = phase == SIXTEEN_TOUCH_DOWN ? G::Begin : phase == SIXTEEN_TOUCH_UP ? G::End : G::None;
    const auto place = [&](int p, double at) {
        const ParamInfo& d = kParamTable[p];
        at = std::clamp(at, 0.0, 1.0);
        if (d.min < 0.0 && std::fabs(at - 0.5) < 0.025)
            at = 0.5; // the middle is easy to find
        double v = d.min + at * (d.max - d.min);
        const int range = choice(plugin_.value(pRange));
        if ((p == pDelay && plugin_.value(pDelaySync) > 0.5) || (p == pRate && plugin_.value(pRateSync) > 0.5))
            v = knobOf(stepOf(v, p == pDelay ? kDelaySteps : kRateSteps), p == pDelay ? kDelaySteps : kRateSteps);
        else if (p == pShift && range == kBeat)
            v = std::round(v * kCycles) / kCycles;
        else if (p == pShift && range == kNote)
            v = std::round(v * kNoteReach) / kNoteReach;
        plugin_.editFromScreen(static_cast<uint32_t>(p), v, g);
    };
    if (t.kind == Target::kKnob)
    {
        // The width of the control is half its range, and a list needs at least 24 pixels for each choice.
        const ParamInfo& d = kParamTable[t.param];
        const double range = d.max - d.min;
        const double each = (d.flags & CLAP_PARAM_IS_STEPPED) ? std::min(1.0 / 24.0, range * 0.5 / t.area.w) : range * 0.5 / t.area.w;
        plugin_.editFromScreen(static_cast<uint32_t>(t.param), std::clamp(startValue_ + (x - startX_) * each, d.min, d.max), g);
        return;
    }
    if (t.kind == Target::kFilter)
    {
        // The ends are all the way open.
        const double hertz = hertzAt(t.area, x);
        const double knob = t.param == pHighPass ? (x <= t.area.x + 3 ? 0.0 : highPassKnob(hertz)) : x >= t.area.x + t.area.w - 4 ? 1.0 : lowPassKnob(hertz);
        plugin_.editFromScreen(static_cast<uint32_t>(t.param), knob, g);
        return;
    }
    place(t.param, static_cast<double>(x - t.area.x) / std::max(1, t.area.w - 1));
    if (t.other >= 0)
        place(t.other, 1.0 - static_cast<double>(y - t.area.y) / std::max(1, t.area.h - 1));
}

void SpiralsScreen::endDrag()
{
    // Also when the page closes under the finger: no UP comes after that.
    if (dragging_)
    {
        plugin_.endScreenGesture(static_cast<uint32_t>(target_.param));
        if (target_.other >= 0)
            plugin_.endScreenGesture(static_cast<uint32_t>(target_.other));
    }
    dragging_ = down_ = false;
    target_ = {};
}

bool SpiralsScreen::touch(int32_t phase, int32_t x, int32_t y)
{
    using T = Target;
    if (phase == SIXTEEN_TOUCH_DOWN)
    {
        endDrag();
        target_ = hit(x, y);
        if (target_.kind == T::kNone)
            return false;
        down_ = true;
        startX_ = x;
        startY_ = y;
        if (target_.param >= 0)
            startValue_ = plugin_.value(static_cast<uint32_t>(target_.param));
        if (target_.kind == T::kPlace || target_.kind == T::kFilter)
        {
            dragging_ = true;
            slide(target_, x, y, phase);
        }
        return true;
    }
    if (! down_)
        return false;
    // A finger on a list may slip as far as on a button before that is a turn. A switch is only for tapping.
    if (target_.kind == T::kKnob && ! dragging_)
    {
        const ParamInfo& d = kParamTable[target_.param];
        const int slip = d.flags & CLAP_PARAM_IS_ENUM ? kSlop : 10;
        const bool toggle = (d.flags & CLAP_PARAM_IS_STEPPED) && d.max - d.min < 1.5;
        if (! toggle && std::abs(x - startX_) > slip)
        {
            // Discard only the slip distance, even if the host combined several moves.
            dragging_ = true;
            startX_ += x > startX_ ? slip : -slip;
            slide(target_, startX_, y, SIXTEEN_TOUCH_DOWN);
        }
    }
    if (dragging_)
        slide(target_, x, y, phase);
    else if (phase == SIXTEEN_TOUCH_UP && std::abs(x - startX_) <= kSlop && std::abs(y - startY_) <= kSlop)
        act(target_);
    if (phase == SIXTEEN_TOUCH_UP)
    {
        dragging_ = down_ = false;
        target_ = {};
    }
    return true;
}

// The big knob turns SHIFT, and a push sets it to nothing.
bool SpiralsScreen::selectorTurn(int32_t delta)
{
    const int range = choice(plugin_.value(pRange));
    const double each = range == kBeat ? 1.0 / kCycles : range == kNote ? 1.0 / kNoteReach : 0.02;
    if (delta == 0)
        return false;
    // Snap on the first detent exactly as on a single turn, then count the rest.
    const double now = plugin_.value(pShift), way = delta > 0 ? 1.0 : -1.0;
    double next = std::clamp((std::round(now / each + way) + (delta - way)) * each, -1.0, 1.0);
    if (std::fabs(next) < 1e-9)
        next = 0.0;
    if (next == now)
        return false;
    plugin_.editFromScreen(pShift, next, PluginBase::Gesture::Single);
    return true;
}

bool SpiralsScreen::selectorPush()
{
    if (plugin_.value(pShift) != 0.0)
        plugin_.editFromScreen(pShift, 0.0, PluginBase::Gesture::Single);
    return true;
}

// ---- The two versions of the extension --------------------------------------------------------------------------

namespace
{
SpiralsScreen& screenOf(const void* plugin) { return static_cast<Spirals*>(PluginBase::from(plugin))->screen(); }

bool preferredSize(const void*, uint16_t* w, uint16_t* h)
{
    *w = SIXTEEN_SCREEN_DEFAULT_WIDTH;
    *h = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
    return true;
}
void open2(const void* p, uint16_t w, uint16_t h) { screenOf(p).open(w, h); }
void close2(const void* p) { screenOf(p).close(); }
uint32_t render2(const void* p, const sixteen_screen_surface_t* s, bool full, sixteen_screen_rect_t* dirty, uint32_t most)
{
    if (! p || ! s || ! s->pixels || (most != 0 && ! dirty))
        return 0;
    Canvas c(s->pixels, s->width, s->height, s->stride);
    return screenOf(p).paint(c, full, dirty, most, s->now_ms);
}
bool touch2(const void* p, int32_t phase, int32_t x, int32_t y) { return screenOf(p).touch(phase, x, y); }
bool turn2(const void* p, int32_t delta) { return screenOf(p).selectorTurn(delta); }
bool push2(const void* p) { return screenOf(p).selectorPush(); }

void open1(const void* p) { screenOf(p).open(SIXTEEN_SCREEN_V1_WIDTH, SIXTEEN_SCREEN_V1_HEIGHT); }
bool render1(const void* p, const sixteen_screen_surface_v1_t* s, bool full)
{
    if (! p || ! s || ! s->pixels)
        return false;
    Canvas c(s->pixels, s->width, s->height, s->stride);
    sixteen_screen_rect_t dirty[SIXTEEN_SCREEN_MAX_DIRTY];
    return screenOf(p).paint(c, full, dirty, SIXTEEN_SCREEN_MAX_DIRTY, s->now_ms) > 0;
}
// The encoders follow the open tab.
bool knobs1(const void* p, uint32_t ids[SIXTEEN_SCREEN_V1_KNOB_COUNT], char tab[SIXTEEN_SCREEN_V1_TAB_NAME_SIZE])
{
    const RemotePage& page = kPageTable[screenOf(p).page()];
    std::copy_n(page.params, SIXTEEN_SCREEN_V1_KNOB_COUNT, ids);
    std::snprintf(tab, SIXTEEN_SCREEN_V1_TAB_NAME_SIZE, "%s", page.name);
    return true;
}
} // namespace

const sixteen_plugin_screen_t SpiralsScreen::kVersion2 = {
    sizeof(sixteen_plugin_screen_t), SIXTEEN_SCREEN_VERSION, preferredSize, open2, close2, render2, touch2, turn2, push2};
const sixteen_plugin_screen_v1_t SpiralsScreen::kVersion1 = {open1, close2, render1, touch2, turn2, push2, knobs1};

} // namespace spirals
