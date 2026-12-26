// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
//
// The parameters. Projects store a parameter's id, which is its place in this list plus one: add new ones at the end,
// and add new choices to the end of a list of choices.
#pragma once

#include "plugin_base.h"

#include <cstdint>

namespace spirals
{

enum Param : uint32_t
{
    pRange,
    pShift,
    pAntiReflect,
    pPhase,
    pSideband,
    pDelay,
    pDelaySync,
    pFeedback,
    pCross,
    pHighPass,
    pLowPass,
    pSmear,
    pMix,
    pShape,
    pRate,
    pRateSync,
    pAmount,
    pStereo,
    pTarget,
    kParams
};
constexpr clap_id idOf(Param p) { return p + 1; }

extern const ParamInfo kParamTable[kParams];

// The text of a choice, or null when the parameter is not a list of choices.
const char* choiceText(uint32_t param, int choice);
// The texts of a knob whose meaning depends on a switch.
const char* cycleText(int step);     // 1 .. kCycles
const char* delayStepText(int step); // 0 .. kDelaySteps - 1
const char* rateStepText(int step);  // 0 .. kRateSteps - 1
void shiftText(double knob, int range, char* out, uint32_t size);
void delayText(double knob, bool sync, char* out, uint32_t size);
void rateText(double knob, bool sync, char* out, uint32_t size);
bool shiftFrom(const char* text, int range, double* knob);
bool delayFrom(const char* text, bool sync, double* knob);
bool rateFrom(const char* text, bool sync, double* knob);

// The encoder pages, one for each tab of the panel.
enum Page
{
    kPagePlay,
    kPageShift,
    kPageEcho,
    kPageLfo,
    kPages
};
extern const RemotePage kPageTable[kPages];

} // namespace spirals
