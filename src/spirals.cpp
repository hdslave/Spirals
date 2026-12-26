// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
#include "spirals.h"

#include "plugins.h"

#include <cstring>
#include <new>

namespace spirals
{

namespace
{
const char* const kFeatures[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, CLAP_PLUGIN_FEATURE_DELAY, CLAP_PLUGIN_FEATURE_FREQUENCY_SHIFTER,
                                 CLAP_PLUGIN_FEATURE_STEREO, nullptr};
} // namespace

const clap_plugin_descriptor_t kDescriptor = {
    CLAP_VERSION_INIT,
    "com.hdslave.spirals",
    "Spirals",
    "hdslave",
    "https://github.com/hdslave",
    "",
    "",
    SPIRALS_VERSION,
    "An echo with a frequency shifter in its feedback: repeats that climb, sink, swirl, ring and wash out",
    kFeatures};

namespace
{
const PluginDef kDef = {&kDescriptor, kParamTable, kParams, kPageTable, kPages, true, 1};

Spirals& self(const clap_plugin_t* p) { return *static_cast<Spirals*>(PluginBase::from(p)); }
} // namespace

const clap_plugin_t* createPlugin(const clap_host_t* host)
{
    auto* p = new (std::nothrow) Spirals(host);
    return p ? p->clapPlugin() : nullptr;
}

Spirals::Spirals(const clap_host_t* host) : PluginBase(host, kDef)
{
    static_assert(kParams <= kMaxParams, "raise kMaxParams in plugin_base.h");
    for (uint32_t i = 0; i < kParams; ++i)
        apply(i, value(i));
}

void Spirals::apply(uint32_t index, double value)
{
    Controls& c = engine_.controls;
    const auto v = static_cast<float>(value);
    const int choice = static_cast<int>(value + 0.5);
    switch (index)
    {
    case pRange: c.range = choice; break;
    case pShift: c.shift = v; break;
    case pAntiReflect: c.antiReflect = choice != 0; break;
    case pPhase: c.phase = v; break;
    case pSideband: c.sideband = v; break;
    case pDelay: c.delay = v; break;
    case pDelaySync: c.delaySync = choice != 0; break;
    case pFeedback: c.feedback = v; break;
    case pCross: c.cross = choice != 0; break;
    case pHighPass: c.highPass = v; break;
    case pLowPass: c.lowPass = v; break;
    case pSmear: c.smear = v; break;
    case pMix: c.mix = v; break;
    case pShape: c.shape = choice; break;
    case pRate: c.rate = v; break;
    case pRateSync: c.lfoSync = choice != 0; break;
    case pAmount: c.amount = v; break;
    case pStereo: c.stereo = choice != 0; break;
    case pTarget: c.target = choice; break;
    default: break;
    }
    if (index == pFeedback && ready_)
    {
        tail_.store(engine_.tail(), std::memory_order_relaxed);
        tailMoved_ = true;
    }
}

void Spirals::onParamChanged(uint32_t index, double value)
{
    apply(index, value);
    if (index == pRange || index == pDelaySync || index == pRateSync)
        textsChanged();
    if (screenOpen_.load(std::memory_order_relaxed))
        screenChanged(); // also when it is silent, and nothing else asks for a picture
}

void Spirals::valueText(uint32_t index, double value, char* out, uint32_t size) const
{
    if (index == pShift)
        shiftText(value, choice(pRange), out, size);
    else if (index == pDelay)
        delayText(value, on(pDelaySync), out, size);
    else if (index == pRate)
        rateText(value, on(pRateSync), out, size);
    else
        PluginBase::valueText(index, value, out, size);
}

bool Spirals::textValue(uint32_t index, const char* text, double* value) const
{
    if (index == pShift)
        return shiftFrom(text, choice(pRange), value);
    if (index == pDelay)
        return delayFrom(text, on(pDelaySync), value);
    if (index == pRate)
        return rateFrom(text, on(pRateSync), value);
    return PluginBase::textValue(index, text, value);
}

// ---- Processing -------------------------------------------------------------------------------------------------

bool Spirals::onActivate(double sampleRate)
{
    if (! (sampleRate >= 8000.0 && sampleRate <= 400000.0))
        return false;
    for (uint32_t i = 0; i < kParams; ++i)
        apply(i, value(i));
    if (! hostTail_ && host_->get_extension)
        hostTail_ = static_cast<const clap_host_tail_t*>(host_->get_extension(host_, CLAP_EXT_TAIL));
    if (! ready_ || readyRate_ != sampleRate)
    {
        ready_ = engine_.init(sampleRate);
        readyRate_ = sampleRate;
    }
    else
        engine_.reset();
    if (! ready_)
        return false;
    tail_.store(engine_.tail(), std::memory_order_relaxed);
    tailMoved_ = false;
    return true;
}

clap_process_status Spirals::onProcess(const clap_process_t* p)
{
    if (p->audio_outputs_count < 1 || ! p->audio_outputs[0].data32 || p->audio_outputs[0].channel_count < 1 ||
        ! p->audio_outputs[0].data32[0])
        return CLAP_PROCESS_ERROR;

    // An input that is missing is silent; one channel feeds both sides.
    const float *inL = nullptr, *inR = nullptr;
    if (p->audio_inputs_count > 0 && p->audio_inputs[0].data32 && p->audio_inputs[0].channel_count > 0 && p->audio_inputs[0].data32[0])
    {
        inL = inR = p->audio_inputs[0].data32[0];
        if (p->audio_inputs[0].channel_count > 1 && p->audio_inputs[0].data32[1])
            inR = p->audio_inputs[0].data32[1];
    }
    float* const outL = p->audio_outputs[0].data32[0];
    float* const outR = p->audio_outputs[0].channel_count > 1 ? p->audio_outputs[0].data32[1] : nullptr;

    double beat = 0.0, perFrame = 2.0 / sampleRate_;
    bool playing = false;
    if (const clap_event_transport_t* t = p->transport)
    {
        if ((t->flags & CLAP_TRANSPORT_HAS_TEMPO) && t->tempo > 0.0)
            perFrame = std::min(std::max(t->tempo, 1.0), 10000.0) / (60.0 * sampleRate_);
        if (t->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE)
        {
            beat = static_cast<double>(t->song_pos_beats) / static_cast<double>(CLAP_BEATTIME_FACTOR);
            playing = (t->flags & CLAP_TRANSPORT_IS_PLAYING) != 0;
        }
    }
    const bool open = screenOpen_.load(std::memory_order_relaxed);
    if (perFrame != perFrame_)
    {
        perFrame_ = perFrame;
        if (open) // it shows times in the song's tempo
            screenChanged();
    }
    const auto noteOn = [&](int key) {
        engine_.noteOn(key);
        if (open && choice(pRange) == kNote)
            screenChanged();
    };
    slices(
        p,
        [&](uint32_t from, uint32_t to) {
            // The host's blocks are no longer than this. One on a desktop computer may give more.
            static constexpr float kSilence[kMaxFrames] = {};
            float spare[kMaxFrames];
            for (uint32_t end; from < to; from = end)
            {
                end = std::min(to, from + kMaxFrames);
                engine_.process(inL ? inL + from : kSilence, inR ? inR + from : kSilence, outL + from, outR ? outR + from : spare,
                                static_cast<int>(end - from), {beat + from * perFrame, perFrame, playing});
            }
        },
        [&](const clap_event_header_t* e) {
            if (e->space_id != CLAP_CORE_EVENT_SPACE_ID || paramEvent(e))
                return;
            if (e->type == CLAP_EVENT_NOTE_ON)
            {
                const int key = reinterpret_cast<const clap_event_note_t*>(e)->key;
                if (key >= 0 && key < 128)
                    noteOn(key);
            }
            else if (e->type == CLAP_EVENT_MIDI)
            {
                const uint8_t* m = reinterpret_cast<const clap_event_midi_t*>(e)->data;
                if ((m[0] & 0xf0) == 0x90 && m[2] > 0)
                    noteOn(m[1] & 0x7f);
            }
        });
    if (tailMoved_)
    {
        tailMoved_ = false;
        if (hostTail_ && hostTail_->changed)
            hostTail_->changed(host_);
    }

    if (open)
    {
        // The picture moves about thirty times a second, while there is something to hear.
        sinceDrawn_ += p->frames_count;
        if (sinceDrawn_ >= static_cast<uint32_t>(sampleRate_) / 30)
        {
            sinceDrawn_ = 0;
            stillFor_ = view().level.load(std::memory_order_relaxed) > 1e-4f ? 0 : std::min(stillFor_ + 1, 1000u);
            if (stillFor_ < 30)
                screenChanged();
        }
    }
    return engine_.resting() ? CLAP_PROCESS_SLEEP : CLAP_PROCESS_CONTINUE;
}

// ---- Extensions -------------------------------------------------------------------------------------------------

void Spirals::screenOpen(bool open)
{
    screenOpen_.store(open, std::memory_order_relaxed);
    screenRendered(); // a request made while the page was closed must not block the next one
}

// Notes only matter to the Note range, and only their pitch does.
const clap_plugin_note_ports_t Spirals::kNotePorts = {
    [](const clap_plugin_t*, bool input) -> uint32_t { return input ? 1 : 0; },
    [](const clap_plugin_t*, uint32_t index, bool input, clap_note_port_info_t* info) {
        if (! input || index != 0 || ! info)
            return false;
        *info = {0, CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI, CLAP_NOTE_DIALECT_CLAP, "Notes"};
        return true;
    }};
const clap_plugin_tail_t Spirals::kTail = {[](const clap_plugin_t* p) -> uint32_t { return self(p).tail_.load(std::memory_order_relaxed); }};
const clap_plugin_preset_load_t Spirals::kPresetLoad = {[](const clap_plugin_t* p, uint32_t kind, const char* location, const char* key) {
    return kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN && ! location && key && self(p).loadPreset(key);
}};

const void* Spirals::onExtension(const char* id)
{
    if (! std::strcmp(id, CLAP_EXT_NOTE_PORTS))
        return &kNotePorts;
    if (! std::strcmp(id, CLAP_EXT_TAIL))
        return &kTail;
    if (! std::strcmp(id, CLAP_EXT_PRESET_LOAD) || ! std::strcmp(id, CLAP_EXT_PRESET_LOAD_COMPAT))
        return &kPresetLoad;
    if (! std::strcmp(id, SIXTEEN_EXT_SCREEN))
        return &SpiralsScreen::kVersion2;
    if (! std::strcmp(id, SIXTEEN_EXT_SCREEN_V1))
        return &SpiralsScreen::kVersion1;
    return nullptr;
}

} // namespace spirals
