// SPDX-License-Identifier: MIT
#include "canvas.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace spirals
{

namespace
{
uint32_t blend(uint32_t under, uint32_t over, uint32_t a) // a: 0 .. 256
{
    const auto channel = [=](uint32_t mask) { return (((over & mask) * a + (under & mask) * (256 - a)) >> 8) & mask; };
    return 0xff000000 | channel(0xff00ff) | channel(0xff00);
}
} // namespace

Around::Around(float turns)
{
    // From the nearest quarter turn, no more than an eighth away
    const int quarter = static_cast<int>(4.0f * turns + (turns < 0.0f ? -0.5f : 0.5f));
    const float x = 6.2831853f * (turns - 0.25f * static_cast<float>(quarter)), q = x * x;
    const float s = x * (1.0f + q * (-0.16666667f + q * (0.0083333310f - q * 0.00019840874f)));
    const float c = 1.0f + q * (-0.5f + q * (0.041666642f + q * (-0.0013888397f + q * 0.000024760495f)));
    switch (quarter & 3)
    {
    case 0: across = s, up = c; break;
    case 1: across = c, up = -s; break;
    case 2: across = -s, up = -c; break;
    default: across = -c, up = s; break;
    }
}

float log2Of(float x)
{
    int32_t bits;
    std::memcpy(&bits, &x, sizeof bits);
    const int whole = ((bits - 0x3f3504f3) >> 23); // so that what is left is within half an octave of 1
    bits -= whole * (1 << 23);
    float m;
    std::memcpy(&m, &bits, sizeof m);
    const float t = (m - 1.0f) / (m + 1.0f), q = t * t;
    return static_cast<float>(whole) + t * (2.8853900f + q * (0.96179669f + q * 0.57707802f));
}

Rect Rect::intersect(const Rect& o) const
{
    const int x0 = std::max(x, o.x), y0 = std::max(y, o.y);
    const int x1 = std::min(x + w, o.x + o.w), y1 = std::min(y + h, o.y + o.h);
    return x1 > x0 && y1 > y0 ? Rect{x0, y0, x1 - x0, y1 - y0} : Rect{};
}

Rect Rect::unite(const Rect& o) const
{
    if (empty())
        return o;
    if (o.empty())
        return *this;
    const int x0 = std::min(x, o.x), y0 = std::min(y, o.y);
    const int x1 = std::max(x + w, o.x + o.w), y1 = std::max(y + h, o.y + o.h);
    return {x0, y0, x1 - x0, y1 - y0};
}

Canvas::Canvas(uint32_t* pixels, int width, int height, int stride)
    : px_(pixels), w_(width), h_(height), stride_(stride), clip_{0, 0, width, height}
{
}

void Canvas::fill(const Rect& r, uint32_t c)
{
    const Rect a = r.intersect(clip_);
#if defined(__ARM_NEON)
    if (a.empty())
        return;
    // The screen API guarantees pixel alignment, but pitch may include padding.
    const auto colour = vdupq_n_u32(c);
    for (int y = a.y; y < a.y + a.h; ++y)
    {
        uint32_t* out = px_ + y * stride_ + a.x;
        int left = a.w;
        for (; left >= 16; left -= 16, out += 16)
        {
            vst1q_u32(out, colour);
            vst1q_u32(out + 4, colour);
            vst1q_u32(out + 8, colour);
            vst1q_u32(out + 12, colour);
        }
        for (; left >= 4; left -= 4, out += 4)
            vst1q_u32(out, colour);
        if (left & 2)
        {
            out[0] = out[1] = c;
            out += 2;
        }
        if (left & 1)
            *out = c;
    }
#else
    for (int y = a.y; y < a.y + a.h; ++y)
        std::fill_n(px_ + y * stride_ + a.x, a.w, c);
#endif
}

void Canvas::shade(const Rect& r, uint32_t c)
{
    static constexpr uint8_t kOrder[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    const Rect a = r.intersect(clip_);
    for (int y = a.y; y < a.y + a.h; ++y)
    {
        uint32_t four[4];
        for (int i = 0; i < 4; ++i)
        {
            const uint32_t up = 2048 + 4096u * kOrder[y & 3][(a.x + i) & 3];
            const uint32_t red = (((c >> 16) & 255) * (31 * 257) + up) >> 16, green = (((c >> 8) & 255) * (63 * 257) + up) >> 16;
            const uint32_t blue = ((c & 255) * (31 * 257) + up) >> 16;
            four[i] = 0xff000000 | (red << 3 | red >> 2) << 16 | (green << 2 | green >> 4) << 8 | (blue << 3 | blue >> 2);
        }
        uint32_t* const out = px_ + y * stride_ + a.x;
        int x = 0;
#if defined(__ARM_NEON)
        const auto all = vld1q_u32(four);
        for (; x + 16 <= a.w; x += 16)
            for (int k = 0; k < 16; k += 4)
                vst1q_u32(out + x + k, all);
#endif
        for (; x < a.w; ++x)
            out[x] = four[x & 3];
    }
}

// A stroke between any two places, with round ends. The squared distance gives one pixel of soft edge.
void Canvas::stroke(float x0, float y0, float x1, float y1, uint32_t ink, float weight)
{
    const float outer = 0.5f * (weight + 1), edge = outer * outer;
    const float dx = x1 - x0, dy = y1 - y0;
    const float inv = 1.0f / std::max(0.0001f, dx * dx + dy * dy);
    const int xMin = std::max(clip_.x, int(std::min(x0, x1) - outer));
    const int yMin = std::max(clip_.y, int(std::min(y0, y1) - outer));
    const int xMax = std::min(clip_.x + clip_.w, int(std::max(x0, x1) + outer) + 1);
    const int yMax = std::min(clip_.y + clip_.h, int(std::max(y0, y1) + outer) + 1);
    const float slope = 256 / weight;
    // How far the stroke reaches to the left and right of its middle line, for each row, if it is not nearly level.
    const bool leans = std::fabs(dy) > 0.5f, dot = dx == 0.0f && dy == 0.0f;
    const float lean = leans ? dx / dy : 0.0f, reach = leans ? outer * std::sqrt(1.0f + lean * lean) + 0.01f : 0.0f;
#if defined(__ARM_NEON)
    // Four pixels at a time, in the same steps as the plain version below, so both draw the same.
    const uint32x4_t opaque = vdupq_n_u32(0xff000000);
    const float32x4_t zero = vdupq_n_f32(0.f), one = vdupq_n_f32(1.f);
    const float32x4_t delta = {0.f, 1.f, 2.f, 3.f};
#endif
    for (int y = yMin; y < yMax; ++y)
    {
        int x = xMin, end = xMax;
        if (leans || dot)
        {
            const float down = static_cast<float>(y) - y0, half = leans ? reach : std::sqrt(std::max(edge - down * down, 0.0f)) + 0.01f;
            const float middle = x0 + down * lean;
            x = std::max(x, static_cast<int>(middle - half));
            end = std::min(end, static_cast<int>(middle + half) + 1);
        }
#if defined(__ARM_NEON)
        const auto py = vdupq_n_f32(y - y0);
        // The last four may go beyond the stroke, where they change nothing, but not beyond the clip.
        for (; x < end && x + 4 <= clip_.x + clip_.w; x += 4)
        {
            const auto px = vsubq_f32(vaddq_f32(vdupq_n_f32(float(x)), delta), vdupq_n_f32(x0));
            const auto dot = vaddq_f32(vmulq_n_f32(px, dx), vmulq_n_f32(py, dy));
            const auto t = vmaxq_f32(zero, vminq_f32(one, vmulq_n_f32(dot, inv)));
            const auto u = vsubq_f32(px, vmulq_n_f32(t, dx));
            const auto v = vsubq_f32(py, vmulq_n_f32(t, dy));
            const auto remaining = vsubq_f32(vdupq_n_f32(edge), vmulq_f32(u, u));
            const auto coverage = vsubq_f32(remaining, vmulq_f32(v, v));
            // Above 0, as whole numbers: GCC takes a comparison of floats apart into single lanes.
            const auto mask = vcgtq_s32(vreinterpretq_s32_f32(coverage), vdupq_n_s32(0));
            const auto a = vminq_u32(vdupq_n_u32(256), vcvtq_u32_f32(vmulq_n_f32(vmaxq_f32(coverage, zero), slope)));
            uint32_t* out = px_ + y * stride_ + x;
            const auto dest = vld1q_u32(out);
            auto channel = [&](uint32_t bits) {
                const auto part = vandq_u32(dest, vdupq_n_u32(bits));
                const auto diff = vsubq_u32(vdupq_n_u32(ink & bits), part);
                const auto sum = vmlaq_u32(vshlq_n_u32(part, 8), diff, a);
                return vandq_u32(vshrq_n_u32(sum, 8), vdupq_n_u32(bits));
            };
            const auto rgb = vorrq_u32(channel(0xff00ff), channel(0xff00));
            vst1q_u32(out, vbslq_u32(mask, vorrq_u32(opaque, rgb), dest));
        }
#endif
        for (; x < end; ++x)
        {
            const float t = std::clamp(((x - x0) * dx + (y - y0) * dy) * inv, 0.f, 1.f);
            const float u = (x - x0) - t * dx, v = (y - y0) - t * dy;
            const float coverage = edge - u * u - v * v;
            if (coverage <= 0)
                continue;
            auto& pixel = px_[y * stride_ + x];
            const unsigned a = std::min(256u, unsigned(coverage * slope));
            auto channel = [&](unsigned mask) {
                return (((ink & mask) * a + (pixel & mask) * (256 - a)) >> 8) & mask;
            };
            pixel = 0xff000000 | channel(0xff00ff) | channel(0xff00);
        }
    }
}

void Canvas::thread(float x0, float y0, float x1, float y1, uint32_t ink, float weight)
{
    // One step for each column, or for each row where the piece is steep: a few pixels across it.
    const bool steep = std::fabs(y1 - y0) > std::fabs(x1 - x0);
    if (steep)
    {
        std::swap(x0, y0);
        std::swap(x1, y1);
    }
    if (x1 < x0)
    {
        std::swap(x0, x1);
        std::swap(y0, y1);
    }
    const float slope = (y1 - y0) / std::max(x1 - x0, 0.0001f), across = 1.0f / std::sqrt(1.0f + slope * slope);
    const float outer = 0.5f * weight + 0.5f, reach = outer / across;
    const int low = steep ? clip_.x : clip_.y, high = low + (steep ? clip_.w : clip_.h);
    // Near 45 degrees the next piece may go by rows where this one goes by columns: one more, so no pixel is left out.
    const int more = std::fabs(slope) > 0.7f ? 1 : 0;
    const int first = std::max(static_cast<int>(x0 + 0.5f) - more, steep ? clip_.y : clip_.x);
    const int end = std::min(static_cast<int>(x1 + 0.5f) + more, steep ? clip_.y + clip_.h : clip_.x + clip_.w); // where the next begins
    const int next = steep ? 1 : stride_;
    const float each = 256.0f * across, full = 256.0f * outer;
    for (int i = first; i < end; ++i)
    {
        const float middle = y0 + (static_cast<float>(i) - x0) * slope;
        const int from = std::max(static_cast<int>(middle - reach) + 1, low), to = std::min(static_cast<int>(middle + reach), high - 1);
        uint32_t* out = steep ? px_ + i * stride_ + from : px_ + from * stride_ + i;
        for (int j = from; j <= to; ++j, out += next)
        {
            const int a = std::min(static_cast<int>(full - std::fabs(static_cast<float>(j) - middle) * each), 256);
            if (a > 0)
                *out = blend(*out, ink, static_cast<uint32_t>(a));
        }
    }
}

void Canvas::arc(float x, float y, float radius, float from, float to, uint32_t ink, float weight)
{
    // Chords that stay within a quarter of a pixel of the circle.
    const float sweep = 6.2831853f * (to - from), each = 2.0f * std::sqrt(0.5f / std::max(radius, 1.0f));
    const int n = std::max(1, static_cast<int>(std::fabs(sweep) / each) + 1);
    const Around step((to - from) / static_cast<float>(n)), start(from);
    const float c = step.up, s = step.across;
    float u = radius * start.across, v = -radius * start.up;
    for (int i = 0; i < n; ++i)
    {
        const float next = u * c - v * s;
        const float down = v * c + u * s;
        stroke(x + u, y + v, x + next, y + down, ink, weight);
        u = next;
        v = down;
    }
}

void Canvas::glow(int x, int y, int radius, uint32_t ink, float strength)
{
    const Rect r = Rect{x - radius, y - radius, 2 * radius + 1, 2 * radius + 1}.intersect(clip_);
    const int edge = radius * radius, scale = (256 << 16) / std::max(edge, 1);
    const auto most = static_cast<uint32_t>(std::clamp(strength, 0.0f, 1.0f) * 256.0f);
    for (int j = r.y; j < r.y + r.h; ++j)
    {
        const int left = edge - (j - y) * (j - y);
        uint32_t* const row = px_ + j * stride_ + r.x;
        const int from = r.x - x;
        int i = 0;
#if defined(__ARM_NEON)
        // The same steps, four pixels at a time.
        const int32x4_t zero = vdupq_n_s32(0), one = {0, 1, 2, 3};
        const uint32x4_t odd = vdupq_n_u32(0xff00ff), even = vdupq_n_u32(0xff00), opaque = vdupq_n_u32(0xff000000);
        const auto part = [&](uint32x4_t under, uint32x4_t bits, uint32x4_t a) {
            const auto sum = vmlaq_u32(vmulq_u32(vandq_u32(vdupq_n_u32(ink), bits), a), vandq_u32(under, bits), vsubq_u32(vdupq_n_u32(256), a));
            return vandq_u32(vshrq_n_u32(sum, 8), bits);
        };
        for (; i + 4 <= r.w; i += 4)
        {
            const auto dx = vaddq_s32(vdupq_n_s32(from + i), one);
            const auto near = vreinterpretq_u32_s32(vshrq_n_s32(vmulq_n_s32(vmaxq_s32(vmlsq_s32(vdupq_n_s32(left), dx, dx), zero), scale), 16));
            const auto a = vshrq_n_u32(vmulq_n_u32(vshrq_n_u32(vmulq_u32(near, near), 8), most), 8);
            const auto under = vld1q_u32(row + i);
            vst1q_u32(row + i, vorrq_u32(opaque, vorrq_u32(part(under, odd, a), part(under, even, a))));
        }
#endif
        for (; i < r.w; ++i)
        {
            const auto near = static_cast<uint32_t>((std::max(left - (from + i) * (from + i), 0) * scale) >> 16);
            row[i] = blend(row[i], ink, ((near * near) >> 8) * most >> 8);
        }
    }
}

void Canvas::corners(const Rect& r, int radius, uint32_t outside)
{
    const float middle = static_cast<float>(radius) - 0.5f;
    for (int j = 0; j < radius; ++j)
        for (int i = 0; i < radius; ++i)
        {
            const float dx = middle - static_cast<float>(i), dy = middle - static_cast<float>(j);
            const float over = std::sqrt(dx * dx + dy * dy) - static_cast<float>(radius) + 0.5f;
            if (over <= 0.0f)
                break; // the rest of the row is inside
            const auto a = static_cast<uint32_t>(std::min(over, 1.0f) * 256.0f);
            for (const int x : {r.x + i, r.x + r.w - 1 - i})
                for (const int y : {r.y + j, r.y + r.h - 1 - j})
                    if (clip_.contains(x, y))
                    {
                        uint32_t& pixel = px_[y * stride_ + x];
                        pixel = blend(pixel, outside, a);
                    }
        }
}

namespace
{
#include "panel_assets.inc"

const Glyph& glyph(char ch, int h)
{
    if (ch >= 'a' && ch <= 'z')
        return lettering[h - 7]['Z' - ' ' + 1 + ch - 'a'];
    return lettering[h - 7][(ch >= ' ' && ch <= 'Z' ? ch : '?') - ' '];
}

int tracking(int h, char next) { return h <= 9 || (h <= 13 && next >= 'a' && next <= 'z') ? 1 : 2; }
} // namespace

int Canvas::textWidth(const char* s, int height)
{
    const int h = std::clamp(height, 7, 16);
    int width = 0;
    for (; *s; ++s)
        width += glyph(*s, h).width + (s[1] ? tracking(h, s[1]) : 0);
    return width;
}

void Canvas::text(int x, int y, const char* s, int height, uint32_t ink)
{
    const int h = std::clamp(height, 7, 16);
    for (; *s; ++s)
    {
        const Glyph& g = glyph(*s, h);
        const auto r = Rect{x, y, g.width, g.rows}.intersect(clip_);
        for (int j = r.y; j < r.y + r.h; ++j)
        {
            int k = (j - y) * g.width + r.x - x;
            auto* row = px_ + j * stride_;
            for (int i = r.x; i < r.x + r.w; ++i, ++k)
            {
                const unsigned two = coverage[g.offset + k / 2] >> (4 * (k & 1)), a = two & 15;
                if (two == 0 && (k & 1) == 0) // most of a letter is empty: over both at once
                {
                    ++i;
                    ++k;
                    continue;
                }
                if (a == 0)
                    continue;
                if (a == 15)
                {
                    row[i] = ink;
                    continue;
                }
                const unsigned t = a * 17;
                auto channel = [&](unsigned mask) {
                    return (((ink & mask) * t + (row[i] & mask) * (256 - t)) >> 8) & mask;
                };
                row[i] = 0xff000000 | channel(0xff00ff) | channel(0xff00);
            }
        }
        x += g.width + tracking(h, s[1]);
    }
}

} // namespace spirals
