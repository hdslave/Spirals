// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
//
// The bundled presets, and how the host finds them (clap.preset-discovery) and loads them (clap.preset-load). Projects
// may store a preset's key: never change one.
#include "dsp/laws.h"
#include "spirals.h"
#include "plugins.h"

#include <cstring>
#include <new>

namespace spirals
{

namespace
{
struct Preset
{
    const char *key, *name;
    void (*set)(double* v); // what it changes from the defaults
};

// What a control should be, in its own units.
double fine(double hertz) { return shiftKnob(hertz, false); }
double wide(double hertz) { return shiftKnob(hertz, true); }
double ms(double t) { return delayKnob(t * 0.001); }
double cut(double hertz) { return lowPassKnob(hertz); }
double low(double hertz) { return highPassKnob(hertz); }
double hertz(double f) { return rateKnob(f); }
double stepIn(const char* text, const char* (*name)(int), int steps)
{
    for (int i = 0; i < steps; ++i)
        if (! std::strcmp(name(i), text))
            return knobOf(i, steps);
    return 0.0;
}
double beats(const char* text) { return stepIn(text, delayStepText, kDelaySteps); }
double every(const char* text) { return stepIn(text, rateStepText, kRateSteps); }
void time(double* v, double t)
{
    v[pDelaySync] = 0;
    v[pDelay] = ms(t);
}
void lfo(double* v, int target, int shape, double amount, double f)
{
    v[pTarget] = target;
    v[pShape] = shape;
    v[pAmount] = amount;
    v[pRate] = hertz(f);
}
void lfo(double* v, int target, int shape, double amount, const char* length)
{
    lfo(v, target, shape, amount, 0.0);
    v[pRateSync] = 1;
    v[pRate] = every(length);
}

const Preset kPresets[] = {
    // Echoes
    {"plain-echo", "Plain Echo", [](double*) {}},
    {"side-to-side", "Side to Side", [](double* v) {
         v[pDelay] = beats("1/8D"), v[pCross] = 1, v[pFeedback] = 0.55, v[pLowPass] = cut(7000), v[pHighPass] = low(180), v[pMix] = 0.38;
         lfo(v, kToShift, kSine, 0.06, 0.0); // a hair up on one side, down on the other: it opens to both sides
         v[pStereo] = 1;
     }},
    {"soft-tape", "Soft Tape", [](double* v) {
         v[pDelay] = beats("1/4"), v[pFeedback] = 0.58, v[pLowPass] = cut(3200), v[pHighPass] = low(140), v[pSmear] = 0.12, v[pMix] = 0.42;
         lfo(v, kToDelay, kSine, 0.07, 0.7);
     }},
    {"smoke-rings", "Smoke Rings", [](double* v) {
         v[pDelay] = beats("1/8D"), v[pFeedback] = 0.72, v[pSmear] = 0.45, v[pLowPass] = cut(4200), v[pHighPass] = low(220), v[pCross] = 1, v[pMix] = 0.42;
     }},
    // Repeats that move
    {"slow-climb", "Slow Climb", [](double* v) {
         v[pShift] = fine(14), v[pDelay] = beats("1/8"), v[pFeedback] = 0.72, v[pLowPass] = cut(9000), v[pHighPass] = low(120), v[pMix] = 0.45;
     }},
    {"sinking-ship", "Sinking Ship", [](double* v) {
         v[pShift] = fine(-22), v[pDelay] = beats("1/8D"), v[pFeedback] = 0.76, v[pAntiReflect] = 1, v[pLowPass] = cut(6000), v[pSmear] = 0.2, v[pMix] = 0.45;
     }},
    {"ladder", "Ladder", [](double* v) {
         v[pShift] = fine(110), v[pDelay] = beats("1/16"), v[pFeedback] = 0.8, v[pHighPass] = low(150), v[pMix] = 0.4;
     }},
    {"forever-up", "Forever Up", [](double* v) {
         v[pShift] = fine(7), v[pDelay] = beats("1/16"), v[pFeedback] = 0.96, v[pSmear] = 0.55, v[pLowPass] = cut(8000), v[pHighPass] = low(250), v[pAntiReflect] = 1, v[pMix] = 0.5;
     }},
    {"forever-down", "Forever Down", [](double* v) {
         v[pShift] = fine(-9), v[pDelay] = beats("1/16"), v[pFeedback] = 0.96, v[pSmear] = 0.55, v[pLowPass] = cut(8000), v[pHighPass] = low(90), v[pAntiReflect] = 1, v[pMix] = 0.5;
     }},
    // Chorus, phasing, flanging
    {"two-ways", "Two Ways", [](double* v) {
         time(v, 14), v[pFeedback] = 0.0, v[pMix] = 0.5;
         lfo(v, kToShift, kSine, 0.075, 0.0);
         v[pStereo] = 1;
     }},
    {"slow-ensemble", "Slow Ensemble", [](double* v) {
         time(v, 9), v[pFeedback] = 0.18, v[pSmear] = 0.08, v[pMix] = 0.5, v[pHighPass] = low(120);
         lfo(v, kToDelay, kSine, 0.3, 0.45);
         v[pStereo] = 1;
     }},
    {"barber-up", "Barber Up", [](double* v) { time(v, 2.4), v[pShift] = fine(0.35), v[pFeedback] = 0.6, v[pMix] = 0.44; }},
    {"barber-down", "Barber Down", [](double* v) { time(v, 2.4), v[pShift] = fine(-0.35), v[pFeedback] = 0.6, v[pMix] = 0.44; }},
    {"turning-phase", "Turning Phase", [](double* v) {
         time(v, 0.02), v[pRange] = kBeat, v[pShift] = 0.4, v[pSmear] = 0.03, v[pFeedback] = 0.55, v[pMix] = 0.5; // one bar
     }},
    // Rooms
    {"steel-plate", "Steel Plate", [](double* v) {
         time(v, 23), v[pSmear] = 1.0, v[pFeedback] = 0.8, v[pLowPass] = cut(6500), v[pHighPass] = low(200), v[pCross] = 1, v[pMix] = 0.35;
         lfo(v, kToShift, kSine, 0.03, 0.0);
         v[pStereo] = 1;
     }},
    {"rising-room", "Rising Room", [](double* v) {
         time(v, 60), v[pSmear] = 0.95, v[pFeedback] = 0.84, v[pShift] = fine(5), v[pLowPass] = cut(9000), v[pHighPass] = low(260), v[pCross] = 1, v[pMix] = 0.42;
     }},
    {"cellar", "Cellar", [](double* v) {
         time(v, 48), v[pSmear] = 0.8, v[pFeedback] = 0.82, v[pShift] = fine(-3), v[pLowPass] = cut(1800), v[pMix] = 0.42, v[pAntiReflect] = 1;
     }},
    {"tuned-cloud", "Tuned Cloud", [](double* v) {
         time(v, 7.63), v[pSmear] = 0.7, v[pFeedback] = 0.93, v[pLowPass] = cut(5000), v[pHighPass] = low(150), v[pMix] = 0.4; // rings at C3
     }},
    // Metal, bells, radios
    {"bell-metal", "Bell Metal", [](double* v) {
         time(v, 3.1), v[pRange] = kWide, v[pShift] = wide(310), v[pFeedback] = 0.7, v[pLowPass] = cut(9000), v[pMix] = 0.38;
     }},
    {"ring", "Ring", [](double* v) {
         time(v, 0.02), v[pRange] = kNote, v[pSideband] = 0.0, v[pFeedback] = 0.0, v[pMix] = 0.7;
     }},
    {"lost-station", "Lost Station", [](double* v) {
         time(v, 80), v[pRange] = kWide, v[pShift] = wide(620), v[pFeedback] = 0.45, v[pHighPass] = low(320), v[pLowPass] = cut(4500), v[pSmear] = 0.15, v[pMix] = 0.6;
         lfo(v, kToShift, kRandom, 0.08, 0.9);
     }},
    // In step with the song
    {"beat-tremolo", "Beat Tremolo", [](double* v) {
         time(v, 0.02), v[pRange] = kBeat, v[pShift] = 0.6, v[pSideband] = 0.0, v[pFeedback] = 0.0, v[pMix] = 1.0; // 1/4: two swells in each beat
     }},
    {"throwing-dice", "Throwing Dice", [](double* v) {
         v[pDelay] = beats("1/16"), v[pRange] = kWide, v[pFeedback] = 0.55, v[pCross] = 1, v[pMix] = 0.4, v[pAntiReflect] = 1;
         lfo(v, kToShift, kRandom, 0.55, "1/16");
     }},
    {"opening-door", "Opening Door", [](double* v) {
         v[pDelay] = beats("1/8"), v[pFeedback] = 0.68, v[pLowPass] = cut(1100), v[pMix] = 0.5, v[pSmear] = 0.15;
         lfo(v, kToLowPass, kSine, 0.5, "1 bar");
     }},
    {"pulled-tape", "Pulled Tape", [](double* v) {
         v[pDelay] = beats("1/8"), v[pFeedback] = 0.6, v[pLowPass] = cut(7000), v[pMix] = 0.5;
         lfo(v, kToDelay, kSquare, 0.42, "1/2");
     }},
};

const clap_preset_discovery_provider_descriptor_t kProvider = {CLAP_VERSION_INIT, "com.hdslave.spirals-presets", "Spirals", "hdslave"};

struct Provider
{
    clap_preset_discovery_provider_t clap;
    const clap_preset_discovery_indexer_t* indexer;
};

bool providerInit(const clap_preset_discovery_provider_t* p)
{
    const auto* indexer = static_cast<Provider*>(p->provider_data)->indexer;
    const clap_preset_discovery_location_t location = {CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT, "Spirals",
                                                       CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr};
    return indexer->declare_location(indexer, &location);
}

void providerDestroy(const clap_preset_discovery_provider_t* p) { delete static_cast<Provider*>(p->provider_data); }

bool providerMetadata(const clap_preset_discovery_provider_t*, uint32_t kind, const char* location,
                      const clap_preset_discovery_metadata_receiver_t* receiver)
{
    if (kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN || location != nullptr)
        return false;
    const clap_universal_plugin_id_t plugin = {"clap", kDescriptor.id};
    for (const Preset& preset : kPresets)
    {
        if (! receiver->begin_preset(receiver, preset.name, preset.key))
            break; // the host wants no more
        receiver->add_plugin_id(receiver, &plugin);
        receiver->set_flags(receiver, CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
    }
    return true;
}

const void* providerExtension(const clap_preset_discovery_provider_t*, const char*) { return nullptr; }

uint32_t factoryCount(const clap_preset_discovery_factory_t*) { return 1; }

const clap_preset_discovery_provider_descriptor_t* factoryDescriptor(const clap_preset_discovery_factory_t*, uint32_t index)
{
    return index == 0 ? &kProvider : nullptr;
}

const clap_preset_discovery_provider_t* factoryCreate(const clap_preset_discovery_factory_t*,
                                                      const clap_preset_discovery_indexer_t* indexer, const char* id)
{
    if (! indexer || std::strcmp(id, kProvider.id) != 0)
        return nullptr;
    auto* p = new (std::nothrow) Provider{};
    if (! p)
        return nullptr;
    p->indexer = indexer;
    p->clap = {&kProvider, p, providerInit, providerDestroy, providerMetadata, providerExtension};
    return &p->clap;
}
} // namespace

const clap_preset_discovery_factory_t kPresetDiscoveryFactory = {factoryCount, factoryDescriptor, factoryCreate};

bool Spirals::loadPreset(const char* key)
{
    for (const Preset& preset : kPresets)
    {
        if (std::strcmp(preset.key, key) != 0)
            continue;
        double values[kParams];
        for (uint32_t i = 0; i < kParams; ++i)
            values[i] = kParamTable[i].def;
        preset.set(values);
        setAllFromMain(values);
        wake();
        if (hostParams_)
            hostParams_->rescan(host_, CLAP_PARAM_RESCAN_VALUES);
        if (hostPresetLoad_)
            hostPresetLoad_->loaded(host_, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key);
        return true;
    }
    if (hostPresetLoad_)
        hostPresetLoad_->on_error(host_, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key, 0, "no such preset");
    return false;
}

} // namespace spirals
