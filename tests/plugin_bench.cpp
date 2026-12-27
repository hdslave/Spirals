// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
//
// The whole plug-in under tools/cost.sh, which counts the instructions between bench_begin and bench_end: each preset for
// 64 frames, the first block after a rest, a silent track, everything moving at once, the panel, and what loading takes.
//   plugin-bench          names the scenes
//   plugin-bench SCENE    runs one
#include "canvas.h"
#include "spirals.h"
#include "plugins.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern "C" __attribute__((used, noinline)) void bench_begin() { __asm__ volatile("" : : : "memory"); }
extern "C" __attribute__((used, noinline)) void bench_end() { __asm__ volatile("" : : : "memory"); }

namespace
{
using namespace spirals;

#ifdef SPIRALS_BENCH_FROM_START
constexpr int kSkip = 0;
#else
constexpr int kSkip = 1100;
#endif

const char* const kPresetScenes[] = {
    "plain-echo", "side-to-side", "soft-tape", "smoke-rings", "slow-climb", "sinking-ship", "ladder", "forever-up", "forever-down", "two-ways",
    "slow-ensemble", "barber-up", "barber-down", "turning-phase", "steel-plate", "rising-room", "cellar", "tuned-cloud", "bell-metal", "ring",
    "lost-station", "beat-tremolo", "throwing-dice", "opening-door", "pulled-tape"};
const char* const kOther[] = {"wake", "asleep", "asleep-turned", "storm", "paint-full", "paint-moving", "paint-rings", "paint-lfo", "load"};

const void* noExtension(const clap_host_t*, const char*) { return nullptr; }
void nothing(const clap_host_t*) {}
const clap_host_t kHost = {CLAP_VERSION_INIT, nullptr, "bench", "", "", "1", noExtension, nothing, nothing, nothing};

const clap_plugin_t* plugin = nullptr;
int64_t now = 0;
uint32_t noise = 1, hash = 2166136261u;
union Event
{
    clap_event_header_t header;
    clap_event_note_t note;
    clap_event_param_value_t value;
};
std::vector<Event> events; // for the next block

void set(Param p, double v)
{
    Event e{};
    e.value.header = {sizeof(clap_event_param_value_t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
    e.value.param_id = idOf(p);
    e.value.note_id = -1;
    e.value.port_index = e.value.channel = e.value.key = -1;
    e.value.value = v;
    events.push_back(e);
}

void block(bool measured, bool silent = false)
{
    alignas(16) float in[2][64], out[2][64];
    for (int i = 0; i < 64; ++i)
    {
        noise ^= noise << 13;
        noise ^= noise >> 17;
        noise ^= noise << 5;
        const double t = static_cast<double>(now + i) / 44100.0, beat = std::fmod(t, 0.5);
        const double x = 0.4 * std::exp(-beat * 9.0) * std::sin(2.0 * 3.14159265 * 90.0 * beat) + 0.1 * std::sin(2.0 * 3.14159265 * 330.0 * t) +
                         0.05 * static_cast<double>(static_cast<int32_t>(noise)) / 2147483648.0;
        in[0][i] = silent ? 0.0f : static_cast<float>(x);
        in[1][i] = silent ? 0.0f : static_cast<float>(x * 0.8);
    }
    float *ip[2] = {in[0], in[1]}, *op[2] = {out[0], out[1]};
    clap_audio_buffer_t ib{}, ob{};
    ib.data32 = ip;
    ob.data32 = op;
    ib.channel_count = ob.channel_count = 2;
    clap_event_transport_t t{};
    t.header = {sizeof t, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0};
    t.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_IS_PLAYING;
    t.tempo = 120.0;
    t.song_pos_beats = static_cast<clap_beattime>(static_cast<double>(now) / 22050.0 * CLAP_BEATTIME_FACTOR);
    const clap_input_events_t ie = {nullptr, [](const clap_input_events_t*) { return static_cast<uint32_t>(events.size()); },
                                    [](const clap_input_events_t*, uint32_t i) -> const clap_event_header_t* { return &events[i].header; }};
    const clap_output_events_t oe = {nullptr, [](const clap_output_events_t*, const clap_event_header_t*) { return true; }};
    clap_process_t p{};
    p.steady_time = now;
    p.frames_count = 64;
    p.transport = &t;
    p.audio_inputs = &ib;
    p.audio_outputs = &ob;
    p.audio_inputs_count = p.audio_outputs_count = 1;
    p.in_events = &ie;
    p.out_events = &oe;
    if (measured)
        bench_begin();
    plugin->process(plugin, &p);
    if (measured)
        bench_end();
    now += 64;
    events.clear();
    for (const auto& channel : out)
        for (float v : channel)
        {
            uint32_t w;
            std::memcpy(&w, &v, sizeof w);
            hash = (hash ^ w) * 16777619u;
        }
}
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        for (const char* s : kPresetScenes)
            std::puts(s);
        for (const char* s : kOther)
            std::puts(s);
        return 0;
    }
#if defined(__arm__)
    uint32_t mode;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(mode));
    __asm__ volatile("vmsr fpscr, %0" : : "r"(mode | (1u << 24)));
#endif
    const std::string scene = argv[1];
    plugin = createPlugin(&kHost);
    plugin->init(plugin);
    Spirals& w = *static_cast<Spirals*>(PluginBase::from(plugin));
    const bool preset = w.loadPreset(scene.c_str());
    if (scene == "load")
        bench_begin();
    plugin->activate(plugin, 44100.0, 1, 64);
    if (scene == "load")
        bench_end();
    plugin->start_processing(plugin);
    if (preset)
    {
        for (int i = 0; i < 2100; ++i)
            block(i >= kSkip);
    }
    else if (scene == "wake")
    {
        set(pFeedback, 0.2);
        for (int n = 0; n < 12; ++n)
        {
            for (int i = 0; i < 100; ++i)
                block(i == 0);
            for (int i = 0; i < 4000; ++i)
                block(false, true);
        }
    }
    else if (scene == "asleep" || scene == "asleep-turned")
    {
        // A silent track, and the same while the song turns eight of its knobs
        for (int i = 0; i < 2200; ++i)
        {
            if (scene == "asleep-turned" && i >= 1000)
                for (const Param p : {pShift, pDelay, pSmear, pPhase, pFeedback, pMix, pRate, pAmount})
                    set(p, 0.2 + 0.0005 * (i - 1000));
            block(i >= 1200, true);
        }
    }
    else if (scene == "storm")
    {
        // Every knob turned in every block while the LFO pulls the delay, with all that is slow switched on
        for (const Param p : {pAntiReflect, pCross, pStereo, pAmount})
            set(p, 1.0);
        set(pDelaySync, 0.0);
        set(pTarget, kToDelay);
        for (int i = 0; i < 2100; ++i)
        {
            const double at = 0.5 + 0.4 * std::sin(0.05 * i);
            for (const Param p : {pShift, pDelay, pSmear, pPhase, pSideband, pFeedback, pHighPass, pLowPass, pMix, pRate})
                set(p, at);
            block(i >= kSkip);
        }
    }
    else if (scene != "load")
    {
        w.loadPreset(scene == "paint-rings" ? "smoke-rings" : "sinking-ship");
        std::vector<uint32_t> pixels(780 * 285);
        Canvas c(pixels.data(), 780, 285, 780);
        SpiralsScreen& screen = w.screen();
        screen.open(780, 285);
        if (scene == "paint-lfo")
        {
            set(pAmount, 0.8);
            screen.touch(SIXTEEN_TOUCH_DOWN, 497, 268);
            screen.touch(SIXTEEN_TOUCH_UP, 497, 268);
        }
        sixteen_screen_rect_t dirty[SIXTEEN_SCREEN_MAX_DIRTY];
        uint32_t clock = 1000;
        screen.paint(c, true, dirty, SIXTEEN_SCREEN_MAX_DIRTY, clock);
        for (int n = 0; n < 100; ++n)
        {
            for (int i = 0; i < 23; ++i)
                block(false);
            clock += 33;
            if (n >= 60)
                bench_begin();
            screen.paint(c, scene == "paint-full", dirty, SIXTEEN_SCREEN_MAX_DIRTY, clock);
            if (n >= 60)
                bench_end();
        }
        for (uint32_t p : pixels)
            hash = (hash ^ p) * 16777619u;
    }
    std::printf("%s %08x\n", scene.c_str(), hash);
    plugin->stop_processing(plugin);
    plugin->deactivate(plugin);
    plugin->destroy(plugin);
    return 0;
}
