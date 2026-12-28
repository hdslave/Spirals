// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
#pragma once

#include "engine.h"

// Cortex-A9 specializations for a full tick. The matching portable
// loops in engine.cpp handle partial ticks and SPIRALS_NO_ASM builds.
// ARMv7 NEON VMLA and VMLS round the product separately.
#if defined(__arm__) && SPIRALS_NEON && ! defined(SPIRALS_NO_ASM)
#define SPIRALS_ARM_TICKS 1
namespace spirals::arm
{
static_assert(kTick == 16);

// Only all-positive-zero input can skip the dry gain and the
// sample-accurate wake search. Read both channels before writing.
SPIRALS_INLINE bool silentBlock(const float* left, const float* right, float* outL, float* outR)
{
    uint32_t bits;
    __asm__ volatile(
        "vmov.i32 q0, #0\n\t"
        ".irp src, %[l], %[r], %[l], %[r]\n\t"
        "vldmia \\src!, {d16-d31}\n\t"
        "vorr q1, q8, q9\n\t"
        "vorr q2, q10, q11\n\t"
        "vorr q3, q12, q13\n\t"
        "vorr q0, q0, q14\n\t"
        "vorr q1, q1, q2\n\t"
        "vorr q3, q3, q15\n\t"
        "vorr q0, q0, q1\n\t"
        "vorr q0, q0, q3\n\t"
        ".endr\n\t"
        "vorr d0, d0, d1\n\t"
        "vpmax.u32 d0, d0, d0\n\t"
        "vmov.32 %[bits], d0[0]\n\t"
        "cmp %[bits], #0\n\t"
        "bne 1f\n\t"
        // All eight vectors in the last load are known to be zero.
        ".rept 2\n\t"
        "vstmia %[a]!, {d16-d31}\n\t"
        "vstmia %[b]!, {d16-d31}\n\t"
        ".endr\n\t"
        "1:"
        : [bits] "=&r"(bits), [l] "+&r"(left), [r] "+&r"(right), [a] "+&r"(outL), [b] "+&r"(outR)
        :
        : "q0", "q1", "q2", "q3", "q8", "q9", "q10", "q11", "q12", "q13", "q14", "q15", "cc", "memory");
    return bits == 0;
}

// A full moving tick far from the write head needs only the regular
// kernels. Load the weights and slopes together and walk the
// interleaved delay once. Use the same pairwise sums as Place::one.
template <int Side>
SPIRALS_INLINE void readSide(const float* line, int size, int start, const float (*rows)[32],
                             int32_t place, int32_t step, int32_t more, float* out)
{
    // Express the ramp relative to the start of the tick.
    step -= 1 << 24;
    const float *row, *input;
    int groups = kTick / 4;
    // q0..3 are the first row, q4..7 its slopes. q8..9 and
    // q10..11 alternate between groups of four input frames.
    __asm__ volatile(
        "1:\n\t"
        ".rept 4\n\t"
        "ubfx %[row], %[place], #17, #7\n\t"
        "ubfx %[x], %[place], #0, #17\n\t"
        "add %[row], %[rows], %[row], lsl #7\n\t"
        "vdup.32 q12, %[x]\n\t"
        "subs %[x], %[start], %[place], asr #24\n\t"
        "it mi\n\t"
        "addmi %[x], %[x], %[size]\n\t"
        "vcvt.f32.s32 q12, q12, #17\n\t"
        "add %[x], %[line], %[x], lsl #3\n\t"
        "add %[place], %[place], %[step]\n\t"
        "add %[step], %[step], %[more]\n\t"
        "vldmia %[row], {d0-d15}\n\t"
        "vld2.32 {d16-d19}, [%[x]]!\n\t"
        "vmla.f32 q0, q4, q12\n\t"
        "vld2.32 {d20-d23}, [%[x]]!\n\t"
        "vmla.f32 q1, q5, q12\n\t"
        "vmla.f32 q2, q6, q12\n\t"
        "vmla.f32 q3, q7, q12\n\t"
        "vmul.f32 q0, q0, q%c[a]\n\t"
        "vld2.32 {d16-d19}, [%[x]]!\n\t"
        "vmla.f32 q0, q1, q%c[b]\n\t"
        "vld2.32 {d20-d23}, [%[x]]\n\t"
        "vmul.f32 q2, q2, q%c[a]\n\t"
        "vmla.f32 q2, q3, q%c[b]\n\t"
        "vadd.f32 q0, q0, q2\n\t"
        "vadd.f32 d0, d0, d1\n\t"
        "vpadd.f32 d0, d0, d0\n\t"
        "vst1.32 {d0[0]}, [%[out]], %[stride]\n\t"
        ".endr\n\t"
        "subs %[count], #1\n\t"
        "bne 1b"
        : [x] "=&r"(input), [row] "=&r"(row), [place] "+&r"(place), [step] "+&r"(step), [out] "+&r"(out), [count] "+&r"(groups)
        : [rows] "r"(rows), [start] "r"(start), [line] "r"(line), [size] "r"(size), [more] "r"(more), [stride] "r"(8),
          [a] "i"(8 + Side), [b] "i"(10 + Side)
        : "q0", "q1", "q2", "q3", "q4", "q5", "q6", "q7", "q8", "q9", "q10", "q11", "q12", "cc", "memory");
}

// One stage of the smear for one channel. The four offsets in
// distance are measured from the shortest delay in each group.
// In q3 a set lane selects the earlier of two neighbouring pairs.
SPIRALS_INLINE void smearStage(F4 (&x)[4], const F4 (&g)[4], float* ring, int write, int wrap,
                               int back, int glide, int32x4_t distance)
{
    // Keep four inputs and gains live across the entire stage.
    // Measure back relative to the start of the tick.
    float* dest = ring + write;
    const float* source;
    const int stride = 4 * glide - (4 << 16);
    const uint32x4_t mask = vdupq_n_u32(0xffff);
#define SPIRALS_GROUP(N) \
    "sub %[src], %[at], %[back], asr #16\n\t" \
    "vdup.16 d6, %[back]\n\t" \
    "and %[src], %[src], %[wrap]\n\t" \
    "vaddw.u16 q4, %q[dist], d6\n\t" \
    "add %[src], %[ring], %[src], lsl #2\n\t" \
    "add %[back], %[back], %[stride]\n\t" \
    "vld1.32 {d0-d2}, [%[src]]\n\t" \
    "vcgt.u32 q3, q4, %q[mask]\n\t" \
    "vand q4, q4, %q[mask]\n\t" \
    "vext.32 q2, q0, q1, #1\n\t" \
    "vcvt.f32.u32 q4, q4, #16\n\t" \
    "vext.32 q1, q0, q1, #2\n\t" \
    "vbif q0, q2, q3\n\t" \
    "vbit q1, q2, q3\n\t" \
    "vsub.f32 q0, q0, q1\n\t" \
    "vmla.f32 q1, q0, q4\n\t" \
    "vmla.f32 %q[x" #N "], %q[g" #N "], q1\n\t" \
    "vst1.32 {%e[x" #N "],%f[x" #N "]}, [%[to]]!\n\t" \
    "vmls.f32 q1, %q[g" #N "], %q[x" #N "]\n\t" \
    "vmov %q[x" #N "], q1\n\t"
#define SPIRALS_FIXED(N) \
    "vmla.f32 %q[x" #N "], %q[g" #N "], q" #N "\n\t" \
    "vst1.32 {%e[x" #N "],%f[x" #N "]}, [%[to]]!\n\t" \
    "vmls.f32 q" #N ", %q[g" #N "], %q[x" #N "]\n\t" \
    "vmov %q[x" #N "], q" #N "\n\t"
    __asm__ volatile(
          "uxth %[src], %[back]\n\t"
          "orrs %[src], %[src], %[glide]\n\t"
          "beq 1f\n\t"
          SPIRALS_GROUP(0) SPIRALS_GROUP(1) SPIRALS_GROUP(2) SPIRALS_GROUP(3)
          "b 2f\n\t"
          "1:\n\t"
          "sub %[src], %[at], %[back], asr #16\n\t"
          "add %[src], %[src], #2\n\t"
          "and %[src], %[src], %[wrap]\n\t"
          "add %[src], %[ring], %[src], lsl #2\n\t"
          "vldmia %[src], {d0-d7}\n\t"
          SPIRALS_FIXED(0) SPIRALS_FIXED(1) SPIRALS_FIXED(2) SPIRALS_FIXED(3)
          "2:"
        : [x0] "+&w"(x[0].v), [x1] "+&w"(x[1].v), [x2] "+&w"(x[2].v), [x3] "+&w"(x[3].v),
          [src] "=&r"(source), [back] "+&r"(back), [to] "+&r"(dest)
        : [g0] "w"(g[0].v), [g1] "w"(g[1].v), [g2] "w"(g[2].v), [g3] "w"(g[3].v),
          [dist] "w"(distance), [mask] "w"(mask), [at] "r"(write - 2), [wrap] "r"(wrap),
          [ring] "r"(ring), [stride] "r"(stride), [glide] "r"(glide)
        : "q0", "q1", "q2", "q3", "q4", "cc", "memory");
#undef SPIRALS_GROUP
#undef SPIRALS_FIXED
}

SPIRALS_INLINE void copyGuard(float* now, int again)
{
    __asm__ volatile("vldmia %0, {d0-d7}\n\t"
                     "vstmia %1, {d0-d7}"
                     : : "r"(now), "r"(now + again) : "q0", "q1", "q2", "q3", "memory");
}

// Run the overlapping fifteen frames of the two filters. The caller
// handles the first high-pass and final low-pass separately.
SPIRALS_INLINE void filter(const float* in, float* out, const float (*ramps)[8], F4 open, F4 factors,
                           F4& s1, F4& s2, F4& t, F2& y)
{
    F4 x = join(y, y);
    const float* src = in + 2;
    float* dest = out;
    int groups = 5;
    __asm__ volatile(
        "vldmia %[ramp], {d0-d11}\n\t"
        "1:\n\t"
        ".rept 3\n\t"
        "vmov q10, q2\n\t"
        "vmov q11, q0\n\t"
        "vld1.32 {%e[x]}, [%[src]]!\n\t"
        "vmla.f32 q10, q3, %q[t]\n\t"
        "vmla.f32 q11, q1, %q[t]\n\t"
        "vmov q12, %q[s2]\n\t"
        "vsub.f32 q13, %q[x], %q[s2]\n\t"
        "vmla.f32 q12, q10, %q[s1]\n\t"
        "vmul.f32 q11, q11, %q[s1]\n\t"
        "vmla.f32 q11, q10, q13\n\t"
        "vmov q10, q4\n\t"
        "vmla.f32 q10, q5, %q[t]\n\t"
        "vadd.f32 %q[s1], %q[s1], q11\n\t"
        "vmla.f32 q12, q10, q13\n\t"
        "vmls.f32 %e[x], %e[k], %e[s1]\n\t"
        "vmov d20, %e[open]\n\t"
        "vmla.f32 d20, %f[open], %f[t]\n\t"
        "vadd.f32 %q[s2], %q[s2], q12\n\t"
        "vmov.f32 q13, #1.0\n\t"
        "vmul.f32 %f[s2], %f[s2], %f[k]\n\t"
        "vmls.f32 %e[x], %f[k], %e[s2]\n\t"
        "vsub.f32 %f[x], %f[x], %f[s2]\n\t"
        "vadd.f32 %q[t], %q[t], q13\n\t"
        "vmla.f32 %f[s2], %f[x], d20\n\t"
        "vmov %q[s1], q11\n\t"
        "vmov %f[x], %e[x]\n\t"
        "vst1.32 {%f[s2]}, [%[dst]]!\n\t"
        "vmov %q[s2], q12\n\t"
        ".endr\n\t"
        "subs %[groups], #1\n\t"
        "bne 1b"
        : [x] "+&w"(x.v), [s1] "+&w"(s1.v), [s2] "+&w"(s2.v), [t] "+&w"(t.v),
          [src] "+&r"(src), [dst] "+&r"(dest), [groups] "+&r"(groups)
        : [k] "w"(factors.v), [open] "w"(open.v), [ramp] "r"(ramps)
        : "q0", "q1", "q2", "q3", "q4", "q5", "q10", "q11", "q12", "q13", "cc", "memory");
    y = second(x);
}

template <bool Last, bool Late>
SPIRALS_INLINE void sections(float (*past)[4], const float* gains, const float* in, float* out)
{
    // Three staggered all-pass sections. Hold the whole
    // tick in q7..14 and reuse each input register for the next
    // output. Each diagonal uses three independent differences.
    float* state = past[0];
#define SPIRALS_DIAGONAL(N, X, A, A0, B, B0, C) \
    "vsub.f32 q1, q" #N ", q" #A "\n\t" \
    "vsub.f32 q2, q" #A ", q" #B "\n\t" \
    "vsub.f32 q3, q" #B ", q" #C "\n\t" \
    "vmls.f32 q" #X ", q1, d0[0]\n\t" \
    "vmls.f32 q" #A0 ", q2, d0[1]\n\t" \
    "vmls.f32 q" #B0 ", q3, d1[0]\n\t"
    __asm__ volatile(
        "vldmia %[past], {d24-d31}\n\t"
        "vld1.32 {d0}, [%[g]]\n\t"
        "vld1.32 {d1[0]}, [%[g3]]\n\t"
        "vmov q6, q12\n\t"
        "vmov q5, q13\n\t"
        "vmov q4, q14\n\t"
        "vldmia %[in], {d14-d29}\n\t"
        "vsub.f32 q1, q7, q5\n\t"
        "vmls.f32 q6, q1, d0[0]\n\t"
        "vsub.f32 q1, q8, q6\n\t"
        "vsub.f32 q2, q6, q4\n\t"
        "vmls.f32 q7, q1, d0[0]\n\t"
        "vmls.f32 q5, q2, d0[1]\n\t"
        SPIRALS_DIAGONAL( 9,  8,  7,  6,  5,  4, 15)
        SPIRALS_DIAGONAL(10,  9,  8,  7,  6,  5,  4)
        SPIRALS_DIAGONAL(11, 10,  9,  8,  7,  6,  5)
        SPIRALS_DIAGONAL(12, 11, 10,  9,  8,  7,  6)
        SPIRALS_DIAGONAL(13, 12, 11, 10,  9,  8,  7)
        SPIRALS_DIAGONAL(14, 13, 12, 11, 10,  9,  8)
        "vsub.f32 q2, q13, q11\n\t"
        "vsub.f32 q3, q11, q9\n\t"
        "vmls.f32 q12, q2, d0[1]\n\t"
        "vmls.f32 q10, q3, d1[0]\n\t"
        "vsub.f32 q3, q12, q10\n\t"
        "vmls.f32 q11, q3, d1[0]\n\t"
        "vst1.32 {d28-d29}, [%[past]]!\n\t"
        "vst1.32 {d26-d27}, [%[past]]!\n\t"
        "vst1.32 {d24-d25}, [%[past]]!\n\t"
        ".if %c[last]\n\t"
        "vst1.32 {d22-d23}, [%[past]]\n\t"
        ".endif\n\t"
        ".if %c[late]\n\t"
        "vext.32 q15, q15, q4, #2\n\t"
        "vext.32 q4, q4, q5, #2\n\t"
        "vext.32 q5, q5, q6, #2\n\t"
        "vext.32 q6, q6, q7, #2\n\t"
        "vext.32 q7, q7, q8, #2\n\t"
        "vext.32 q8, q8, q9, #2\n\t"
        "vext.32 q9, q9, q10, #2\n\t"
        "vext.32 q10, q10, q11, #2\n\t"
        "vst1.32 {d30-d31}, [%[out]]!\n\t"
        "vstmia %[out], {d8-d21}\n\t"
        ".else\n\t"
        "vstmia %[out], {d8-d23}\n\t"
        ".endif"
        : [past] "+&r"(state), [out] "+&r"(out)
        : [in] "r"(in), [g] "r"(gains), [g3] "r"(gains + 2), [last] "i"(Last), [late] "i"(Late)
        : "q0", "q1", "q2", "q3", "q4", "q5", "q6", "q7", "q8", "q9", "q10", "q11", "q12", "q13", "q14", "q15", "memory");
#undef SPIRALS_DIAGONAL
}

// Mix a tick while the feedback remains below the bend.
SPIRALS_INLINE void finish(const float* inL, const float* inR, const float* x, float* line, float* outL, float* outR,
                           const float* feedback, const float* dry, const float* wet, F4 t, F2 step, F2& direct, F4& loud, F4& heardMost)
{
    // The direct path is recursive. Keep both state and coefficient
    // in one register while the three ramps advance together.
    float* dest = line;
    const float* src = x;
    F4 state = join(direct, step);
    __asm__ volatile(
        "vldmia %[feedback], {d0-d3}\n\t"
        "vldmia %[dry], {d4-d7}\n\t"
        "vldmia %[wet], {d8-d11}\n\t"
        "vmov.f32 q9, #2.0\n\t"
        ".rept 8\n\t"
        "vld1.32 {d22}, [%[il]]!\n\t"
        "vld1.32 {d23}, [%[ir]]!\n\t"
        "vld1.32 {d24-d25}, [%[x]]!\n\t"
        "vmov q15, q0\n\t"
        "vtrn.32 d22, d23\n\t"
        "vmla.f32 q15, q1, %q[t]\n\t"
        "vsub.f32 d28, d24, %e[direct]\n\t"
        "vmov q13, q11\n\t"
        "vmla.f32 %e[direct], d28, %f[direct]\n\t"
        "vmla.f32 q13, q12, q15\n\t"
        "vmov q15, q2\n\t"
        "vmla.f32 q15, q3, %q[t]\n\t"
        "vsub.f32 d29, d25, %e[direct]\n\t"
        "vst1.32 {d26-d27}, [%[line]]!\n\t"
        "vmov q12, q4\n\t"
        "vmla.f32 %e[direct], d29, %f[direct]\n\t"
        "vmul.f32 q11, q11, q15\n\t"
        "vmla.f32 q12, q5, %q[t]\n\t"
        "vabs.f32 q13, q13\n\t"
        "vmla.f32 q11, q14, q12\n\t"
        "vabs.f32 q14, q14\n\t"
        "vmax.f32 %q[loud], %q[loud], q13\n\t"
        "vadd.f32 %q[t], %q[t], q9\n\t"
        "vmax.f32 %q[heard], %q[heard], q14\n\t"
        "vtrn.32 d22, d23\n\t"
        "vst1.32 {d22}, [%[ol]]!\n\t"
        "vst1.32 {d23}, [%[right]]!\n\t"
        ".endr\n\t"
        : [il] "+&r"(inL), [ir] "+&r"(inR), [ol] "+&r"(outL), [right] "+&r"(outR),
          [line] "+&r"(dest), [x] "+&r"(src), [direct] "+&w"(state.v), [t] "+&w"(t.v),
          [heard] "+&w"(heardMost.v), [loud] "+&w"(loud.v)
        : [feedback] "r"(feedback), [dry] "r"(dry), [wet] "r"(wet)
        : "q0", "q1", "q2", "q3", "q4", "q5", "q9", "q11", "q12", "q13", "q14", "q15", "memory");
    direct = first(state);
}
} // namespace spirals::arm
#else
#define SPIRALS_ARM_TICKS 0
#endif
