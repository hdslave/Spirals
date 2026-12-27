// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
//
// Two and four floats at a time: NEON where there is one (the unit, Apple silicon), plain loops elsewhere. An F2 is the left
// and the right channel of one frame, an F4 two frames after each other. Every operation is a separate multiply or add in
// both versions, so all builds agree to the last bit.
#pragma once

#include <cstdint>

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define SPIRALS_NEON 1
#else
#define SPIRALS_NEON 0
#endif

#define SPIRALS_INLINE inline __attribute__((always_inline))
#if defined(__clang__)
#define SPIRALS_UNROLL _Pragma("clang loop unroll_count(8)")
#else
#define SPIRALS_UNROLL _Pragma("GCC unroll 8")
#endif

namespace spirals
{

#if SPIRALS_NEON
struct F2
{
    float32x2_t v;
};
struct F4
{
    float32x4_t v;
};
SPIRALS_INLINE F2 both(float x) { return {vdup_n_f32(x)}; }
SPIRALS_INLINE F2 load2(const float* p) { return {vld1_f32(p)}; }
SPIRALS_INLINE void store2(float* p, F2 a) { vst1_f32(p, a.v); }
SPIRALS_INLINE F2 operator+(F2 a, F2 b) { return {vadd_f32(a.v, b.v)}; }
SPIRALS_INLINE F2 operator-(F2 a, F2 b) { return {vsub_f32(a.v, b.v)}; }
SPIRALS_INLINE F2 operator*(F2 a, F2 b) { return {vmul_f32(a.v, b.v)}; }
SPIRALS_INLINE F2 plus(F2 a, F2 b, F2 c) { return {vmla_f32(a.v, b.v, c.v)}; } // a + b * c, rounded twice
SPIRALS_INLINE F2 less(F2 a, F2 b, F2 c) { return {vmls_f32(a.v, b.v, c.v)}; } // a - b * c
SPIRALS_INLINE F2 lower(F2 a, F2 b) { return {vmin_f32(a.v, b.v)}; }
SPIRALS_INLINE F2 higher(F2 a, F2 b) { return {vmax_f32(a.v, b.v)}; }
SPIRALS_INLINE F2 size(F2 a) { return {vabs_f32(a.v)}; }
SPIRALS_INLINE F2 swapped(F2 a) { return {vrev64_f32(a.v)}; }
SPIRALS_INLINE F2 pair(const float* l, const float* r) { return {vld1_lane_f32(r, vld1_dup_f32(l), 1)}; } // from two places
SPIRALS_INLINE void unpair(F2 a, float* l, float* r)
{
    vst1_lane_f32(l, a.v, 0);
    vst1_lane_f32(r, a.v, 1);
}
SPIRALS_INLINE void storeFirst(float* p, F2 a) { vst1_lane_f32(p, a.v, 0); }

SPIRALS_INLINE F4 all(float x) { return {vdupq_n_f32(x)}; }
SPIRALS_INLINE F4 load4(const float* p) { return {vld1q_f32(p)}; }
SPIRALS_INLINE void store4(float* p, F4 a) { vst1q_f32(p, a.v); }
SPIRALS_INLINE F4 join(F2 a, F2 b) { return {vcombine_f32(a.v, b.v)}; }
SPIRALS_INLINE F2 first(F4 a) { return {vget_low_f32(a.v)}; }
SPIRALS_INLINE F2 second(F4 a) { return {vget_high_f32(a.v)}; }
SPIRALS_INLINE F4 operator+(F4 a, F4 b) { return {vaddq_f32(a.v, b.v)}; }
SPIRALS_INLINE F4 operator-(F4 a, F4 b) { return {vsubq_f32(a.v, b.v)}; }
SPIRALS_INLINE F4 operator*(F4 a, F4 b) { return {vmulq_f32(a.v, b.v)}; }
SPIRALS_INLINE F4 plus(F4 a, F4 b, F4 c) { return {vmlaq_f32(a.v, b.v, c.v)}; }
SPIRALS_INLINE F4 less(F4 a, F4 b, F4 c) { return {vmlsq_f32(a.v, b.v, c.v)}; }
SPIRALS_INLINE F4 lower(F4 a, F4 b) { return {vminq_f32(a.v, b.v)}; }
SPIRALS_INLINE F4 higher(F4 a, F4 b) { return {vmaxq_f32(a.v, b.v)}; }
SPIRALS_INLINE F4 size(F4 a) { return {vabsq_f32(a.v)}; }
SPIRALS_INLINE F4 swapped(F4 a) { return {vrev64q_f32(a.v)}; }                  // left and right
SPIRALS_INLINE F4 between(F4 a, F4 b) { return {vextq_f32(a.v, b.v, 2)}; }      // the second frame of a, the first of b
SPIRALS_INLINE F4 sides(F4 a, F4 b)                                             // the left of a, the right of b
{
    static constexpr uint32_t kLeft[4] = {0xffffffffu, 0, 0xffffffffu, 0};
    return {vbslq_f32(vld1q_u32(kLeft), a.v, b.v)};
}
SPIRALS_INLINE F2 sides(F2 a, F2 b) { return {vset_lane_f32(vget_lane_f32(b.v, 1), a.v, 1)}; }
SPIRALS_INLINE F4 twoFrames(const float* l, const float* r) // two frames from two channels
{
    const float32x2x2_t z = vzip_f32(vld1_f32(l), vld1_f32(r));
    return {vcombine_f32(z.val[0], z.val[1])};
}
SPIRALS_INLINE void channels(F4 a, float* l, float* r) // and back
{
    const float32x2x2_t z = vuzp_f32(vget_low_f32(a.v), vget_high_f32(a.v));
    vst1_f32(l, z.val[0]);
    vst1_f32(r, z.val[1]);
}
SPIRALS_INLINE void load44(const float* p, F4& l, F4& r) // four frames, each channel by itself
{
    const float32x4x2_t z = vld2q_f32(p);
    l = {z.val[0]};
    r = {z.val[1]};
}
SPIRALS_INLINE void store44(float* p, F4 l, F4 r)
{
    float32x4x2_t z;
    z.val[0] = l.v;
    z.val[1] = r.v;
    vst2q_f32(p, z);
}
SPIRALS_INLINE F2 sums(F4 a, F4 b) // of all four in a, and in b
{
    return {vpadd_f32(vadd_f32(vget_low_f32(a.v), vget_high_f32(a.v)), vadd_f32(vget_low_f32(b.v), vget_high_f32(b.v)))};
}
SPIRALS_INLINE float highest(F4 a)
{
    const float32x2_t m = vmax_f32(vget_low_f32(a.v), vget_high_f32(a.v));
    return vget_lane_f32(vpmax_f32(m, m), 0);
}

// With one lane of c for all.
template <int Lane> SPIRALS_INLINE F4 timesLane(F4 a, F2 c) { return {vmulq_lane_f32(a.v, c.v, Lane)}; }
template <int Lane> SPIRALS_INLINE F4 plusLane(F4 a, F4 b, F2 c) { return {vmlaq_lane_f32(a.v, b.v, c.v, Lane)}; }
template <int Lane> SPIRALS_INLINE F4 lessLane(F4 a, F4 b, F2 c) { return {vmlsq_lane_f32(a.v, b.v, c.v, Lane)}; }
SPIRALS_INLINE F4 part17(int32_t x) { return {vcvtq_n_f32_s32(vdupq_n_s32(x), 17)}; }        // x / 2^17, for 0 .. 2^17 - 1

// a -= x * k[0], b -= y * k[1], c -= z * m[0], for the differences x = p - q, y = q - r and z = r - s. The three have nothing
// to do with each other, and in this order none of them waits. Compilers tend to undo that, so on the unit it is spelled out.
SPIRALS_INLINE void three(F4& a, F4& b, F4& c, F4 p, F4 q, F4 r, F4 s, F2 k, F2 m)
{
#if defined(__arm__) && ! defined(SPIRALS_NO_ASM)
    float32x4_t x, y, z;
    __asm__("vsub.f32 %q[x], %q[p], %q[q]\n\t"
            "vsub.f32 %q[y], %q[q], %q[r]\n\t"
            "vsub.f32 %q[z], %q[r], %q[s]\n\t"
            "vmls.f32 %q[a], %q[x], %P[k][0]\n\t"
            "vmls.f32 %q[b], %q[y], %P[k][1]\n\t"
            "vmls.f32 %q[c], %q[z], %P[m][0]"
            : [a] "+w"(a.v), [b] "+w"(b.v), [c] "+w"(c.v), [x] "=&w"(x), [y] "=&w"(y), [z] "=&w"(z)
            : [p] "w"(p.v), [q] "w"(q.v), [r] "w"(r.v), [s] "w"(s.v), [k] "t"(k.v), [m] "t"(m.v));
#else
    a = lessLane<0>(a, p - q, k);
    b = lessLane<1>(b, q - r, k);
    c = lessLane<0>(c, r - s, m);
#endif
}

struct U4
{
    uint32x4_t v;
};
SPIRALS_INLINE F4 parts16(U4 x) { return {vcvtq_n_f32_s32(vreinterpretq_s32_u32(vandq_u32(x.v, vdupq_n_u32(0xffff))), 16)}; } // the low half of each, / 2^16
SPIRALS_INLINE void split(F4 a, F4 b, F4& even, F4& odd)
{
    const float32x4x2_t z = vuzpq_f32(a.v, b.v);
    even = {z.val[0]};
    odd = {z.val[1]};
}
SPIRALS_INLINE U4 quarterTurn() { return {vdupq_n_u32(1u << 30)}; }
SPIRALS_INLINE U4 angles(const uint32_t* p) { return {vld1q_u32(p)}; }
SPIRALS_INLINE U4 operator+(U4 a, U4 b) { return {vaddq_u32(a.v, b.v)}; }
// The sine of four angles, given in turns times 2^32.
SPIRALS_INLINE F4 sine(U4 angle)
{
    // Fold the circle at a quarter turn. The antipode has distance
    // 0x80000000, so keep the distance and subtraction unsigned.
    const uint32x4_t top = quarterTurn().v;
    const int32x4_t delta = vreinterpretq_s32_u32(vsubq_u32(angle.v, top));
    const uint32x4_t distance = vreinterpretq_u32_s32(vabsq_s32(delta));
    const int32x4_t folded = vreinterpretq_s32_u32(vsubq_u32(top, distance));
    const float32x4_t x = vcvtq_n_f32_s32(folded, 32), q = vmulq_f32(x, x);
    float32x4_t y = vmlaq_f32(vdupq_n_f32(-76.549782f), q, vdupq_n_f32(39.536701f));
    y = vmlaq_f32(vdupq_n_f32(81.601004f), q, y);
    y = vmlaq_f32(vdupq_n_f32(-41.341655f), q, y);
    y = vmlaq_f32(vdupq_n_f32(6.2831853f), q, y);
    return {vmulq_f32(x, y)};
}
#else
struct F2
{
    float v[2];
};
struct F4
{
    float v[4];
};
#define SPIRALS_LANES(type, count, expr)                                                                               \
    type r;                                                                                                            \
    for (int i = 0; i < count; ++i)                                                                                    \
        r.v[i] = expr;                                                                                                 \
    return r;
SPIRALS_INLINE F2 both(float x) { return {{x, x}}; }
SPIRALS_INLINE F2 load2(const float* p) { return {{p[0], p[1]}}; }
SPIRALS_INLINE void store2(float* p, F2 a) { p[0] = a.v[0], p[1] = a.v[1]; }
SPIRALS_INLINE F2 operator+(F2 a, F2 b) { SPIRALS_LANES(F2, 2, a.v[i] + b.v[i]) }
SPIRALS_INLINE F2 operator-(F2 a, F2 b) { SPIRALS_LANES(F2, 2, a.v[i] - b.v[i]) }
SPIRALS_INLINE F2 operator*(F2 a, F2 b) { SPIRALS_LANES(F2, 2, a.v[i] * b.v[i]) }
SPIRALS_INLINE F2 plus(F2 a, F2 b, F2 c) { return a + b * c; }
SPIRALS_INLINE F2 less(F2 a, F2 b, F2 c) { return a - b * c; }
SPIRALS_INLINE F2 lower(F2 a, F2 b) { SPIRALS_LANES(F2, 2, a.v[i] < b.v[i] ? a.v[i] : b.v[i]) }
SPIRALS_INLINE F2 higher(F2 a, F2 b) { SPIRALS_LANES(F2, 2, a.v[i] > b.v[i] ? a.v[i] : b.v[i]) }
SPIRALS_INLINE F2 size(F2 a) { SPIRALS_LANES(F2, 2, a.v[i] < 0.0f ? -a.v[i] : a.v[i]) }
SPIRALS_INLINE F2 swapped(F2 a) { return {{a.v[1], a.v[0]}}; }
SPIRALS_INLINE F2 pair(const float* l, const float* r) { return {{*l, *r}}; }
SPIRALS_INLINE void unpair(F2 a, float* l, float* r) { *l = a.v[0], *r = a.v[1]; }
SPIRALS_INLINE void storeFirst(float* p, F2 a) { *p = a.v[0]; }

SPIRALS_INLINE F4 all(float x) { return {{x, x, x, x}}; }
SPIRALS_INLINE F4 load4(const float* p) { return {{p[0], p[1], p[2], p[3]}}; }
SPIRALS_INLINE void store4(float* p, F4 a)
{
    for (int i = 0; i < 4; ++i)
        p[i] = a.v[i];
}
SPIRALS_INLINE F4 join(F2 a, F2 b) { return {{a.v[0], a.v[1], b.v[0], b.v[1]}}; }
SPIRALS_INLINE F2 first(F4 a) { return {{a.v[0], a.v[1]}}; }
SPIRALS_INLINE F2 second(F4 a) { return {{a.v[2], a.v[3]}}; }
SPIRALS_INLINE F4 operator+(F4 a, F4 b) { SPIRALS_LANES(F4, 4, a.v[i] + b.v[i]) }
SPIRALS_INLINE F4 operator-(F4 a, F4 b) { SPIRALS_LANES(F4, 4, a.v[i] - b.v[i]) }
SPIRALS_INLINE F4 operator*(F4 a, F4 b) { SPIRALS_LANES(F4, 4, a.v[i] * b.v[i]) }
SPIRALS_INLINE F4 plus(F4 a, F4 b, F4 c) { return a + b * c; }
SPIRALS_INLINE F4 less(F4 a, F4 b, F4 c) { return a - b * c; }
SPIRALS_INLINE F4 lower(F4 a, F4 b) { SPIRALS_LANES(F4, 4, a.v[i] < b.v[i] ? a.v[i] : b.v[i]) }
// What is not a number wins, as in the vector version.
SPIRALS_INLINE F4 higher(F4 a, F4 b) { SPIRALS_LANES(F4, 4, a.v[i] > b.v[i] || a.v[i] != a.v[i] ? a.v[i] : b.v[i]) }
SPIRALS_INLINE F4 size(F4 a) { SPIRALS_LANES(F4, 4, a.v[i] < 0.0f ? -a.v[i] : a.v[i]) }
SPIRALS_INLINE F4 swapped(F4 a) { return {{a.v[1], a.v[0], a.v[3], a.v[2]}}; }
SPIRALS_INLINE F4 between(F4 a, F4 b) { return {{a.v[2], a.v[3], b.v[0], b.v[1]}}; }
SPIRALS_INLINE F4 sides(F4 a, F4 b) { return {{a.v[0], b.v[1], a.v[2], b.v[3]}}; }
SPIRALS_INLINE F2 sides(F2 a, F2 b) { return {{a.v[0], b.v[1]}}; }
SPIRALS_INLINE F4 twoFrames(const float* l, const float* r) { return {{l[0], r[0], l[1], r[1]}}; }
SPIRALS_INLINE void channels(F4 a, float* l, float* r)
{
    l[0] = a.v[0], r[0] = a.v[1];
    l[1] = a.v[2], r[1] = a.v[3];
}
SPIRALS_INLINE void load44(const float* p, F4& l, F4& r)
{
    for (int i = 0; i < 4; ++i)
        l.v[i] = p[2 * i], r.v[i] = p[2 * i + 1];
}
SPIRALS_INLINE void store44(float* p, F4 l, F4 r)
{
    for (int i = 0; i < 4; ++i)
        p[2 * i] = l.v[i], p[2 * i + 1] = r.v[i];
}
SPIRALS_INLINE F2 sums(F4 a, F4 b) { return {{(a.v[0] + a.v[2]) + (a.v[1] + a.v[3]), (b.v[0] + b.v[2]) + (b.v[1] + b.v[3])}}; }
SPIRALS_INLINE float highest(F4 a)
{
    float most = a.v[0];
    for (int i = 1; i < 4; ++i)
        most = most > a.v[i] || most != most ? most : a.v[i];
    return most;
}

template <int Lane> SPIRALS_INLINE F4 timesLane(F4 a, F2 c) { return a * all(c.v[Lane]); }
template <int Lane> SPIRALS_INLINE F4 plusLane(F4 a, F4 b, F2 c) { return a + b * all(c.v[Lane]); }
template <int Lane> SPIRALS_INLINE F4 lessLane(F4 a, F4 b, F2 c) { return a - b * all(c.v[Lane]); }
SPIRALS_INLINE void three(F4& a, F4& b, F4& c, F4 p, F4 q, F4 r, F4 s, F2 k, F2 m)
{
    a = lessLane<0>(a, p - q, k);
    b = lessLane<1>(b, q - r, k);
    c = lessLane<0>(c, r - s, m);
}
SPIRALS_INLINE F4 part17(int32_t x) { return all(static_cast<float>(x) * (1.0f / 131072.0f)); }

struct U4
{
    uint32_t v[4];
};
SPIRALS_INLINE U4 quarterTurn() { return {{1u << 30, 1u << 30, 1u << 30, 1u << 30}}; }
SPIRALS_INLINE U4 angles(const uint32_t* p) { return {{p[0], p[1], p[2], p[3]}}; }
SPIRALS_INLINE U4 operator+(U4 a, U4 b) { SPIRALS_LANES(U4, 4, a.v[i] + b.v[i]) }
SPIRALS_INLINE F4 parts16(U4 x) { SPIRALS_LANES(F4, 4, static_cast<float>(x.v[i] & 0xffff) * (1.0f / 65536.0f)) }
SPIRALS_INLINE void split(F4 a, F4 b, F4& even, F4& odd)
{
    even = {{a.v[0], a.v[2], b.v[0], b.v[2]}};
    odd = {{a.v[1], a.v[3], b.v[1], b.v[3]}};
}
SPIRALS_INLINE F4 sine(U4 angle)
{
    F4 r;
    for (int i = 0; i < 4; ++i)
    {
        const uint32_t a = angle.v[i];
        const bool left = ((a ^ (a << 1)) >> 31) != 0;
        const float x = static_cast<float>(static_cast<int32_t>(left ? 0x80000000u - a : a)) * (1.0f / 4294967296.0f), q = x * x;
        r.v[i] = x * (6.2831853f + q * (-41.341655f + q * (81.601004f + q * (-76.549782f + q * 39.536701f))));
    }
    return r;
}
#undef SPIRALS_LANES
#endif

} // namespace spirals
