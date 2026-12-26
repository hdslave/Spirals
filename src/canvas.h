// SPDX-License-Identifier: MIT
//
// Drawing into the host's canvas: 32-bit 0xAARRGGBB pixels, rows `stride` pixels apart (SPEC 9, The plug-in's
// screen). Every call is clipped, first to the canvas and then to the clip rectangle, so a panel drawn with its own
// rectangle as the clip never touches a pixel outside it. That is what makes the dirty rectangles of version 2 honest.
#pragma once

#include <cstdint>

namespace spirals
{

struct Rect
{
    int x = 0, y = 0, w = 0, h = 0;
    bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    bool empty() const { return w <= 0 || h <= 0; }
    Rect intersect(const Rect& o) const;
    Rect unite(const Rect& o) const;
};

// A place on a circle, by turns clockwise from the top: `across` goes right, `up` goes up. The C library's sine is a slow
// call on the SP-16, and a picture needs hundreds. Within a millionth, up to a thousand turns either way.
struct Around
{
    explicit Around(float turns);
    float across, up;
};
// The logarithm to base 2 of a number above 0, within 0.00001.
float log2Of(float x);

class Canvas
{
  public:
    Canvas(uint32_t* pixels, int width, int height, int stride);
    int width() const { return w_; }
    int height() const { return h_; }
    void setClip(const Rect& r) { clip_ = r.intersect({0, 0, w_, h_}); }

    void fill(const Rect& r, uint32_t argb);
    // Any colour, by a fine pattern of the ones that a 16-bit screen has. So a slow fade has no steps on it.
    void shade(const Rect& r, uint32_t argb);
    // A line with round ends, and a dot. Both are smooth at the edge.
    void stroke(float x0, float y0, float x1, float y1, uint32_t argb, float weight);
    void dot(float x, float y, float radius, uint32_t argb) { stroke(x, y, x, y, argb, 2.0f * radius); }
    // The same for a thin piece of a curve: much quicker, with flat ends where the next piece begins.
    void thread(float x0, float y0, float x1, float y1, uint32_t argb, float weight);
    // Part of a circle, in turns clockwise from the top.
    void arc(float x, float y, float radius, float from, float to, uint32_t argb, float weight);
    // Light: full `strength` (0 .. 1) in the middle, nothing at `radius`. It adds to what is there.
    void glow(int x, int y, int radius, uint32_t argb, float strength);
    // Makes the corners of what was drawn in r round, by painting what is outside them.
    void corners(const Rect& r, int radius, uint32_t outside);
    // Cap height in pixels. Use the same metrics for fitting, centring and drawing.
    static int textWidth(const char* s, int height);
    void text(int x, int y, const char* s, int height, uint32_t argb);

  private:
    uint32_t* px_;
    int w_, h_, stride_;
    Rect clip_;
};

} // namespace spirals
