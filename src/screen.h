// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
//
// The plug-in's page: the range and the switches along the top, a pad with the delay time across and the shift up and
// down, a second pad that goes with the open tab, the six encoders of the tab, and the tabs.
#pragma once

#include "canvas.h"
#include "params.h"

#include <sixteen/screen-v1.h>
#include <sixteen/screen.h>

namespace spirals
{

class Spirals;

class SpiralsScreen
{
public:
    explicit SpiralsScreen(Spirals& plugin) : plugin_(plugin) {}
    void open(int width, int height);
    void close();
    // `now` is the host's clock in milliseconds, or 0 without one.
    uint32_t paint(Canvas& c, bool full, sixteen_screen_rect_t* dirty, uint32_t most, uint32_t now = 0);
    bool touch(int32_t phase, int32_t x, int32_t y);
    bool selectorTurn(int32_t delta);
    bool selectorPush();
    int page() const { return page_; }

    static const sixteen_plugin_screen_t kVersion2;
    static const sixteen_plugin_screen_v1_t kVersion1;

private:
    static constexpr int kSix = 6;
    enum Panel
    {
        kTop,
        kPad,
        kSide,
        kTabs,
        kName,
        kLamp,
        kFirstKnob,
        kPanels = kFirstKnob + kSix
    };
    // Everything the picture depends on. What a panel shows is compared with what it showed.
    struct Look
    {
        double v[kParams];
        int page, turn, lfo, level, tenths, note, tempo;
    };
    struct Target
    {
        enum Kind : uint8_t
        {
            kNone,
            kPlace,  // one or two parameters by place in the area
            kFilter, // a corner of the filter curve, by its frequency
            kKnob,   // one parameter, by how far the finger moves
            kChoose, // sets `param` to `value`
            kStep,   // turns `param` on or off
            kTab
        } kind = kNone;
        int param = -1, other = -1, value = 0;
        Rect area;
    };

    Look look() const;
    static bool movesLfo(const Look& a, const Look& b);
    bool differs(int panel, const Look& a, const Look& b) const;
    void draw(Canvas& c, int panel, const Look& v);
    void drawTop(Canvas& c, const Look& v);
    void drawPad(Canvas& c, const Look& v);
    void drawSpiral(Canvas& c, Rect r, const Look& v);
    void drawSidebands(Canvas& c, Rect r, const Look& v);
    void drawFilters(Canvas& c, Rect r, const Look& v);
    void drawLfo(Canvas& c, Rect r, const Look& v);
    void drawWave(Canvas& c, Rect pad, const Look& v, Rect only);
    void drawKnob(Canvas& c, int i, const Look& v);
    void drawTabs(Canvas& c);
    void drawName(Canvas& c);
    void drawLamp(Canvas& c, const Look& v);
    Target hit(int x, int y) const;
    Target hitSide(int x, int y) const;
    void act(const Target& t);
    void toggle(int param);
    void slide(const Target& t, int x, int y, int phase);
    void endDrag();

    Spirals& plugin_;
    int width_ = 0, height_ = 0;
    Rect rect_[kPanels];
    static_assert(kPanels <= SIXTEEN_SCREEN_MAX_DIRTY, "each panel is a rectangle of its own");
    bool valid_ = false;
    Look shown_ = {};
    int page_ = kPagePlay;
    float turn_ = 0.0f; // where the spiral is, in turns
    uint32_t clock_ = 0;

    // The finger
    Target target_;
    bool down_ = false, dragging_ = false;
    int startX_ = 0, startY_ = 0;
    double startValue_ = 0.0;
};

} // namespace spirals
