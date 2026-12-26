// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
//
// What the engine costs: one scene per run, 64 frames at a time, for tools/cost.sh to count instructions between
// bench_begin and bench_end. Prints a hash of the sound, to show whether a change altered it.
//   engine_bench SCENE    or, without one, the names of all scenes
#include "dsp/engine.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

extern "C" {
__attribute__((used, noinline)) void bench_begin() { __asm__ volatile("" ::: "memory"); }
__attribute__((used, noinline)) void bench_end() { __asm__ volatile("" ::: "memory"); }
}

using namespace spirals;

namespace
{
struct Scene
{
    const char* name;
    void (*set)(Controls&);
    void (*edit)(Controls&, int block);
};
void still(Controls&, int) {}
void moving(Controls& c)
{
    c.antiReflect = true;
    c.feedback = 0.7f;
    c.smear = 0.5f;
    c.lowPass = 0.7f;
    c.amount = 0.4f;
    c.rate = 0.4f;
    c.stereo = true;
}
const Scene kScenes[] = {
    {"echo", [](Controls& c) { c.feedback = 0.5f; }, still},
    {"echo-short", [](Controls& c) { c.feedback = 0.5f; c.delaySync = false; c.delay = 0.35f; }, still},
    {"shift", [](Controls& c) { c.feedback = 0.5f; c.shift = 0.4f; c.antiReflect = true; }, still},
    {"smear", [](Controls& c) { c.feedback = 0.5f; c.shift = 0.4f; c.smear = 0.6f; }, still},
    {"lfo-shift", [](Controls& c) { moving(c); c.target = kToShift; }, still},
    {"lfo-low-pass", [](Controls& c) { moving(c); c.target = kToLowPass; }, still},
    {"lfo-delay", [](Controls& c) { moving(c); c.target = kToDelay; }, still},
    {"knobs", [](Controls& c) { moving(c); c.target = kToDelay; },
     [](Controls& c, int b) {
         const float x = 0.5f + 0.004f * static_cast<float>(b % 100);
         c.delaySync = false;
         c.delay = x;
         c.smear = c.highPass = c.lowPass = x;
         c.feedback = x;
         c.mix = x;
     }},
};
} // namespace

int main(int argc, char** argv)
{
    const Scene* scene = nullptr;
    for (const Scene& s : kScenes)
        if (argc < 2)
            std::puts(s.name);
        else if (! std::strcmp(argv[1], s.name))
            scene = &s;
    if (argc < 2)
        return 0;
    if (! scene)
        return 2;
    std::unique_ptr<Engine> engine(new Engine);
    if (! engine->init(44100.0))
        return 1;
    scene->set(engine->controls);
    double phase[3] = {};
    static const double kStep[3] = {220.0 / 44100.0, 331.0 / 44100.0, 1207.0 / 44100.0};
    uint32_t hash = 2166136261u, seed = 1;
    constexpr int kWarm = 600, kMeasured = 1000;
    for (int b = 0; b < kWarm + kMeasured; ++b)
    {
        float l[64], r[64], x[64], y[64];
        for (int k = 0; k < 64; ++k)
        {
            float v[3];
            for (int i = 0; i < 3; ++i)
            {
                phase[i] += kStep[i];
                phase[i] -= phase[i] >= 1.0 ? 1.0 : 0.0;
                v[i] = static_cast<float>(4.0 * std::fabs(phase[i] - 0.5) - 1.0);
            }
            seed = seed * 1664525u + 1013904223u;
            const float n = 0.05f * static_cast<float>(static_cast<int32_t>(seed)) * (1.0f / 2147483648.0f);
            l[k] = 0.2f * (v[0] + v[1]) + n;
            r[k] = 0.2f * (v[0] + v[2]) - n;
        }
        scene->edit(engine->controls, b);
        if (b >= kWarm)
            bench_begin();
        engine->process(l, r, x, y, 64, {b * 64.0 * 2.0 / 44100.0, 2.0 / 44100.0, true});
        if (b >= kWarm)
            bench_end();
        uint32_t words[128];
        std::memcpy(words, x, sizeof x);
        std::memcpy(words + 64, y, sizeof y);
        for (uint32_t w : words)
            hash = (hash ^ w) * 16777619u;
    }
    std::printf("%s %08x\n", scene->name, hash);
    return 0;
}
