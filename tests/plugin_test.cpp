// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
//
// The plug-in as a host sees it.
//   spirals-plugin-test Spirals.clap                  the test
//   spirals-plugin-test Spirals.clap --shots FOLDER   pictures of the panel as PNG files
//   spirals-plugin-test Spirals.clap --render FOLDER  the presets on a drum pattern and chords, as WAV files
//   spirals-plugin-test Spirals.clap --lock FILE      the sound to the last bit: each line of FILE is a scene and the hash of
//                                                     its samples.
//   spirals-plugin-test Spirals.clap --new-lock FILE  writes that file
//   spirals-plugin-test Spirals.clap --legacy-lock FILE   compare saved version 1 states with their original fingerprints
//   spirals-plugin-test Spirals.clap --raw FOLDER     the same scenes as raw 32-bit samples, to compare two versions
#include <clap/clap.h>
#include <sixteen/screen-v1.h>
#include <sixteen/screen.h>

#include "measure.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{
std::atomic<int> gChecks{0}, gFailed{0};
// --part I N runs every Nth piece of the tests, from piece I on (1 .. N), so that parts can run side by side.
int gPart = 0, gParts = 1, gPiece = 0;
bool mine()
{
    return gPiece++ % gParts == gPart;
}
void choosePart(const char* part, const char* parts)
{
    gParts = std::max(std::atoi(parts), 1);
    gPart = std::atoi(part) - 1;
}

void check(bool ok, const std::string& what)
{
    ++gChecks;
    if (! ok)
    {
        ++gFailed;
        std::printf("FAILED: %s\n", what.c_str());
    }
}

constexpr int kW = SIXTEEN_SCREEN_DEFAULT_WIDTH, kH = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
constexpr double kPi = 3.14159265358979323846;

struct Rng
{
    uint32_t s = 1;
    uint32_t next()
    {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return s;
    }
    int below(int n) { return static_cast<int>(next() % static_cast<uint32_t>(n)); }
    float bipolar() { return static_cast<float>(static_cast<int32_t>(next())) / 2147483648.0f; }
};

const clap_plugin_factory_t* gFactory = nullptr;
const clap_preset_discovery_factory_t* gPresets = nullptr;
const char* gId = nullptr;

// ---- The host -----------------------------------------------------------------------------------------------------

struct Host
{
    clap_host_t host;
    std::atomic<int> redraws{0}, dirty{0}, processRequests{0}, wakes{0}, callbacks{0}, flushes{0}, rescans{0}, loaded{0}, loadErrors{0};
    // Everything that makes a host do work of its own.
    int calls() const { return redraws + dirty + wakes + callbacks + flushes + rescans; }
    void forget() { redraws = dirty = wakes = callbacks = flushes = rescans = 0; }
    std::atomic<int> suggested{-1};

    Host()
    {
        host = {CLAP_VERSION_INIT, this, "spirals-test", "hdslave", "", "1", extension,
                [](const clap_host_t*) {}, [](const clap_host_t* h) { ++of(h).processRequests; ++of(h).wakes; }, [](const clap_host_t* h) { ++of(h).callbacks; }};
    }
    static Host& of(const clap_host_t* h) { return *static_cast<Host*>(h->host_data); }
    static const void* extension(const clap_host_t*, const char* id)
    {
        static const sixteen_host_screen_t screen = {
            sizeof(sixteen_host_screen_t), SIXTEEN_SCREEN_VERSION,
            [](const void* h) { ++of(static_cast<const clap_host_t*>(h)).redraws; }};
        static const clap_host_state_t state = {[](const clap_host_t* h) { ++of(h).dirty; }};
        static const clap_host_params_t params = {[](const clap_host_t* h, clap_param_rescan_flags) { ++of(h).rescans; },
                                                  [](const clap_host_t*, clap_id, clap_param_clear_flags) {}, [](const clap_host_t* h) { ++of(h).flushes; }};
        static const clap_host_remote_controls_t pages = {[](const clap_host_t*) {},
                                                          [](const clap_host_t* h, clap_id page) { of(h).suggested = static_cast<int>(page); }};
        static const clap_host_preset_load_t presets = {
            [](const clap_host_t* h, uint32_t, const char*, const char*, int32_t, const char*) { ++of(h).loadErrors; },
            [](const clap_host_t* h, uint32_t, const char*, const char*) { ++of(h).loaded; }};
        if (! std::strcmp(id, SIXTEEN_EXT_SCREEN_HOST))
            return &screen;
        if (! std::strcmp(id, CLAP_EXT_STATE))
            return &state;
        if (! std::strcmp(id, CLAP_EXT_PARAMS))
            return &params;
        if (! std::strcmp(id, CLAP_EXT_REMOTE_CONTROLS))
            return &pages;
        if (! std::strcmp(id, CLAP_EXT_PRESET_LOAD))
            return &presets;
        return nullptr;
    }
};

union Event
{
    clap_event_header_t header;
    clap_event_param_value_t param;
    clap_event_note_t note;
    clap_event_midi_t midi;
};
struct Timed
{
    int64_t at;
    Event e;
};

Timed setParam(int64_t at, clap_id id, double v)
{
    Timed t{at, {}};
    t.e.param = {};
    t.e.param.header = {sizeof t.e.param, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
    t.e.param.param_id = id;
    t.e.param.note_id = t.e.param.port_index = t.e.param.channel = t.e.param.key = -1;
    t.e.param.value = v;
    return t;
}
Timed note(int64_t at, uint16_t type, int key, int id = -1, double velocity = 0.8, int channel = 0)
{
    Timed t{at, {}};
    t.e.note = {};
    t.e.note.header = {sizeof t.e.note, 0, CLAP_CORE_EVENT_SPACE_ID, type, 0};
    t.e.note.note_id = id;
    t.e.note.port_index = static_cast<int16_t>(key < 0 ? -1 : 0);
    t.e.note.channel = static_cast<int16_t>(channel);
    t.e.note.key = static_cast<int16_t>(key);
    t.e.note.velocity = velocity;
    return t;
}

struct Audio
{
    std::vector<float> l, r;
    int sleeps = 0;
    int64_t firstSleep = -1;
    bool asleep = false; // at the end
    double peak(size_t from = 0, size_t to = SIZE_MAX) const
    {
        double p = 0.0;
        const size_t end = std::min({to, l.size(), r.size()});
        for (size_t i = from; i < end; ++i)
            p = std::max({p, std::fabs(static_cast<double>(l[i])), std::fabs(static_cast<double>(r[i]))});
        return p;
    }
    bool finite() const
    {
        for (size_t i = 0; i < l.size(); ++i)
            if (! std::isfinite(l[i]) || ! std::isfinite(r[i]))
                return false;
        return true;
    }
};
double difference(const Audio& a, const Audio& b)
{
    double d = 0.0;
    for (size_t i = 0; i < std::min(a.l.size(), b.l.size()); ++i)
        d = std::max({d, std::fabs(static_cast<double>(a.l[i]) - b.l[i]), std::fabs(static_cast<double>(a.r[i]) - b.r[i])});
    return d;
}

using Source = std::function<void(int64_t frame, float& l, float& r)>;

struct Plugin
{
    Host host;
    const clap_plugin_t* p = nullptr;
    const clap_plugin_params_t* params = nullptr;
    const clap_plugin_state_t* state = nullptr;
    const clap_plugin_preset_load_t* presets = nullptr;
    const clap_plugin_remote_controls_t* pages = nullptr;
    const sixteen_plugin_screen_t* screen = nullptr;
    bool active = false, processing = false;
    int64_t now = 0; // frames
    double tempo = 120.0;
    bool playing = true, inPlace = false, obeySleep = true;
    uint32_t ins = 2, outsWired = 2; // channels the host connects
    std::vector<Event> out;
    std::map<clap_id, int> open; // gestures
    bool gestureFault = false;

    Plugin()
    {
        p = gFactory->create_plugin(gFactory, &host.host, gId);
        if (! p || ! p->init(p))
        {
            std::printf("FAILED: the plug-in does not start\n");
            std::exit(1);
        }
        params = static_cast<const clap_plugin_params_t*>(p->get_extension(p, CLAP_EXT_PARAMS));
        state = static_cast<const clap_plugin_state_t*>(p->get_extension(p, CLAP_EXT_STATE));
        presets = static_cast<const clap_plugin_preset_load_t*>(p->get_extension(p, CLAP_EXT_PRESET_LOAD));
        pages = static_cast<const clap_plugin_remote_controls_t*>(p->get_extension(p, CLAP_EXT_REMOTE_CONTROLS));
        screen = static_cast<const sixteen_plugin_screen_t*>(p->get_extension(p, SIXTEEN_EXT_SCREEN));
        if (! params || ! state || ! presets || ! pages || ! screen)
        {
            std::printf("FAILED: an extension is missing\n");
            std::exit(1);
        }
    }
    Plugin(const Plugin&) = delete;
    ~Plugin()
    {
        deactivate();
        p->destroy(p);
    }
    void activate(double rate = 44100.0)
    {
        active = p->activate(p, rate, 1, 64);
        check(active, "activate");
    }
    void deactivate()
    {
        if (processing)
            p->stop_processing(p);
        processing = false;
        if (active)
            p->deactivate(p);
        active = false;
    }
    clap_id id(const char* name) const
    {
        for (uint32_t i = 0; i < params->count(p); ++i)
        {
            clap_param_info_t info{};
            params->get_info(p, i, &info);
            if (! std::strcmp(info.name, name))
                return info.id;
        }
        std::printf("FAILED: no parameter %s\n", name);
        std::exit(1);
    }
    double value(const char* name) const
    {
        double v = 0.0;
        params->get_value(p, id(name), &v);
        return v;
    }
    static bool push(const clap_output_events_t* l, const clap_event_header_t* e)
    {
        auto& self = *static_cast<Plugin*>(l->ctx);
        Event copy{};
        std::memcpy(&copy, e, std::min<size_t>(e->size, sizeof copy));
        self.out.push_back(copy);
        if (e->type == CLAP_EVENT_PARAM_GESTURE_BEGIN || e->type == CLAP_EVENT_PARAM_GESTURE_END)
        {
            const clap_id which = reinterpret_cast<const clap_event_param_gesture_t*>(e)->param_id;
            int& n = self.open[which];
            n += e->type == CLAP_EVENT_PARAM_GESTURE_BEGIN ? 1 : -1;
            self.gestureFault = self.gestureFault || n < 0 || n > 1;
        }
        return true;
    }
    void set(const char* name, double v)
    {
        const Timed t = setParam(0, id(name), v);
        const clap_input_events_t in = {const_cast<Event*>(&t.e), [](const clap_input_events_t*) -> uint32_t { return 1; },
                                        [](const clap_input_events_t* l, uint32_t) { return &static_cast<const Event*>(l->ctx)->header; }};
        const clap_output_events_t o = {this, push};
        params->flush(p, &in, &o);
    }
    bool preset(const char* key) { return presets->from_location(p, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key); }

    // Runs for n frames. Event times count from the start of this run.
    Audio run(int64_t n, const Source& source, std::vector<Timed> events = {}, std::vector<int> blocks = {64})
    {
        std::stable_sort(events.begin(), events.end(), [](const Timed& a, const Timed& b) { return a.at < b.at; });
        Audio a;
        a.l.reserve(static_cast<size_t>(n));
        a.r.reserve(static_cast<size_t>(n));
        size_t next = 0, turn = 0;
        bool asleep = false;
        for (int64_t at = 0; at < n;)
        {
            const auto frames = static_cast<uint32_t>(std::min<int64_t>(blocks[turn++ % blocks.size()], n - at));
            alignas(16) float in[2][1024], outs[2][1024];
            bool silent = true;
            for (uint32_t i = 0; i < frames; ++i)
            {
                in[0][i] = in[1][i] = 0.0f;
                if (source)
                    source(now + i, in[0][i], in[1][i]);
                silent = silent && in[0][i] == 0.0f && in[1][i] == 0.0f;
                outs[0][i] = outs[1][i] = 7.0f; // must be written
            }
            std::vector<Event> list;
            while (next < events.size() && events[next].at < at + frames)
            {
                list.push_back(events[next].e);
                list.back().header.time = static_cast<uint32_t>(events[next].at - at);
                ++next;
            }
            if (asleep && obeySleep && silent && list.empty() && host.processRequests == 0)
            {
                a.l.insert(a.l.end(), frames, 0.0f);
                a.r.insert(a.r.end(), frames, 0.0f);
                at += frames;
                now += frames;
                continue;
            }
            host.processRequests = 0;
            if (! processing)
                processing = p->start_processing(p);
            float* inP[2] = {in[0], in[1]};
            float* outP[2] = {outs[0], outs[1]};
            clap_audio_buffer_t ib{}, ob{};
            ib.data32 = inP;
            ob.data32 = inPlace ? inP : outP;
            ib.channel_count = ins;
            ob.channel_count = outsWired;
            const clap_input_events_t ie = {&list, [](const clap_input_events_t* l) { return static_cast<uint32_t>(static_cast<std::vector<Event>*>(l->ctx)->size()); },
                                            [](const clap_input_events_t* l, uint32_t i) -> const clap_event_header_t* { return &(*static_cast<std::vector<Event>*>(l->ctx))[i].header; }};
            const clap_output_events_t oe = {this, push};
            clap_event_transport_t t{};
            t.header = {sizeof t, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0};
            t.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_HAS_TIME_SIGNATURE |
                      (playing ? static_cast<uint32_t>(CLAP_TRANSPORT_IS_PLAYING) : 0u);
            t.tempo = tempo;
            t.tsig_num = t.tsig_denom = 4;
            t.song_pos_beats = playing ? static_cast<clap_beattime>(static_cast<double>(now) / 44100.0 * tempo / 60.0 * CLAP_BEATTIME_FACTOR) : 0;
            clap_process_t pr{};
            pr.steady_time = now;
            pr.frames_count = frames;
            pr.transport = &t;
            pr.audio_inputs = &ib;
            pr.audio_outputs = &ob;
            pr.audio_inputs_count = ins > 0 ? 1 : 0;
            pr.audio_outputs_count = 1;
            pr.in_events = &ie;
            pr.out_events = &oe;
            const clap_process_status s = p->process(p, &pr);
            check(s != CLAP_PROCESS_ERROR, "process");
            asleep = s == CLAP_PROCESS_SLEEP;
            if (asleep)
            {
                ++a.sleeps;
                if (a.firstSleep < 0)
                    a.firstSleep = at;
            }
            a.l.insert(a.l.end(), ob.data32[0], ob.data32[0] + frames);
            const float* const right = ob.data32[outsWired - 1];
            a.r.insert(a.r.end(), right, right + frames);
            at += frames;
            now += frames;
        }
        a.asleep = asleep;
        return a;
    }

    std::vector<uint8_t> save() const
    {
        std::vector<uint8_t> bytes;
        const clap_ostream_t s = {&bytes, [](const clap_ostream_t* st, const void* data, uint64_t n) -> int64_t {
                                      // As a host may: only part of a large write at a time.
                                      n = std::min<uint64_t>(n, 100000);
                                      auto& v = *static_cast<std::vector<uint8_t>*>(st->ctx);
                                      v.insert(v.end(), static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + n);
                                      return static_cast<int64_t>(n);
                                  }};
        check(state->save(p, &s), "save the state");
        return bytes;
    }
    bool load(const std::vector<uint8_t>& bytes)
    {
        std::pair<const std::vector<uint8_t>*, size_t> at{&bytes, 0};
        const clap_istream_t s = {&at, [](const clap_istream_t* st, void* data, uint64_t n) -> int64_t {
                                      auto& a = *static_cast<std::pair<const std::vector<uint8_t>*, size_t>*>(st->ctx);
                                      n = std::min<uint64_t>({n, a.first->size() - a.second, 70001});
                                      if (n > 0)
                                          std::memcpy(data, a.first->data() + a.second, n);
                                      a.second += n;
                                      return static_cast<int64_t>(n);
                                  }};
        return state->load(p, &s);
    }
};

// ---- Sounds to feed it --------------------------------------------------------------------------------------------

// A drum pattern in 120 bpm with a chord under it.
void music(int64_t f, float& l, float& r)
{
    const double t = static_cast<double>(f) / 44100.0;
    const double inBeat = std::fmod(t, 0.5), inHat = std::fmod(t + 0.125, 0.25);
    const auto beat = static_cast<int64_t>(t * 2.0) % 4;
    double x = 0.55 * std::exp(-inBeat * 14.0) * std::sin(2.0 * kPi * (50.0 * inBeat + 3.0 * (1.0 - std::exp(-inBeat * 40.0))));
    const uint32_t n = static_cast<uint32_t>(f) * 2654435761u;
    const double noise = static_cast<double>(static_cast<int32_t>(n ^ (n >> 13) ^ (n << 7))) / 2147483648.0;
    if (beat & 1)
        x += 0.3 * std::exp(-inBeat * 25.0) * noise;
    x += 0.08 * std::exp(-inHat * 90.0) * noise;
    const double bar = std::fmod(t, 2.0);
    const double root = static_cast<int64_t>(t / 2.0) % 2 ? 174.61 : 220.0;
    double chord = 0.0;
    for (double ratio : {1.0, 1.189207, 1.498307, 2.0})
        chord += std::sin(2.0 * kPi * root * ratio * t) + 0.3 * std::sin(4.0 * kPi * root * ratio * t);
    chord *= 0.05 * std::exp(-bar * 1.2);
    l = static_cast<float>(x + chord);
    r = static_cast<float>(x + chord * 0.8 + 0.02 * std::sin(2.0 * kPi * root * 3.0 * t) * std::exp(-bar));
}

struct PresetName
{
    std::string name, key;
};
std::vector<PresetName> presetList()
{
    static std::vector<PresetName> list;
    list.clear();
    const auto* d = gPresets->get_descriptor(gPresets, 0);
    clap_preset_discovery_indexer_t indexer{};
    indexer.clap_version = CLAP_VERSION_INIT;
    indexer.name = "test";
    indexer.declare_filetype = [](const clap_preset_discovery_indexer_t*, const clap_preset_discovery_filetype_t*) { return true; };
    indexer.declare_location = [](const clap_preset_discovery_indexer_t*, const clap_preset_discovery_location_t* l) {
        return l->kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN && ! l->location;
    };
    indexer.declare_soundpack = [](const clap_preset_discovery_indexer_t*, const clap_preset_discovery_soundpack_t*) { return true; };
    indexer.get_extension = [](const clap_preset_discovery_indexer_t*, const char*) -> const void* { return nullptr; };
    const auto* provider = gPresets->create(gPresets, &indexer, d->id);
    check(provider && provider->init(provider), "the preset provider starts");
    clap_preset_discovery_metadata_receiver_t get{};
    get.on_error = [](const clap_preset_discovery_metadata_receiver_t*, int32_t, const char*) {};
    get.begin_preset = [](const clap_preset_discovery_metadata_receiver_t*, const char* name, const char* key) {
        list.push_back({name, key});
        return true;
    };
    get.add_plugin_id = [](const clap_preset_discovery_metadata_receiver_t*, const clap_universal_plugin_id_t* i) {
        check(! std::strcmp(i->abi, "clap") && ! std::strcmp(i->id, gId), "a preset names the plug-in");
    };
    get.set_soundpack_id = [](const clap_preset_discovery_metadata_receiver_t*, const char*) {};
    get.set_flags = [](const clap_preset_discovery_metadata_receiver_t*, uint32_t) {};
    check(provider->get_metadata(provider, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, &get), "the presets are listed");
    provider->destroy(provider);
    return list;
}

// ---- Pictures -----------------------------------------------------------------------------------------------------

struct Picture
{
    static constexpr int kStride = kW + 12, kGuard = 4;
    std::vector<uint32_t> px = std::vector<uint32_t>(static_cast<size_t>(kStride) * (kH + 2 * kGuard), 0x12345678u);
    uint32_t* at(int x, int y) { return &px[static_cast<size_t>((y + kGuard) * kStride + x)]; }
    sixteen_screen_surface_t surface()
    {
        sixteen_screen_surface_t s{};
        s.pixels = at(0, 0);
        s.width = kW;
        s.height = kH;
        s.stride = kStride;
        return s;
    }
    bool guardsIntact()
    {
        for (int y = -kGuard; y < kH + kGuard; ++y)
            for (int x = 0; x < kStride; ++x)
                if ((y < 0 || y >= kH || x >= kW) && *at(x, y) != 0x12345678u)
                    return false;
        return true;
    }
    bool same(Picture& b, int* wx = nullptr, int* wy = nullptr)
    {
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x)
                if (*at(x, y) != *b.at(x, y))
                {
                    if (wx)
                        *wx = x, *wy = y;
                    return false;
                }
        return true;
    }
};

uint32_t crc32(const uint8_t* p, size_t n, uint32_t c = 0)
{
    c = ~c;
    for (size_t i = 0; i < n; ++i)
    {
        c ^= p[i];
        for (int k = 0; k < 8; ++k)
            c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
    }
    return ~c;
}
void writePng(const std::string& path, Picture& pic)
{
    auto big = [](std::vector<uint8_t>& v, uint32_t x) {
        for (int s = 24; s >= 0; s -= 8)
            v.push_back(static_cast<uint8_t>(x >> s));
    };
    std::vector<uint8_t> raw;
    for (int y = 0; y < kH; ++y)
    {
        raw.push_back(0);
        for (int x = 0; x < kW; ++x)
            for (int s : {16, 8, 0})
                raw.push_back(static_cast<uint8_t>(*pic.at(x, y) >> s));
    }
    std::vector<uint8_t> z = {0x78, 0x01}; // stored, not compressed
    for (size_t i = 0; i < raw.size(); i += 65535)
    {
        const size_t n = std::min<size_t>(65535, raw.size() - i);
        z.push_back(i + n == raw.size());
        for (size_t v : {n & 255, n >> 8, ~n & 255, (~n >> 8) & 255})
            z.push_back(static_cast<uint8_t>(v));
        z.insert(z.end(), raw.begin() + static_cast<long>(i), raw.begin() + static_cast<long>(i + n));
    }
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw)
    {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    big(z, b << 16 | a);
    std::vector<uint8_t> file = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
        big(file, static_cast<uint32_t>(data.size()));
        std::vector<uint8_t> body(type, type + 4);
        body.insert(body.end(), data.begin(), data.end());
        file.insert(file.end(), body.begin(), body.end());
        big(file, crc32(body.data(), body.size()));
    };
    std::vector<uint8_t> head;
    big(head, kW);
    big(head, kH);
    for (uint8_t v : {8, 2, 0, 0, 0})
        head.push_back(v);
    chunk("IHDR", head);
    chunk("IDAT", z);
    chunk("IEND", {});
    if (FILE* f = std::fopen(path.c_str(), "wb"))
    {
        std::fwrite(file.data(), 1, file.size(), f);
        std::fclose(f);
    }
}
void writeWav(const std::string& path, const Audio& a)
{
    std::vector<uint8_t> f;
    auto put = [&](uint32_t v, int n) {
        for (int i = 0; i < n; ++i)
            f.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };
    auto tag = [&](const char* s) { f.insert(f.end(), s, s + 4); };
    const auto bytes = static_cast<uint32_t>(a.l.size() * 4);
    tag("RIFF"), put(36 + bytes, 4), tag("WAVE"), tag("fmt "), put(16, 4), put(1, 2), put(2, 2), put(44100, 4), put(176400, 4), put(4, 2), put(16, 2);
    tag("data"), put(bytes, 4);
    for (size_t i = 0; i < a.l.size(); ++i)
        for (float x : {a.l[i], a.r[i]})
            put(static_cast<uint32_t>(std::lrint(std::min(std::max(x, -1.0f), 1.0f) * 32767.0f)) & 0xffff, 2);
    if (FILE* o = std::fopen(path.c_str(), "wb"))
    {
        std::fwrite(f.data(), 1, f.size(), o);
        std::fclose(o);
    }
}

void tap(Plugin& p, int x, int y)
{
    p.screen->touch(p.p, SIXTEEN_TOUCH_DOWN, x, y);
    p.screen->touch(p.p, SIXTEEN_TOUCH_UP, x, y);
}
void drag(Plugin& p, int x, int y, int toX, int toY)
{
    p.screen->touch(p.p, SIXTEEN_TOUCH_DOWN, x, y);
    for (int i = 1; i <= 8; ++i)
        p.screen->touch(p.p, SIXTEEN_TOUCH_MOVE, x + (toX - x) * i / 8, y + (toY - y) * i / 8);
    p.screen->touch(p.p, SIXTEEN_TOUCH_UP, toX, toY);
}
// The middle of a page's tab.
enum Page
{
    kPlay,
    kShift,
    kEcho,
    kLfo,
    kAllPages
};
void openPage(Plugin& p, int page) { tap(p, 6 + 141 * page + 68, 268); }

// ---- The tests ----------------------------------------------------------------------------------------------------

void testDescription()
{
    Plugin p;
    const uint32_t n = p.params->count(p.p);
    std::set<clap_id> ids;
    for (uint32_t i = 0; i < n; ++i)
    {
        clap_param_info_t info{};
        check(p.params->get_info(p.p, i, &info), "parameter info");
        ids.insert(info.id);
        const std::string name = info.name;
        check(info.min_value < info.max_value && info.default_value >= info.min_value && info.default_value <= info.max_value, name + ": range");
        check(name.size() <= 10, name + ": short enough for a knob");
    }
    check(ids.size() == n, "every parameter has its own id");
    // The texts of SHIFT, DELAY and RATE depend on the range and on the two SYNC switches.
    for (int range = 0; range < 4; ++range)
        for (int sync = 0; sync < 2; ++sync)
        {
            p.set("Range", range);
            p.set("Delay Sync", sync);
            p.set("LFO Sync", sync);
            for (uint32_t i = 0; i < n; ++i)
            {
                clap_param_info_t info{};
                p.params->get_info(p.p, i, &info);
                const double width = info.max_value - info.min_value;
                const bool whole = (info.flags & CLAP_PARAM_IS_STEPPED) != 0;
                for (int k = 0; k <= 24; ++k)
                {
                    const double at = whole ? std::round(info.min_value + width * k / 24.0) : info.min_value + width * k / 24.0;
                    char text[64] = "", again[64] = "";
                    double back = -999.0;
                    const bool read = p.params->value_to_text(p.p, info.id, at, text, sizeof text) && text[0] && p.params->text_to_value(p.p, info.id, text, &back) &&
                                      p.params->value_to_text(p.p, info.id, back, again, sizeof again);
                    check(read && back >= info.min_value && back <= info.max_value && ! std::strcmp(text, again),
                          std::string(info.name) + " in range " + std::to_string(range) + ": \"" + text + "\" reads back as \"" + again + "\"");
                    check(std::strlen(text) < 12, std::string(info.name) + ": \"" + text + "\" is short enough for a knob");
                    check(std::fabs(back - at) < width * (sync || range > 1 ? 0.06 : 0.02), std::string(info.name) + ": \"" + text + "\" reads back near " + std::to_string(at) + ": " + std::to_string(back));
                }
            }
        }
    std::set<clap_id> onPages;
    for (uint32_t i = 0; i < p.pages->count(p.p); ++i)
    {
        clap_remote_controls_page_t page{};
        check(p.pages->get(p.p, i, &page), "page");
        for (int k = 0; k < 8; ++k)
            if (page.param_ids[k] != CLAP_INVALID_ID)
            {
                check(ids.count(page.param_ids[k]) == 1 && k < 6, std::string(page.page_name) + ": encoders");
                onPages.insert(page.param_ids[k]);
            }
    }
    check(onPages == ids, "every parameter is on a page");
    const auto* notes = static_cast<const clap_plugin_note_ports_t*>(p.p->get_extension(p.p, CLAP_EXT_NOTE_PORTS));
    check(notes && notes->count(p.p, true) == 1 && notes->count(p.p, false) == 0, "one note input");
    const auto* ports = static_cast<const clap_plugin_audio_ports_t*>(p.p->get_extension(p.p, CLAP_EXT_AUDIO_PORTS));
    check(ports && ports->count(p.p, true) == 1 && ports->count(p.p, false) == 1, "a stereo input and a stereo output");
}

// The host asks again for the texts when a switch gives them another meaning.
void testTexts()
{
    Plugin p;
    p.activate();
    for (const char* name : {"Range", "Delay Sync", "LFO Sync"})
    {
        p.p->on_main_thread(p.p);
        p.host.forget();
        p.run(64, {}, {setParam(0, p.id(name), 1.0 - (p.value(name) > 0.5))});
        check(p.host.callbacks == 1 && p.host.rescans == 0, std::string(name) + " asks for the main thread");
        p.p->on_main_thread(p.p);
        check(p.host.rescans == 1, std::string(name) + " has the texts read again");
    }
    p.host.forget();
    p.run(64, {}, {setParam(0, p.id("Shift"), 0.3)});
    check(p.host.callbacks == 0, "a knob does not");
    // Between two steps, the one that sounds is shown.
    const auto text = [&](double shift) {
        char t[64] = "";
        p.params->value_to_text(p.p, p.id("Shift"), shift, t, sizeof t);
        return std::string(t);
    };
    p.set("Range", 3.0);
    check(text(-0.0625) == "-1 st" && text(0.0625) == "+2 st" && text(-0.0626) == "-2 st", "half a semitone: " + text(-0.0625) + ", " + text(0.0625));
    p.set("Range", 2.0);
    check(text(-0.25) == "-4 bars" && text(-0.251) == "-2 bars" && text(0.25) == "+2 bars", "half a step: " + text(-0.25) + ", " + text(0.25));
}

std::vector<Timed> busy(Plugin& p, int64_t frames, uint32_t seed)
{
    // Notes and knob movements at any frame.
    Rng rng{seed};
    std::vector<Timed> e;
    const char* const knobs[] = {"Shift", "Phase", "Sideband", "Delay", "Smear", "High-Pass", "Mix", "LFO Rate"};
    for (int i = 0; i < 24; ++i)
        e.push_back(setParam(rng.below(static_cast<int>(frames)), p.id(knobs[rng.below(8)]), rng.below(1000) / 1000.0));
    for (int i = 0; i < 8; ++i)
    {
        const int at = rng.below(static_cast<int>(frames) - 9000), key = 48 + rng.below(24);
        e.push_back(note(at, CLAP_EVENT_NOTE_ON, key, i));
        e.push_back(note(at + 200 + rng.below(8000), CLAP_EVENT_NOTE_OFF, key, i));
    }
    return e;
}

void testPresetsAndSplits(const std::vector<PresetName>& list)
{
    check(list.size() >= 24, "enough presets");
    std::set<std::string> keys, names;
    for (const PresetName& preset : list)
    {
        check(keys.insert(preset.key).second && names.insert(preset.name).second, preset.key + ": its own key and name");
        if (! mine())
            continue;
        const int64_t frames = 44100 * 3;
        auto play = [&](std::vector<int> blocks, bool inPlace, bool turned) {
            Plugin p;
            p.inPlace = inPlace;
            check(p.preset(preset.key.c_str()) && p.host.loaded == 1 && p.host.rescans > 0, preset.key + ": loads");
            p.activate();
            return p.run(frames, music, turned ? busy(p, frames, 77) : std::vector<Timed>{}, std::move(blocks));
        };
        const Audio plain = play({64}, false, false), whole = play({64}, false, true);
        const double peak = plain.peak(22050); // the music itself reaches 0.87
        check(plain.finite() && peak > 0.2 && peak < 1.2, preset.key + ": peak " + std::to_string(peak));
        check(whole.finite() && whole.peak() < 2.0, preset.key + ": peak while its knobs are turned " + std::to_string(whole.peak()));
        const Audio split = play({1, 7, 64, 33, 2, 64, 15, 48}, true, true);
        // The place in the song comes with each block, rounded, so what follows the song is not the same to the last bit.
        check(difference(whole, split) < 1e-4, preset.key + ": other blocks and one shared buffer differ by " + std::to_string(difference(whole, split)));
    }
    Plugin p;
    check(! p.preset("nothing") && p.host.loadErrors == 1, "an unknown preset is refused");
}

void testState(const std::vector<PresetName>& list)
{
    for (size_t i = 0; i < list.size(); ++i)
    {
        if (! mine())
            continue;
        const std::string name = "state of " + list[i].key;
        Plugin a;
        a.preset(list[i].key.c_str());
        a.activate();
        const std::vector<uint8_t> saved = a.save();
        check(saved.size() < 2000, name + ": small");
        Plugin b;
        check(b.load(saved) && b.save() == saved, name + ": is saved as it was loaded");
        b.activate();
        const Audio x = a.run(44100, music), y = b.run(44100, music);
        check(x.l == y.l && x.r == y.r, name + ": sounds the same");
        // Loaded while it plays something else
        Plugin c;
        c.activate();
        c.run(44100, music);
        check(c.load(saved) && c.run(44100, music).finite() && c.save() == saved, name + ": loads while it runs");
    }
    if (! mine())
        return;
    // The very same knob positions have two sounds. Loading either version must reach the audio thread even when
    // no knob moves. Picking a factory preset explicitly switches back to the current version.
    {
        Plugin modern, original;
        check(modern.preset("steel-plate"), "Steel Plate loads");
        const auto current = modern.save();
        if (current.size() != 3 + 19 * 12 || current[0] != 2)
            return check(false, "version 2 keeps the 19 records");
        auto old = current;
        old[0] = 1;
        check(original.load(old) && original.save() == old, "a version 1 project round-trips");
        modern.activate();
        original.activate();
        const auto a = original.run(22050, music), b = modern.run(22050, music);
        check(difference(a, b) > 0.001, "the two Steel Plate spacings are distinct");
        Plugin control;
        control.preset("steel-plate");
        control.activate();
        control.run(22050, music);
        check(modern.load(old) && original.load(current), "swap only the version during playback");
        check(difference(modern.run(22050, music), control.run(22050, music)) > 0.001,
              "a live version change retimes the taps without waiting for a reset");
        modern.p->reset(modern.p);
        original.p->reset(original.p);
        modern.now = original.now = 0; // replay the same source and transport from the first frame
        check(difference(a, modern.run(22050, music)) == 0.0 && difference(b, original.run(22050, music)) == 0.0,
              "loaded versions restore the right sound in both instances");
        auto future = current;
        future[0] = 3;
        check(! modern.load(future) && modern.save() == old, "a newer state cannot change the saved sound");
        check(modern.preset("steel-plate") && modern.save() == current, "selecting a preset uses the new spacing");
        modern.p->reset(modern.p);
        modern.now = 0;
        check(difference(b, modern.run(22050, music)) == 0.0, "the preset switches the sound back");
    }
    // Damaged data changes nothing.
    Plugin p;
    p.preset(list[4].key.c_str());
    p.activate();
    const std::vector<uint8_t> own = p.save();
    Plugin q;
    q.preset(list[9].key.c_str());
    const std::vector<uint8_t> other = q.save();
    for (size_t n = 0; n < other.size(); ++n)
        check(! p.load({other.begin(), other.begin() + static_cast<std::ptrdiff_t>(n)}) && p.save() == own, "a state cut short at " + std::to_string(n) + " is refused");
    Rng rng{5};
    for (int i = 0; i < 400; ++i)
    {
        std::vector<uint8_t> bad = other;
        bad[static_cast<size_t>(rng.below(static_cast<int>(bad.size())))] ^= static_cast<uint8_t>(1 + rng.below(255));
        if (p.load(bad)) // some bytes are free to change
            check(p.run(512, music).finite(), "a changed state still runs");
        for (uint32_t k = 0; k < p.params->count(p.p); ++k)
        {
            clap_param_info_t info{};
            p.params->get_info(p.p, k, &info);
            double v = 0.0;
            p.params->get_value(p.p, info.id, &v);
            check(v >= info.min_value && v <= info.max_value, std::string(info.name) + " stays in its range");
        }
    }
    check(p.load(own) && p.save() == own, "and the first state comes back");
}

void testSleep()
{
    const auto tailOf = [](Plugin& p) { return static_cast<const clap_plugin_tail_t*>(p.p->get_extension(p.p, CLAP_EXT_TAIL))->get(p.p); };
    Plugin p;
    p.activate();
    Audio a = p.run(44100, {});
    check(a.firstSleep == 0 && a.peak() == 0.0, "sleeps when nothing ever sounded");
    p.set("Mix", 1.0);
    p.set("Feedback", 0.7);
    p.run(44100 * 2, music);
    a = p.run(44100 * 40, {});
    check(a.peak(0, 20000) > 0.001 && a.asleep && a.firstSleep > 0, "rings out and sleeps, at " + std::to_string(a.firstSleep));
    check(static_cast<int64_t>(tailOf(p)) >= a.firstSleep, "the tail it names is not shorter: " + std::to_string(tailOf(p)));
    check(a.peak(static_cast<size_t>(std::max<int64_t>(a.firstSleep, 1) - 1)) < 1e-4, "what is left when it falls asleep is not heard");
    a = p.run(44100, music);
    check(a.peak() > 0.05, "wakes with the input");
    // Repeats for ever
    p.set("Smear", 0.0);
    p.set("High-Pass", 0.0);
    p.set("Low-Pass", 1.0);
    p.set("Shift", 0.0);
    p.set("LFO Amount", 0.0);
    p.set("Feedback", 1.0);
    p.run(44100, music);
    a = p.run(44100 * 60, {});
    check(a.sleeps == 0 && a.peak(44100 * 58) > 0.03 && tailOf(p) == UINT32_MAX, "full feedback plays on: " + std::to_string(a.peak(44100 * 58)));
    p.set("Feedback", 0.2);
    p.run(64, {});
    check(tailOf(p) < 44100 * 60, "and has an end again with less");
    // With MIX all the way down its repeats still go round, and are there when MIX comes up again.
    Plugin e;
    e.activate();
    e.set("Delay", 0.95);
    e.set("Delay Sync", 0.0);
    e.set("Shift", 0.0);
    e.set("Feedback", 0.97);
    e.set("Mix", 0.0);
    e.run(44100 * 3, music);
    a = e.run(44100 * 3, {});
    const bool awake = a.sleeps == 0;
    e.set("Mix", 1.0);
    a = e.run(44100, {});
    check(awake && a.peak() > 0.001, "repeats are not forgotten while MIX is down: " + std::to_string(a.peak()));
    // A track that is silent costs nothing, even while the song turns its knobs.
    Plugin t;
    t.activate();
    t.run(44100, music);
    t.run(44100 * 40, {});
    std::vector<Timed> turns;
    for (int i = 0; i < 689; ++i)
        for (const char* knob : {"Shift", "Delay", "Smear", "Phase", "Feedback", "Mix", "LFO Rate", "LFO Amount"})
            turns.push_back(setParam(i * 64 + 5, t.id(knob), 0.3 + 0.0005 * i));
    a = t.run(689 * 64, {}, turns);
    check(a.sleeps == 689 && a.peak() == 0.0, "turned knobs do not wake a silent track: asleep in " + std::to_string(a.sleeps) + " of 689 blocks");
    check(std::fabs(t.value("Shift") - (0.3 + 0.0005 * 688)) < 1e-6, "but their values arrive");
    // And what it plays then is what it would have played awake.
    Plugin u;
    for (const char* knob : {"Shift", "Delay", "Smear", "Phase", "Feedback", "Mix", "LFO Rate", "LFO Amount"})
        u.set(knob, 0.3 + 0.0005 * 688);
    u.activate();
    t.set("LFO Target", 0.0);
    u.set("LFO Target", 0.0);
    t.now = u.now = 0;
    const Audio woken = t.run(44100, music), fresh = u.run(44100, music);
    check(difference(woken, fresh) < 1e-3, "it wakes like new: " + std::to_string(difference(woken, fresh)));
}

// Other rates, block sizes and channel layouts
void testHosts()
{
    Plugin x, y;
    x.preset("soft-tape");
    y.preset("soft-tape");
    x.activate();
    y.active = y.p->activate(y.p, 44100.0, 1, 1024);
    const Audio small = x.run(44100, music), large = y.run(44100, music, {}, {1024, 333});
    check(small.l == large.l && small.r == large.r, "larger blocks sound the same");
    // One channel out, one channel in, and no input at all, in blocks that are longer than any of the SP-16
    for (const uint32_t ins : {2u, 1u, 0u})
    {
        const Source source = [ins](int64_t f, float& l, float& r) {
            music(f, l, r);
            r = ins < 2 ? l : r;
            l = ins < 1 ? 0.0f : l;
            r = ins < 1 ? 0.0f : r;
        };
        Plugin whole, part;
        for (Plugin* p : {&whole, &part})
        {
            p->preset("soft-tape");
            p->active = p->p->activate(p->p, 44100.0, 1, 1024);
        }
        part.ins = ins;
        part.outsWired = 1;
        const Audio a = whole.run(44100, source, {}, {1024, 333}), b = part.run(44100, source, {}, {1024, 333});
        check(a.l == b.l && (a.peak() > 0.0) == (ins > 0), "one channel out, " + std::to_string(ins) + " in");
    }
    for (const double rate : {48000.0, 88200.0, 96000.0})
    {
        // One repeat of a click, 100 ms later, whatever the rate
        Plugin p;
        p.set("Shift", 0.0);
        p.set("Delay Sync", 0.0);
        p.set("Smear", 0.0);
        p.set("Feedback", 0.0);
        p.set("Mix", 1.0);
        double at = 0.0;
        check(p.params->text_to_value(p.p, p.id("Delay"), "100 ms", &at), "100 ms");
        p.set("Delay", at);
        p.activate(rate);
        const Audio a = p.run(static_cast<int64_t>(rate) / 2, [](int64_t f, float& l, float& r) { l = r = f == 100 ? 0.8f : 0.0f; });
        const auto top = std::max_element(a.l.begin(), a.l.end(), [](float u, float v) { return std::fabs(u) < std::fabs(v); }) - a.l.begin();
        check(std::fabs(static_cast<double>(top) - 100.0 - 0.1 * rate) < 12.0, "at " + std::to_string(rate) + " the repeat comes after " + std::to_string((static_cast<double>(top) - 100.0) / rate));
    }
    // Active again: nothing is left of before.
    x.deactivate();
    x.activate();
    check(x.run(44100, {}).peak() == 0.0, "nothing is left after the host stops it");
    x.run(44100, music);
    x.p->reset(x.p);
    check(x.run(44100, {}).peak() == 0.0, "nor after a reset");
}

// NOTE shifts by an interval above or below the last key, which only a track with notes has.
void testNotes()
{
    Plugin p;
    p.set("Range", 1.75);
    check(p.value("Range") == 1.0, "host values for stepped controls truncate");
    p.set("Range", 3.0);
    double up = 0.0;
    check(p.params->text_to_value(p.p, p.id("Shift"), "+12 st", &up), "an octave");
    p.set("Shift", up);
    p.set("Feedback", 0.0);
    p.set("Smear", 0.0);
    p.set("LFO Amount", 0.0);
    p.set("High-Pass", 0.0);
    p.set("Low-Pass", 1.0);
    p.set("Sideband", 1.0);
    p.set("Phase", 0.0);
    p.set("Delay Sync", 0.0);
    p.set("Delay", 0.0);
    p.set("Mix", 1.0);
    p.activate();
    const Source low = [](int64_t f, float& l, float& r) { l = r = 0.4f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * static_cast<double>(f) / 44100.0)); };
    for (const int key : {60, 69, 45})
    {
        const double hertz = 2.0 * 440.0 * std::pow(2.0, (key - 69) / 12.0); // an octave above the key
        std::vector<Timed> e;
        if (key != 60) // the first one is there without a note
            e.push_back(note(0, CLAP_EVENT_NOTE_ON, key));
        const Audio a = p.run(44100, low, e);
        const double got = measure::tone(a.l, 11025, 44100, 1000.0 + hertz), rest = measure::tone(a.l, 11025, 44100, 1000.0 - hertz);
        check(got > 0.35 && rest < 0.001, "key " + std::to_string(key) + " shifts by " + std::to_string(hertz) + " Hz: " + std::to_string(got) + " and " + std::to_string(rest));
    }
    const auto midi = [](uint8_t status, uint8_t key, uint8_t value) {
        Timed t{0, {}};
        t.e.midi = {{sizeof t.e.midi, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0}, 0, {status, key, value}};
        return t;
    };
    const auto held = [&](int key, std::vector<Timed> events, const char* what) {
        const Audio a = p.run(22050, low, events);
        const double frequency = 1000.0 + 880.0 * std::pow(2.0, (key - 69) / 12.0);
        check(measure::tone(a.l, 11025, 22050, frequency) > 0.35, what);
    };
    held(60, {note(0, CLAP_EVENT_NOTE_CHOKE, -1, -1, 0, -1)}, "choke returns the interval to C4");
    held(72, {note(0, CLAP_EVENT_NOTE_ON, 69, 1), note(0, CLAP_EVENT_NOTE_ON, 72, 2),
              note(0, CLAP_EVENT_NOTE_ON, 72, 3), note(0, CLAP_EVENT_NOTE_OFF, 72, 3)}, "one press of that key remains");
    held(69, {note(0, CLAP_EVENT_NOTE_OFF, 72, 2)}, "last held key after two releases of the same pitch");
    held(60, {note(0, CLAP_EVENT_NOTE_OFF, -1, -1, 0, -1)}, "all notes off returns to C4");
    held(65, {midi(0x90, 65, 80), midi(0x91, 70, 80), midi(0x91, 70, 0)}, "MIDI zero velocity releases a key");
    held(65, {midi(0x91, 65, 80), midi(0xb1, 123, 0)}, "MIDI all notes off leaves other channels alone");
    held(60, {midi(0xb0, 123, 0)}, "MIDI all notes off");
    held(60, {midi(0x92, 65, 80), midi(0x82, 65, 0)}, "MIDI note off");
    held(60, {midi(0x90, 65, 80), midi(0xb0, 120, 0)}, "MIDI all sound off");
}

// What goes on while nothing sounds: the page still shows what changes, and SYNC still knows the tempo.
void testInSilence()
{
    Plugin p;
    p.activate();
    p.screen->on_open(p.p, kW, kH);
    Picture picture;
    auto s = picture.surface();
    sixteen_screen_rect_t dirty[SIXTEEN_SCREEN_MAX_DIRTY];
    const auto asks = [&](const char* what, const std::function<void()>& change) {
        p.run(44100 * 3, {});
        p.screen->render(p.p, &s, false, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
        p.run(4410, {});
        p.host.forget();
        change();
        check(p.host.redraws == 1, std::string(what) + " in silence asks for a picture: " + std::to_string(p.host.redraws));
    };
    asks("the host's knob", [&] { p.run(4410, {}, {setParam(100, p.id("Mix"), 0.123)}); });
    asks("a flush", [&] { p.set("Feedback", 0.123); });
    asks("the tempo", [&] { p.tempo = 90.0; p.run(4410, {}); });
    p.set("Range", 3.0);
    asks("a note", [&] { p.run(4410, {}, {note(100, CLAP_EVENT_NOTE_ON, 72)}); });
    // 1/8 at 90 bpm, though nothing has sounded yet
    p.set("Delay Sync", 1.0);
    double at = 0.0;
    p.params->text_to_value(p.p, p.id("Delay"), "1/8", &at);
    p.set("Delay", at);
    tap(p, 460, 20);
    char text[64] = "";
    p.params->value_to_text(p.p, p.id("Delay"), p.value("Delay"), text, sizeof text);
    check(p.value("Delay Sync") == 0.0 && ! std::strcmp(text, "333 ms"), std::string("1/8 at 90 bpm is 333 ms: ") + text);
}

// A project that is loaded while a finger is on the pad is not changed by that.
void testLoadUnderFinger()
{
    Plugin p;
    p.activate();
    p.screen->on_open(p.p, kW, kH);
    p.run(4410, music);
    const std::vector<uint8_t> state = p.save();
    p.screen->touch(p.p, SIXTEEN_TOUCH_DOWN, 100, 100);
    p.screen->touch(p.p, SIXTEEN_TOUCH_MOVE, 200, 120);
    p.run(4410, music);
    p.host.forget();
    check(p.load(state), "it loads");
    p.run(4410, music);
    p.screen->touch(p.p, SIXTEEN_TOUCH_MOVE, 300, 60);
    p.screen->touch(p.p, SIXTEEN_TOUCH_UP, 300, 60);
    p.run(4410, music);
    check(p.host.dirty == 0 && p.save() == state && ! p.gestureFault, "a load ends a drag, and is no change: " + std::to_string(p.host.dirty));
    for (const auto& [id, n] : p.open)
        check(n == 0, "no gesture stays open");
}

// Rates and tempos that no host should give
void testNonsense()
{
    for (const double rate : {0.0, -1.0, 1.0, 1e9, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()})
    {
        Plugin p;
        check(! p.p->activate(p.p, rate, 1, 64), "no sound at a rate of " + std::to_string(rate));
    }
    for (const double tempo : {0.0, -5.0, 1e-300, 1e-6, 1e300, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()})
    {
        Plugin p;
        p.preset("slow-ensemble");
        p.set("Delay Sync", 1.0);
        p.set("LFO Sync", 1.0);
        p.set("Range", 2.0);
        p.activate();
        p.tempo = tempo;
        p.playing = false;
        check(p.run(22050, music).finite(), "a tempo of " + std::to_string(tempo));
    }
}

void testHostCalls()
{
    Plugin p;
    p.activate();
    p.set("Smear", 0.2);
    p.set("LFO Amount", 0.3);
    p.p->on_main_thread(p.p);
    p.run(44100, music);
    p.host.forget();
    p.out.clear();
    std::vector<Timed> turns;
    for (int i = 0; i < 200; ++i) // the host's own knob or automation
        turns.push_back(setParam(i * 400, p.id("Delay"), 0.2 + 0.003 * i));
    p.run(44100 * 4, music, turns);
    check(p.host.calls() <= 1 && p.out.empty(), "playing with the page closed asks nothing of the host: " + std::to_string(p.host.calls()) + " calls, " + std::to_string(p.out.size()) + " events");
    // With the page open: pictures, at most thirty a second, and nothing else.
    p.screen->on_open(p.p, kW, kH);
    Picture picture;
    auto s = picture.surface();
    sixteen_screen_rect_t dirty[SIXTEEN_SCREEN_MAX_DIRTY];
    p.host.forget();
    for (int i = 0; i < 240; ++i) // four seconds of a 60 Hz screen
    {
        p.run(735, music);
        s.now_ms = 1000u + static_cast<uint32_t>(i) * 17u;
        p.screen->render(p.p, &s, false, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
    }
    check(p.host.redraws > 60 && p.host.redraws <= 121 && p.host.calls() == p.host.redraws,
          "the open page asks for pictures only: " + std::to_string(p.host.redraws) + " in four seconds, " + std::to_string(p.host.calls()) + " calls");
    // Silent: none at all once the sound has gone.
    p.run(44100 * 60, {});
    p.host.forget();
    for (int i = 0; i < 240; ++i)
    {
        p.run(735, {});
        p.screen->render(p.p, &s, false, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
    }
    check(p.host.calls() == 0, "silent, it asks nothing of the host: " + std::to_string(p.host.calls()) + " calls");
    // A drag on the page changes the state once, when the finger lifts.
    p.host.forget();
    p.screen->touch(p.p, SIXTEEN_TOUCH_DOWN, 100, 100);
    for (int k = 1; k <= 20; ++k)
    {
        p.screen->touch(p.p, SIXTEEN_TOUCH_MOVE, 100 + 6 * k, 100 + 2 * k);
        p.run(735, {});
    }
    const int during = p.host.dirty;
    p.screen->touch(p.p, SIXTEEN_TOUCH_UP, 220, 140);
    p.run(735, {});
    check(during == 0 && p.host.dirty >= 1 && p.host.dirty <= 2, "a drag marks the state when it ends, once for each control under it: " + std::to_string(during) + " while it moves, " + std::to_string(p.host.dirty) + " in all");
}

void testPainting()
{
    Plugin p;
    p.activate();
    p.playing = true;
    p.screen->on_open(p.p, kW, kH);
    Picture kept, whole;
    sixteen_screen_rect_t dirty[SIXTEEN_SCREEN_MAX_DIRTY];
    auto s = kept.surface();
    check(p.screen->render(p.p, &s, true, dirty, SIXTEEN_SCREEN_MAX_DIRTY) == 1 && dirty[0].width == kW && dirty[0].height == kH, "a full picture is one rectangle");
    const uint32_t again = p.screen->render(p.p, &s, false, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
    check(again == 0, "nothing changed, nothing painted: " + std::to_string(again) + " at " + std::to_string(dirty[0].x) + ", " + std::to_string(dirty[0].y));
    check(p.screen->render(p.p, &s, true, dirty, 0) == 0, "no room for rectangles, nothing painted");
    p.screen->render(p.p, &s, false, dirty, SIXTEEN_SCREEN_MAX_DIRTY);

    Rng rng{99};
    bool down = false, honest = true, equal = true;
    int wx = 0, wy = 0;
    uint32_t clock = 5000;
    std::set<int> pages;
    for (int step = 0; step < 900; ++step)
    {
        for (int k = 0; k < 3; ++k)
        {
            const int x = rng.below(kW + 60) - 30, y = rng.below(kH + 60) - 30;
            const int what = rng.below(5);
            if (what < 2)
            {
                p.screen->touch(p.p, SIXTEEN_TOUCH_DOWN, x, y);
                down = true;
                if (what == 0)
                {
                    p.screen->touch(p.p, SIXTEEN_TOUCH_UP, x + rng.below(9) - 4, y);
                    down = false;
                }
            }
            else if (what == 2)
                p.screen->touch(p.p, SIXTEEN_TOUCH_MOVE, x, y);
            else if (what == 3)
            {
                p.screen->touch(p.p, SIXTEEN_TOUCH_UP, x, y);
                down = false;
            }
            else if (rng.below(4) == 0)
                p.screen->selector_turn(p.p, rng.below(3) - 1);
            else if (rng.below(8) == 0)
                p.screen->selector_push(p.p);
        }
        if (rng.below(40) == 0)
        {
            p.screen->on_close(p.p); // under the finger
            p.screen->on_open(p.p, kW, kH);
        }
        pages.insert(p.host.suggested);
        std::vector<Timed> e;
        if (rng.below(10) == 0)
            e.push_back(note(0, CLAP_EVENT_NOTE_ON, rng.below(128)));
        p.tempo = 60 + rng.below(3) * 40;
        p.run(rng.below(2000) + 1, step % 90 < 60 ? Source(music) : Source(), e);
        clock += static_cast<uint32_t>(rng.below(60));
        s.now_ms = clock;
        // Whatever changed was reported.
        Picture old = kept;
        const uint32_t n = p.screen->render(p.p, &s, false, dirty, 1 + static_cast<uint32_t>(rng.below(SIXTEEN_SCREEN_MAX_DIRTY)));
        for (int y = 0; y < kH && honest; ++y)
            for (int x = 0; x < kW && honest; ++x)
            {
                if (*kept.at(x, y) == *old.at(x, y))
                    continue;
                bool in = false;
                for (uint32_t i = 0; i < n; ++i)
                    in = in || (x >= dirty[i].x && x < dirty[i].x + dirty[i].width && y >= dirty[i].y && y < dirty[i].y + dirty[i].height);
                honest = in;
            }
        if (step % 6 == 0)
        {
            // A new picture of everything is the same.
            auto w = whole.surface();
            w.now_ms = clock;
            p.screen->render(p.p, &w, true, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
            if (equal && ! kept.same(whole, &wx, &wy))
                equal = false;
        }
    }
    check(pages.size() == kAllPages, "every page was open");
    check(honest, "every changed pixel is in a reported rectangle");
    check(equal, "painting parts gives the same picture as painting all, first difference at " + std::to_string(wx) + ", " + std::to_string(wy));
    check(kept.guardsIntact() && whole.guardsIntact(), "nothing is painted outside the surface");
    // A surface of another size, on each page: the page is laid out anew and stays inside.
    for (const auto& [wide, high] : {std::pair<int, int>{540, 197}, {780, 160}, {300, 285}, {401, 121}, {96, 48}, {21, 9}, {1, 1}})
    {
        Picture small, all;
        auto t = small.surface(), u = all.surface();
        t.width = u.width = static_cast<decltype(t.width)>(wide);
        t.height = u.height = static_cast<decltype(t.height)>(high);
        const auto size = std::to_string(wide) + " by " + std::to_string(high);
        // The first render lays out the new surface. A tap before that would hit the old layout.
        t.now_ms = clock += 33;
        p.screen->render(p.p, &t, true, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
        for (int tab = 0; tab < kAllPages; ++tab)
        {
            tap(p, wide * (80 + 141 * tab) / 780, high * 268 / 285);
            if (wide >= 96)
                check(p.host.suggested == tab, "tab " + std::to_string(tab) + " opens at " + size);
            // Compare the tab change, then the animation and occasional control changes.
            for (int k = 0; k < (wide >= 96 ? 13 : 3); ++k)
            {
                if (wide >= 96 && k % 4 == 1)
                {
                    clap_param_info_t info{};
                    p.params->get_info(p.p, static_cast<uint32_t>(rng.below(static_cast<int>(p.params->count(p.p)))), &info);
                    p.set(info.name, info.min_value + (info.max_value - info.min_value) * rng.below(5) / 4.0);
                }
                p.run(1100, music);
                t.now_ms = u.now_ms = clock += 33;
                p.screen->render(p.p, &t, false, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
                p.screen->render(p.p, &u, true, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
                int dx = 0, dy = 0;
                if (! small.same(all, &dx, &dy))
                {
                    check(false, "partial repaint at " + size + " on tab " + std::to_string(tab) + " differs at " +
                                     std::to_string(dx) + ", " + std::to_string(dy));
                    break;
                }
            }
        }
        bool inside = true;
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x)
                inside = inside && ((x < wide && y < high) || *small.at(x, y) == 0x12345678u);
        check(inside && small.guardsIntact() && all.guardsIntact(), "a surface of " + size + " is painted inside its edges");
    }
    if (down)
        p.screen->touch(p.p, SIXTEEN_TOUCH_UP, 0, 0);
    p.run(4096, {});
    bool closed = ! p.gestureFault;
    for (const auto& g : p.open)
        closed = closed && g.second == 0;
    check(closed, "every gesture that began has ended");
}

// Each control does what it shows.
void testTouch()
{
    Plugin q;
    q.activate();
    q.screen->on_open(q.p, kW, kH);
    check(q.host.suggested == 0, "the encoders follow the open page");
    for (int i = 3; i >= 0; --i)
    {
        tap(q, 6 + 63 * i + 30, 20);
        check(q.value("Range") == i, "range " + std::to_string(i));
    }
    static const char* const kSwitches[3] = {"Anti Refl", "Cross", "Delay Sync"};
    for (int i = 0; i < 3; ++i)
    {
        const double before = q.value(kSwitches[i]);
        tap(q, 300 + (i == 2 ? 160 : 80 * i), 20);
        check(q.value(kSwitches[i]) == 1.0 - before, std::string(kSwitches[i]) + " is a switch");
    }
    // The pad
    q.set("Delay Sync", 0.0);
    q.screen->touch(q.p, SIXTEEN_TOUCH_DOWN, 10, 186);
    check(q.value("Delay") < 0.01 && q.value("Shift") < -0.99, "the pad, bottom left");
    q.screen->touch(q.p, SIXTEEN_TOUCH_MOVE, 260, 117);
    check(q.value("Shift") == 0.0, "the middle holds");
    q.screen->touch(q.p, SIXTEEN_TOUCH_MOVE, 506, 45);
    q.screen->touch(q.p, SIXTEEN_TOUCH_UP, 506, 45);
    check(q.value("Delay") > 0.99 && q.value("Shift") > 0.99, "top right");
    // SYNC keeps the time that is heard, as near as a note value can, and gives it back.
    q.run(4096, {});
    const auto text = [&](const char* name) {
        char t[64] = "";
        q.params->value_to_text(q.p, q.id(name), q.value(name), t, sizeof t);
        return std::string(t);
    };
    double at = 0.0;
    q.params->text_to_value(q.p, q.id("Delay"), "240 ms", &at);
    q.set("Delay", at);
    tap(q, 460, 20);
    check(q.value("Delay Sync") == 1.0 && text("Delay") == "1/8", "240 ms at 120 bpm is an eighth: " + text("Delay"));
    tap(q, 460, 20);
    check(q.value("Delay Sync") == 0.0 && text("Delay") == "250 ms", "which is 250 ms: " + text("Delay"));
    // Pages
    for (int i = 0; i < kAllPages; ++i)
    {
        openPage(q, i);
        check(q.host.suggested == i, "a tab turns the encoders' page");
    }
    openPage(q, kPlay);
    drag(q, 600, 100, 770, 10);
    check(q.value("Smear") > 0.99 && q.value("Feedback") > 0.99, "smear and feedback");
    openPage(q, kShift);
    drag(q, 600, 100, 520, 186);
    check(q.value("Sideband") == -1.0 && q.value("Phase") < -0.49, "sideband and phase: " + std::to_string(q.value("Sideband")) + ", " + std::to_string(q.value("Phase")));
    openPage(q, kEcho);
    q.set("High-Pass", 0.0);
    q.set("Low-Pass", 1.0);
    drag(q, 530, 100, 600, 100);
    check(q.value("High-Pass") > 0.1 && q.value("Low-Pass") == 1.0, "the lower corner");
    drag(q, 760, 100, 700, 100);
    check(q.value("Low-Pass") < 0.95, "the upper corner");
    drag(q, 700, 100, 773, 100);
    check(q.value("Low-Pass") == 1.0, "at the right end it is all the way open: " + std::to_string(q.value("Low-Pass")));
    openPage(q, kLfo);
    for (int i = 0; i < 4; ++i)
    {
        tap(q, 516 + 65 * i + 30, 88);
        check(q.value("LFO Shape") == i, "shape " + std::to_string(i));
        tap(q, 516 + 65 * i + 30, 130);
        check(q.value("LFO Target") == i, "target " + std::to_string(i));
    }
    const double sync = q.value("LFO Sync"), stereo = q.value("LFO Stereo");
    tap(q, 560, 172);
    tap(q, 740, 172);
    check(q.value("LFO Sync") == 1.0 - sync && q.value("LFO Stereo") == 1.0 - stereo, "the two switches of the LFO");
    q.set("LFO Sync", 0.0);
    drag(q, 600, 40, 772, 8);
    check(q.value("LFO Rate") > 0.99 && q.value("LFO Amount") > 0.99, "rate and amount");
    // Knobs
    openPage(q, kEcho);
    q.set("Feedback", 0.3);
    drag(q, 290, 220, 370, 224);
    check(q.value("Feedback") > 0.5 && q.value("Feedback") < 0.7, "a knob is dragged: " + std::to_string(q.value("Feedback")));
    const double dragged = q.value("Feedback");
    q.set("Feedback", 0.3);
    q.screen->touch(q.p, SIXTEEN_TOUCH_DOWN, 290, 220);
    q.screen->touch(q.p, SIXTEEN_TOUCH_MOVE, 370, 224);
    q.screen->touch(q.p, SIXTEEN_TOUCH_UP, 370, 224);
    check(q.value("Feedback") == dragged, "a quick drag turns the knob just as far as a slow drag");
    const double cross = q.value("Cross");
    tap(q, 420, 220);
    check(q.value("Cross") == 1.0 - cross, "a tap turns a switch");
    // A finger on the SP-16's screen slips. A tap is still a tap.
    for (const int slip : {0, 11, 15, 20, 25})
        for (const auto& [name, x, choices] : {std::tuple<const char*, int, int>{"Cross", 420, 2}, {"Delay Sync", 164, 2}})
        {
            const double before = q.value(name);
            q.run(735, {});
            q.out.clear();
            drag(q, x, 220, x + slip, 222);
            q.run(735, {});
            check(q.value(name) == std::fmod(before + 1.0, choices), std::string(name) + ": a tap that slips by " + std::to_string(slip));
        }
    openPage(q, kShift);
    for (const int slip : {0, 11, 25})
    {
        const double before = q.value("Range");
        drag(q, 164, 220, 164 + slip, 222);
        check(q.value("Range") == std::fmod(before + 1.0, 4.0), "Range: a tap that slips by " + std::to_string(slip));
    }
    q.set("Range", 0.0);
    drag(q, 164, 220, 448, 224);
    check(q.value("Range") >= 2.0, "a list is dragged: " + std::to_string(q.value("Range")));
    openPage(q, kEcho);
    // The big knob
    q.set("Range", 0.0);
    q.screen->selector_push(q.p);
    check(q.value("Shift") == 0.0, "a push sets the shift to nothing");
    q.screen->selector_turn(q.p, 1);
    q.screen->selector_turn(q.p, 1);
    check(std::fabs(q.value("Shift") - 0.04) < 1e-6, "a turn moves it");
    q.set("Range", 3.0);
    q.screen->selector_push(q.p);
    q.screen->selector_turn(q.p, -1);
    check(text("Shift") == "-1 st", "by a semitone in Note: " + text("Shift"));

    for (int range = 0; range < 4; ++range)
    {
        q.set("Range", range);
        q.set("Shift", 0.013);
        const double before = q.value("Shift");
        q.screen->selector_turn(q.p, 0);
        check(q.value("Shift") == before, "zero detents leave an off-grid shift alone");
        for (int n : {3, -4})
        {
            q.screen->selector_push(q.p);
            q.screen->selector_turn(q.p, n);
            const double batch = q.value("Shift");
            q.screen->selector_push(q.p);
            for (int i = 0; i < std::abs(n); ++i)
                q.screen->selector_turn(q.p, n < 0 ? -1 : 1);
            check(q.value("Shift") == batch, "a selector turn counts every detent");
        }
    }

    // Version 1 of the extension
    const auto* one = static_cast<const sixteen_plugin_screen_v1_t*>(q.p->get_extension(q.p, SIXTEEN_EXT_SCREEN_V1));
    check(one != nullptr, "version 1");
    if (one)
    {
        Picture v;
        sixteen_screen_surface_v1_t s1{};
        s1.pixels = v.at(0, 0);
        s1.width = kW;
        s1.height = kH;
        s1.stride = Picture::kStride;
        one->on_open(q.p);
        check(one->render(q.p, &s1, true) && ! one->render(q.p, &s1, false), "version 1 paints");
        uint32_t ids[SIXTEEN_SCREEN_V1_KNOB_COUNT];
        char tab[SIXTEEN_SCREEN_V1_TAB_NAME_SIZE];
        check(one->knobs(q.p, ids, tab) && ids[0] == q.id("Delay"), "version 1 has the page's encoders");
    }
}

// Sound on one thread, everything a host does on its main thread on the other. A thread sanitizer sees more here.
void testThreads(const std::vector<PresetName>& list, int turns)
{
    Plugin p;
    p.activate();
    const int count = static_cast<int>(p.params->count(p.p));
    std::atomic<bool> stop{false};
    std::atomic<int> bad{0};
    std::thread audio([&] {
        Rng rng{5};
        while (! stop.load(std::memory_order_relaxed))
        {
            std::vector<Timed> events;
            if (rng.below(3) == 0)
                events.push_back(note(rng.below(1000), CLAP_EVENT_NOTE_ON, 40 + rng.below(40)));
            if (rng.below(2) == 0)
                events.push_back(setParam(rng.below(1000), static_cast<clap_id>(1 + rng.below(count)), rng.below(100) * 0.01));
            const Audio a = p.run(1024, rng.below(4) ? Source(music) : Source(), events, {64, 17, 64, 5});
            for (size_t i = 0; i < a.l.size(); ++i)
                if (! std::isfinite(a.l[i]) || ! std::isfinite(a.r[i]) || std::fabs(a.l[i]) > 8.0f)
                    ++bad;
        }
        p.p->stop_processing(p.p);
        p.processing = false;
    });
    Rng rng{17};
    std::vector<std::vector<uint8_t>> kept;
    Picture picture;
    auto s = picture.surface();
    sixteen_screen_rect_t dirty[SIXTEEN_SCREEN_MAX_DIRTY];
    p.screen->on_open(p.p, kW, kH);
    bool loads = true;
    for (int i = 0; i < turns; ++i)
    {
        const int what = rng.below(40);
        if (what < 22)
        {
            const int x = rng.below(kW), y = rng.below(kH);
            p.screen->touch(p.p, SIXTEEN_TOUCH_DOWN, x, y);
            p.screen->touch(p.p, SIXTEEN_TOUCH_MOVE, x + rng.below(60) - 30, y + rng.below(60) - 30);
            p.screen->touch(p.p, SIXTEEN_TOUCH_UP, x, y);
        }
        else if (what < 34)
        {
            s.now_ms = 1000u + static_cast<uint32_t>(i) * 16u;
            p.screen->render(p.p, &s, rng.below(6) == 0, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
        }
        else if (what < 35)
            p.p->on_main_thread(p.p);
        else if (what < 36)
            loads = p.preset(list[static_cast<size_t>(rng.below(static_cast<int>(list.size())))].key.c_str()) && loads;
        else if (what < 37)
        {
            if (kept.size() < 4)
                kept.push_back(p.save());
            else
                kept[static_cast<size_t>(rng.below(4))] = p.save();
        }
        else if (what < 38 && ! kept.empty())
        {
            auto saved = kept[static_cast<size_t>(rng.below(static_cast<int>(kept.size())))];
            if (! saved.empty() && (i & 1))
                saved[0] = 1;
            loads = p.load(saved) && loads;
        }
        else
        {
            char text[64];
            double v = 0.0;
            const auto id = static_cast<clap_id>(1 + rng.below(count));
            p.params->get_value(p.p, id, &v);
            p.params->value_to_text(p.p, id, v, text, sizeof text);
            p.pages->count(p.p);
        }
        if (rng.below(4) == 0)
            std::this_thread::sleep_for(std::chrono::microseconds(rng.below(400)));
    }
    p.screen->on_close(p.p);
    stop = true;
    audio.join();
    check(loads, "states and presets load while it plays");
    check(bad == 0, "the sound stays in bounds while the other thread works: " + std::to_string(bad) + " bad frames");
}

void shots(const std::string& folder)
{
    uint32_t clock = 1000;
    const auto shot = [&](Plugin& p, const std::string& name) {
        Picture pic;
        auto s = pic.surface();
        sixteen_screen_rect_t dirty[SIXTEEN_SCREEN_MAX_DIRTY];
        for (int i = 0; i < 12; ++i)
        {
            s.now_ms = clock += 33;
            p.screen->render(p.p, &s, i == 0, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
        }
        writePng(folder + "/" + name + ".png", pic);
    };
    const auto page = [&](const char* preset, int tab, const char* name, std::vector<std::pair<const char*, double>> more = {}) {
        Plugin p;
        p.preset(preset);
        for (const auto& [param, value] : more)
            p.set(param, value);
        p.activate();
        p.screen->on_open(p.p, kW, kH);
        openPage(p, tab);
        p.run(44100 * 3 + 9000, music);
        shot(p, name);
    };
    page("slow-climb", kPlay, "play");
    page("slow-climb", kPlay, "smeared", {{"Smear", 0.85}, {"Feedback", 0.85}});
    page("slow-climb", kPlay, "shell", {{"Smear", 0.85}, {"Delay Sync", 0.0}, {"Delay", 0.35}, {"Shift", 0.08}, {"Feedback", 0.93}});
    page("ladder", kShift, "shift", {{"Sideband", 0.5}, {"Phase", 0.15}});
    page("soft-tape", kEcho, "echo");
    page("opening-door", kLfo, "lfo");
    page("sinking-ship", kPlay, "down");
    page("smoke-rings", kPlay, "rings");
    page("beat-tremolo", kPlay, "beat");
    page("ring", kPlay, "note");
}

void renders(const std::string& folder, const std::vector<PresetName>& list)
{
    const int64_t play = 44100 * 8, all = 44100 * 11;
    const Source source = [&](int64_t f, float& l, float& r) {
        if (f < play)
            music(f, l, r);
    };
    const auto rms = [&](const Audio& a) {
        double sum = 0.0;
        for (size_t k = 0; k < static_cast<size_t>(play); ++k)
            sum += static_cast<double>(a.l[k]) * a.l[k] + static_cast<double>(a.r[k]) * a.r[k];
        return 10.0 * std::log10(sum / (2.0 * static_cast<double>(play)) + 1e-12);
    };
    Audio dry;
    for (int64_t f = 0; f < all; ++f)
    {
        float l = 0.0f, r = 0.0f;
        source(f, l, r);
        dry.l.push_back(l);
        dry.r.push_back(r);
    }
    const double level = rms(dry);
    writeWav(folder + "/00 Without the effect.wav", dry);
    std::printf("%-28s peak %5.2f  rms %6.1f dB\n", "Without the effect", dry.peak(), level);
    for (size_t i = 0; i < list.size(); ++i)
    {
        Plugin p;
        p.preset(list[i].key.c_str());
        p.activate();
        const Audio a = p.run(all, source);
        char name[96];
        std::snprintf(name, sizeof name, "/%02zu %s.wav", i + 1, list[i].name.c_str());
        writeWav(folder + name, a);
        std::printf("%-28s peak %5.2f  rms %+6.1f dB  end %6.3f\n", list[i].name.c_str(), a.peak(), rms(a) - level, a.peak(static_cast<size_t>(all) - 22050));
    }
}

// ---- The sound, to the last bit -------------------------------------------------------------------------------------
//
// The sound is locked: a change that is meant to make the plug-in faster must not alter one sample. The scenes are each
// preset with its knobs turned halfway through, and patches made of random numbers, at several sample rates and levels, in
// blocks of all sizes. What feeds them uses nothing that a system's library could round in another way.

struct LockScene
{
    std::string name;
    std::string preset;
    uint32_t seed = 0;
    double rate = 44100.0;
    enum Kind { kPlain, kLong, kRests, kHigh, kZero } kind = kPlain;
};
std::vector<LockScene> lockScenes(const std::vector<PresetName>& list)
{
    std::vector<LockScene> scenes;
    for (size_t i = 0; i < list.size(); ++i)
        scenes.push_back({list[i].key, list[i].key, 1000 + static_cast<uint32_t>(i), 44100.0});
    for (uint32_t i = 0; i < 71; ++i)
        scenes.push_back({"patch-" + std::to_string(i + 1), "", 2000 + 7 * i, i % 8 == 5 ? 48000.0 : i % 16 == 9 ? 96000.0 : i % 16 == 2 ? 88200.0 : 44100.0});
    // Long enough to go round the delay line, at tempos where the longest time does not fit; with rests in which everything
    // fades away; and shifts beyond half the sample rate.
    for (uint32_t i = 0; i < 6; ++i)
        scenes.push_back({"long-" + std::to_string(i + 1), "", 3000 + 7 * i, 44100.0, LockScene::kLong});
    for (uint32_t i = 0; i < 4; ++i)
        scenes.push_back({"rests-" + std::to_string(i + 1), "", 4000 + 7 * i, 44100.0, LockScene::kRests});
    for (uint32_t i = 0; i < 4; ++i)
        scenes.push_back({"high-" + std::to_string(i + 1), "", 5000 + 7 * i, i == 3 ? 48000.0 : 44100.0, LockScene::kHigh});
    // SHIFT stands at 0, leaves it and comes back.
    for (uint32_t i = 0; i < 12; ++i)
        scenes.push_back({"zero-" + std::to_string(i + 1), "", 6000 + 7 * i, i == 5 ? 48000.0 : 44100.0, LockScene::kZero});
    return scenes;
}
Audio lockRun(const LockScene& scene, bool original)
{
    Rng rng{scene.seed * 2654435761u + 1u};
    Plugin p;
    p.obeySleep = false;
    p.inPlace = scene.seed & 1;
    const int64_t frames = scene.kind == LockScene::kLong ? 180000 : scene.kind == LockScene::kRests ? 150000 : scene.preset.empty() ? 40000 : 66150;
    std::vector<Timed> events;
    const auto number = [&](const clap_param_info_t& info) {
        const double x = rng.below(8) == 0 ? rng.below(2) : rng.below(4097) / 4096.0, v = info.min_value + x * (info.max_value - info.min_value);
        return info.flags & CLAP_PARAM_IS_STEPPED ? static_cast<double>(static_cast<int>(v + 0.5)) : v;
    };
    const uint32_t count = p.params->count(p.p);
    std::vector<clap_param_info_t> infos(count);
    for (uint32_t i = 0; i < count; ++i)
        p.params->get_info(p.p, i, &infos[i]);
    if (! scene.preset.empty())
        check(p.preset(scene.preset.c_str()), scene.name + ": loads");
    else
    {
        for (const auto& info : infos)
            events.push_back(setParam(0, info.id, number(info)));
        p.tempo = 60.0 + rng.below(140);
        p.playing = rng.below(4) != 0;
    }
    if (scene.kind == LockScene::kLong)
    {
        p.tempo = 30.0 + 7.0 * (scene.seed % 5);
        for (const auto& [name, v] : {std::pair<const char*, double>{"Delay Sync", 1.0}, {"Delay", 1.0}, {"Feedback", 0.9}, {"Mix", 0.6}, {"Smear", scene.seed & 1 ? 1.0 : 0.0}})
            events.push_back(setParam(0, p.id(name), v));
    }
    else if (scene.kind == LockScene::kRests)
        for (const auto& [name, v] : {std::pair<const char*, double>{"Delay Sync", 0.0}, {"Delay", 0.4}, {"Feedback", 0.1}, {"Mix", 0.6}, {"Smear", scene.seed & 1 ? 0.3 : 0.0}})
            events.push_back(setParam(0, p.id(name), v));
    else if (scene.kind == LockScene::kHigh)
        for (const auto& [name, v] : {std::pair<const char*, double>{"Range", scene.seed & 1 ? 3.0 : 1.0}, {"Shift", 1.0}, {"LFO Amount", 1.0}, {"LFO Target", 0.0}, {"LFO Rate", 0.6}, {"Mix", 0.8}})
            events.push_back(setParam(0, p.id(name), v));
    else if (scene.kind == LockScene::kZero)
    {
        const double lengths[4] = {0.0, 0.1, 0.4, 0.7};
        for (const auto& [name, v] : {std::pair<const char*, double>{"Shift", 0.0}, {"Phase", 0.0}, {"Range", scene.seed & 2 ? 0.0 : 1.0}, {"Delay Sync", 0.0}, {"Delay", lengths[scene.seed % 4]}, {"LFO Target", 2.0 + scene.seed % 3}, {"Mix", 0.7}})
            events.push_back(setParam(0, p.id(name), v));
        for (const auto& [at, v] : {std::pair<int, double>{9001, 0.3}, {14003, 0.0}, {20011, -0.8}, {20500, 0.0}})
            events.push_back(setParam(at, p.id("Shift"), v));
    }
    const auto from = static_cast<int>(scene.kind != LockScene::kPlain ? frames * 3 / 4 : scene.preset.empty() ? 6000 : frames / 2);
    for (int i = 0; i < 12; ++i)
        events.push_back(setParam(from + rng.below(static_cast<int>(frames) - from), infos[static_cast<size_t>(rng.below(static_cast<int>(count)))].id, 0.0));
    for (size_t i = events.size() - 12; i < events.size(); ++i)
        for (const auto& info : infos)
            if (info.id == events[i].e.param.param_id)
                events[i].e.param.value = number(info);
    for (int i = 0; i < 3; ++i)
        events.push_back(note(rng.below(static_cast<int>(frames)), CLAP_EVENT_NOTE_ON, (scene.kind == LockScene::kHigh ? 70 : 40) + rng.below(50), i));

    // Three tones, a drum and noise; loud in every fifth patch, and silent for a while.
    const float gain = scene.preset.empty() && scene.seed % 5 == 0 ? 3.0f : 0.4f;
    uint32_t phase[3] = {}, noise = scene.seed | 1u;
    const uint32_t step[3] = {21432101u + 1000u * (scene.seed % 977u), 48123457u, 193877777u};
    float drum = 0.0f;
    const Source source = [&](int64_t f, float& l, float& r) {
        float t[3];
        for (int i = 0; i < 3; ++i)
        {
            phase[i] += step[i];
            const float x = static_cast<float>(static_cast<int32_t>(phase[i])) * (1.0f / 2147483648.0f);
            t[i] = 2.0f * (x < 0.0f ? -x : x) - 1.0f;
        }
        noise = noise * 1664525u + 1013904223u;
        if (f % 11025 == 0)
            drum = 1.0f;
        drum = drum * 0.9990234375f;
        const float n = drum * static_cast<float>(static_cast<int32_t>(noise)) * (1.0f / 2147483648.0f);
        const bool rest = scene.kind == LockScene::kRests ? f % 60000 > 6000 : f % 30000 > 24000;
        l = rest ? 0.0f : gain * (0.4f * t[0] + 0.2f * t[2] + 0.4f * n);
        r = rest ? 0.0f : gain * (0.4f * t[1] + 0.2f * t[2] + 0.4f * n);
    };
    if (original)
    {
        // Version 1 used the same parameter records, with the original Smear spacing.
        auto saved = p.save();
        check(saved.size() == 3 + count * 12 && saved.front() == 2, scene.name + ": current state format");
        if (! saved.empty())
        {
            saved.front() = 1;
            check(p.load(saved) && p.save() == saved, scene.name + ": preserve version 1");
        }
    }
    p.activate(scene.rate);
    return p.run(frames, source, events, {64, 64, 64, 1, 63, 64, 40, 24, 64, 7, 57, 64, 33, 31, 128, 3});
}
void lock(const std::string& file, const std::string& folder, const std::vector<PresetName>& list, bool anew, bool original)
{
    std::map<std::string, std::string> kept;
    if (std::FILE* f = file.empty() || anew ? nullptr : std::fopen(file.c_str(), "r"))
    {
        char name[64], hash[64];
        while (std::fscanf(f, "%63s %63s", name, hash) == 2)
            kept[name] = hash;
        std::fclose(f);
    }
    if (kept.empty() && folder.empty() && ! anew)
        return check(false, "there is no " + file + " to compare with");
    std::string lines;
    for (const LockScene& scene : lockScenes(list))
    {
        if (! mine())
            continue;
        const Audio a = lockRun(scene, original);
        check(a.finite(), scene.name + ": finite");
        if (! folder.empty())
        {
            std::FILE* f = std::fopen((folder + "/" + scene.name + ".raw").c_str(), "wb");
            std::fwrite(a.l.data(), 4, a.l.size(), f);
            std::fwrite(a.r.data(), 4, a.r.size(), f);
            std::fclose(f);
            continue;
        }
        uint64_t h = 14695981039346656037ull;
        for (const auto* side : {&a.l, &a.r})
            for (const float x : *side)
            {
                uint32_t w;
                std::memcpy(&w, &x, sizeof w);
                h = (h ^ w) * 1099511628211ull;
            }
        char text[32];
        std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(h));
        if (kept.empty())
            lines += scene.name + " " + text + "\n";
        else
            check(kept[scene.name] == text, scene.name + ": the sound is another one (" + text + ", locked " + kept[scene.name] + ")");
    }
    if (kept.empty() && folder.empty() && gParts > 1) // a part of a new lock: whoever started the parts puts them together
    {
        size_t at = 0;
        for (size_t end; (end = lines.find('\n', at)) != std::string::npos; at = end + 1)
            std::printf("new: %s\n", lines.substr(at, end - at).c_str());
    }
    else if (kept.empty() && folder.empty())
        if (std::FILE* f = std::fopen(file.c_str(), "w"))
        {
            std::fputs(lines.c_str(), f);
            std::fclose(f);
            std::printf("wrote %s\n", file.c_str());
        }
}
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
        return 2;
    std::string path = argv[1];
    void* lib = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (! lib)
    {
        std::printf("%s\n", dlerror());
        return 1;
    }
    const auto* entry = static_cast<const clap_plugin_entry_t*>(dlsym(lib, "clap_entry"));
    if (! entry || ! entry->init(path.c_str()))
        return 1;
    gFactory = static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    gPresets = static_cast<const clap_preset_discovery_factory_t*>(entry->get_factory(CLAP_PRESET_DISCOVERY_FACTORY_ID));
    if (! gFactory || ! gPresets || gFactory->get_plugin_count(gFactory) != 1)
        return 1;
    const clap_plugin_descriptor_t* d = gFactory->get_plugin_descriptor(gFactory, 0);
    gId = d->id;
    check(! std::strcmp(d->version, SPIRALS_VERSION), "the version");
    const std::vector<PresetName> list = presetList();
    const std::string what = argc > 3 ? argv[2] : "";
    if (what == "--shots")
        shots(argv[3]);
    else if (what == "--render")
        renders(argv[3], list);
    else if (what == "--lock" || what == "--legacy-lock" || what == "--new-lock" || what == "--raw")
    {
        if (argc > 6 && ! std::strcmp(argv[4], "--part"))
            choosePart(argv[5], argv[6]);
        lock(what == "--raw" ? "" : argv[3], what == "--raw" ? argv[3] : "", list, what == "--new-lock", what == "--legacy-lock");
    }
    else if (what == "--threads")
        testThreads(list, std::atoi(argv[3]));
    else
    {
        if (what == "--part")
            choosePart(argv[3], argc > 4 ? argv[4] : "1");
        const std::function<void()> tests[] = {testDescription, testTexts, testHosts, testSleep, testNotes, testInSilence, testLoadUnderFinger, testNonsense, testHostCalls, testPainting, testTouch,
                                               [&] { testThreads(list, 3000); }};
        for (const auto& test : tests)
            if (mine())
                test();
        // These take turns inside.
        testState(list);
        testPresetsAndSplits(list);
    }
    entry->deinit();
    std::printf("%d checks, %d failed\n", gChecks.load(), gFailed.load());
    return gFailed ? 1 : 0;
}
