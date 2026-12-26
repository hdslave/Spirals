// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
#include "params.h"

#include "dsp/laws.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <strings.h>

namespace spirals
{

namespace
{
const char* const kRangeNames[] = {"Fine", "Wide", "Beat", "Note"};
const char* const kOffOn[] = {"Off", "On"};
const char* const kShapeNames[] = {"Sine", "Saw", "Square", "Random"};
const char* const kTargetNames[] = {"Shift", "Phase", "Low-Pass", "Delay"};
const char* const kCycleNames[] = {"Off", "8 bars", "4 bars", "2 bars", "1 bar", "1/2", "1/4", "1/8", "1/16", "1/32", "1/64"};
const char* const kDelayNames[] = {"1/128", "1/64T", "1/64", "1/32T", "1/64D", "1/32", "1/16T", "1/32D", "1/16",
                                   "1/8T",  "1/16D", "1/8",  "1/4T",  "1/8D",  "1/4",  "1/2T",  "1/4D",  "1/2"};
const char* const kRateNames[] = {"8 bars", "4 bars", "2 bars", "1 bar", "1/2D",  "1/2",   "1/4D", "1/2T",  "1/4",
                                  "1/8D",   "1/4T",   "1/8",    "1/16D", "1/8T",  "1/16",  "1/16T", "1/32", "1/64"};
static_assert(std::size(kRangeNames) == kRanges && std::size(kShapeNames) == kShapes && std::size(kTargetNames) == kTargets, "names");
static_assert(std::size(kCycleNames) == kCycles + 1 && std::size(kDelayNames) == kDelaySteps && std::size(kRateNames) == kRateSteps, "names");

struct Names
{
    const char* const* at;
    int count;
};
template <size_t N> constexpr Names names(const char* const (&list)[N]) { return {list, static_cast<int>(N)}; }

Names namesOf(uint32_t p)
{
    switch (p)
    {
    case pRange: return names(kRangeNames);
    case pAntiReflect:
    case pDelaySync:
    case pCross:
    case pRateSync:
    case pStereo: return names(kOffOn);
    case pShape: return names(kShapeNames);
    case pTarget: return names(kTargetNames);
    default: return {nullptr, 0};
    }
}

// The place of a name in a list, or -1.
int find(Names n, const char* text)
{
    while (*text == ' ')
        ++text;
    size_t length = std::strlen(text);
    while (length > 0 && text[length - 1] == ' ')
        --length;
    for (int i = 0; i < n.count; ++i)
        if (std::strlen(n.at[i]) == length && ! strncasecmp(n.at[i], text, length))
            return i;
    return -1;
}

bool number(const char* text, double* out, const char** rest)
{
    char* end = nullptr;
    *out = std::strtod(text, &end);
    if (end == text || ! std::isfinite(*out))
        return false;
    while (*end == ' ')
        ++end;
    *rest = end;
    return true;
}
// A frequency: "440", "440 Hz", "1.2 kHz", "1.2k"
bool hertzFrom(const char* text, double* out)
{
    const char* rest;
    if (! number(text, out, &rest))
        return false;
    if (*rest == 'k' || *rest == 'K')
        *out *= 1000.0;
    return true;
}
void hertzTo(double f, char* out, uint32_t size, bool sign = false)
{
    const double a = std::fabs(f);
    const bool k = a >= 999.5;
    const double v = k ? f / 1000.0 : f, b = std::fabs(v);
    const int places = k ? (b < 9.995 ? 2 : 1) : b < 9.995 ? 2 : b < 99.95 ? 1 : 0;
    std::snprintf(out, size, sign && a > 0.0 ? "%+.*f %s" : "%.*f %s", places, v, k ? "kHz" : "Hz");
}

// Choices: text and back, one pair of functions for each parameter.
template <uint32_t P> void choiceTo(double v, char* out, uint32_t size)
{
    const Names n = namesOf(P);
    const int i = std::isfinite(v) ? static_cast<int>(std::lround(std::min(std::max(v, 0.0), n.count - 1.0))) : 0;
    std::snprintf(out, size, "%s", n.at[i]);
}
template <uint32_t P> bool choiceFrom(const char* text, double* out)
{
    const int i = find(namesOf(P), text);
    *out = i;
    return i >= 0;
}

void percentTo(double v, char* out, uint32_t size) { std::snprintf(out, size, "%.1f %%", v * 100.0); }
void signedPercentTo(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, std::fabs(v) < 0.0005 ? "0.0 %%" : "%+.1f %%", v * 100.0);
}
bool percentFrom(const char* text, double* out)
{
    const char* rest;
    if (! number(text, out, &rest))
        return false;
    *out *= 0.01;
    return true;
}
void phaseTo(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, std::fabs(v) < 0.5 / 360.0 ? "0 deg" : "%+.0f deg", v * 360.0);
}
bool phaseFrom(const char* text, double* out)
{
    const char* rest;
    if (! number(text, out, &rest))
        return false;
    *out /= 360.0;
    return true;
}
void sidebandTo(double v, char* out, uint32_t size)
{
    const long n = std::lround(std::fabs(v) * 100.0);
    if (n == 0)
        std::snprintf(out, size, "Both");
    else if (n >= 100)
        std::snprintf(out, size, "%s", v < 0 ? "Down" : "Up");
    else
        std::snprintf(out, size, "%s %ld %%", v < 0 ? "Down" : "Up", n);
}
bool sidebandFrom(const char* text, double* out)
{
    while (*text == ' ')
        ++text;
    const char* rest;
    double sign = 0.0;
    if (! strncasecmp(text, "both", 4))
    {
        *out = 0.0;
        return true;
    }
    if (! strncasecmp(text, "up", 2))
        sign = 1.0, text += 2;
    else if (! strncasecmp(text, "down", 4))
        sign = -1.0, text += 4;
    if (sign == 0.0)
        return percentFrom(text, out);
    if (! number(text, out, &rest))
        *out = 100.0;
    *out *= sign * 0.01;
    return true;
}
// "open" stands for the end where a filter lets everything through.
bool openFrom(const char* text, double end, double* out)
{
    while (*text == ' ')
        ++text;
    if (strncasecmp(text, "open", 4))
        return false;
    *out = end;
    return true;
}
void highPassTo(double v, char* out, uint32_t size)
{
    if (v <= 0.0005)
        std::snprintf(out, size, "Open");
    else
        hertzTo(highPassHertz(v), out, size);
}
bool highPassFrom(const char* text, double* out)
{
    if (openFrom(text, 0.0, out))
        return true;
    if (! hertzFrom(text, out))
        return false;
    *out = highPassKnob(*out);
    return true;
}
void lowPassTo(double v, char* out, uint32_t size)
{
    if (v >= 0.9995)
        std::snprintf(out, size, "Open");
    else
        hertzTo(lowPassHertz(v), out, size);
}
bool lowPassFrom(const char* text, double* out)
{
    if (openFrom(text, 1.0, out))
        return true;
    if (! hertzFrom(text, out))
        return false;
    *out = lowPassKnob(*out);
    return true;
}

constexpr uint32_t kTurn = CLAP_PARAM_IS_AUTOMATABLE;
constexpr uint32_t kList = CLAP_PARAM_IS_AUTOMATABLE | CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM;

constexpr ParamInfo amount(Param p, const char* name, double def) { return {idOf(p), name, 0.0, 1.0, def, kTurn, percentTo, percentFrom}; }
template <uint32_t P> constexpr ParamInfo list(const char* name, int count, double def)
{
    return {P + 1, name, 0.0, count - 1.0, def, kList, choiceTo<P>, choiceFrom<P>};
}
} // namespace

const char* choiceText(uint32_t param, int choice)
{
    const Names n = namesOf(param);
    return n.at && choice >= 0 && choice < n.count ? n.at[choice] : nullptr;
}
const char* cycleText(int step) { return kCycleNames[std::min(std::max(step, 0), kCycles)]; }
const char* delayStepText(int step) { return kDelayNames[std::min(std::max(step, 0), kDelaySteps - 1)]; }
const char* rateStepText(int step) { return kRateNames[std::min(std::max(step, 0), kRateSteps - 1)]; }

void shiftText(double knob, int range, char* out, uint32_t size)
{
    if (range == kBeat)
    {
        const int step = nearestStep(knob * kCycles);
        if (step == 0)
            std::snprintf(out, size, "Off");
        else
            std::snprintf(out, size, "%c%s", step < 0 ? '-' : '+', cycleText(std::abs(step)));
    }
    else if (range == kNote)
    {
        const int n = nearestStep(knob * kNoteReach);
        std::snprintf(out, size, n == 0 ? "0 st" : "%+d st", n);
    }
    else
        hertzTo(shiftHertz(knob, range == kWide), out, size, true);
}
bool shiftFrom(const char* text, int range, double* knob)
{
    while (*text == ' ')
        ++text;
    if (range == kBeat)
    {
        const bool down = *text == '-';
        if (*text == '-' || *text == '+')
            ++text;
        const int i = find(names(kCycleNames), text);
        if (i < 0)
            return false;
        *knob = static_cast<double>(down ? -i : i) / kCycles;
        return true;
    }
    const char* rest;
    if (range == kNote)
    {
        if (! number(text, knob, &rest))
            return false;
        *knob /= kNoteReach;
        return true;
    }
    if (! hertzFrom(text, knob))
        return false;
    *knob = shiftKnob(*knob, range == kWide);
    return true;
}

void delayText(double knob, bool sync, char* out, uint32_t size)
{
    if (sync)
    {
        std::snprintf(out, size, "%s", delayStepText(stepOf(knob, kDelaySteps)));
        return;
    }
    const double ms = delaySeconds(knob) * 1000.0;
    std::snprintf(out, size, "%.*f ms", ms < 0.9995 ? 3 : ms < 9.995 ? 2 : ms < 99.95 ? 1 : 0, ms);
}
bool delayFrom(const char* text, bool sync, double* knob)
{
    if (sync)
    {
        const int i = find(names(kDelayNames), text);
        *knob = knobOf(i, kDelaySteps);
        return i >= 0;
    }
    const char* rest;
    double v;
    if (std::strchr(text, '/') || ! number(text, &v, &rest))
        return false;
    *knob = delayKnob(*rest == 's' || *rest == 'S' ? v : v * 0.001);
    return true;
}

void rateText(double knob, bool sync, char* out, uint32_t size)
{
    if (sync)
        std::snprintf(out, size, "%s", rateStepText(stepOf(knob, kRateSteps)));
    else
        hertzTo(rateHertz(knob), out, size);
}
bool rateFrom(const char* text, bool sync, double* knob)
{
    if (sync)
    {
        const int i = find(names(kRateNames), text);
        *knob = knobOf(i, kRateSteps);
        return i >= 0;
    }
    if (std::strchr(text, '/') || ! hertzFrom(text, knob))
        return false;
    *knob = rateKnob(*knob);
    return true;
}

// SHIFT, DELAY and LFO RATE have no texts here: theirs depend on the switches beside them (Spirals::valueText).
const ParamInfo kParamTable[kParams] = {
    list<pRange>("Range", kRanges, kFine),
    {idOf(pShift), "Shift", -1.0, 1.0, 0.0, kTurn, nullptr, nullptr},
    list<pAntiReflect>("Anti Refl", 2, 0),
    {idOf(pPhase), "Phase", -0.5, 0.5, 0.0, kTurn, phaseTo, phaseFrom},
    {idOf(pSideband), "Sideband", -1.0, 1.0, 1.0, kTurn, sidebandTo, sidebandFrom},
    {idOf(pDelay), "Delay", 0.0, 1.0, knobOf(11, kDelaySteps), kTurn, nullptr, nullptr},
    list<pDelaySync>("Delay Sync", 2, 1),
    amount(pFeedback, "Feedback", 0.45),
    list<pCross>("Cross", 2, 0),
    {idOf(pHighPass), "High-Pass", 0.0, 1.0, 0.0, kTurn, highPassTo, highPassFrom},
    {idOf(pLowPass), "Low-Pass", 0.0, 1.0, 1.0, kTurn, lowPassTo, lowPassFrom},
    amount(pSmear, "Smear", 0.0),
    amount(pMix, "Mix", 0.4),
    list<pShape>("LFO Shape", kShapes, kSine),
    {idOf(pRate), "LFO Rate", 0.0, 1.0, 0.35, kTurn, nullptr, nullptr},
    list<pRateSync>("LFO Sync", 2, 0),
    {idOf(pAmount), "LFO Amount", -1.0, 1.0, 0.0, kTurn, signedPercentTo, percentFrom},
    list<pStereo>("LFO Stereo", 2, 0),
    list<pTarget>("LFO Target", kTargets, kToShift),
};

#define SIX(a, b, c, d, e, f) {idOf(a), idOf(b), idOf(c), idOf(d), idOf(e), idOf(f), CLAP_INVALID_ID, CLAP_INVALID_ID}
const RemotePage kPageTable[kPages] = {
    {"Play", SIX(pShift, pDelay, pFeedback, pSmear, pLowPass, pMix)},
    {"Shift", SIX(pShift, pRange, pPhase, pSideband, pAntiReflect, pMix)},
    {"Echo", SIX(pDelay, pDelaySync, pFeedback, pCross, pHighPass, pLowPass)},
    {"LFO", SIX(pShape, pRate, pRateSync, pAmount, pStereo, pTarget)},
};
#undef SIX

} // namespace spirals
