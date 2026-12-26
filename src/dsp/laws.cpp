// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
#include "laws.h"

#include <algorithm>
#include <cmath>

namespace spirals
{

namespace
{
constexpr double kShiftCurve = 100.0, kShortest = 0.02e-3, kDelaySpan = 50000.0, kRateCurve = 1000.0;
double logOf(double x, double base) { return std::log(x) / std::log(base); }
} // namespace

const float kDelayBeats[kDelaySteps] = {1.0f / 32, 1.0f / 24, 1.0f / 16, 1.0f / 12, 3.0f / 32, 1.0f / 8, 1.0f / 6, 3.0f / 16, 1.0f / 4,
                                        1.0f / 3,  3.0f / 8,  1.0f / 2,  2.0f / 3,  3.0f / 4,  1.0f,     4.0f / 3, 1.5f,      2.0f};
const float kRateBeats[kRateSteps] = {32.0f,    16.0f, 8.0f,      4.0f,      3.0f,     2.0f,     1.5f,      4.0f / 3, 1.0f,
                                      3.0f / 4, 2.0f / 3, 1.0f / 2, 3.0f / 8, 1.0f / 3, 1.0f / 4, 1.0f / 6, 1.0f / 8, 1.0f / 16};

double shiftHertz(double knob, bool wide)
{
    const double f = (std::pow(kShiftCurve, std::fabs(knob)) - 1.0) / (kShiftCurve - 1.0) * (wide ? 20000.0 : 200.0);
    return knob < 0.0 ? -f : f;
}
double shiftKnob(double hertz, bool wide)
{
    const double k = logOf(1.0 + std::fabs(hertz) * (kShiftCurve - 1.0) / (wide ? 20000.0 : 200.0), kShiftCurve);
    return std::min(k, 1.0) * (hertz < 0.0 ? -1.0 : 1.0);
}
double cycleBeats(int step) { return std::ldexp(64.0, -step); }

double delaySeconds(double knob) { return kShortest * std::pow(kDelaySpan, knob); }
double delayKnob(double seconds) { return std::clamp(logOf(std::max(seconds, kShortest) / kShortest, kDelaySpan), 0.0, 1.0); }

double rateHertz(double knob) { return (std::pow(kRateCurve, knob) - 1.0) / (kRateCurve - 1.0) * 100.0; }
double rateKnob(double hertz)
{
    return std::clamp(logOf(1.0 + std::max(hertz, 0.0) * (kRateCurve - 1.0) / 100.0, kRateCurve), 0.0, 1.0);
}

double highPassHertz(double knob)
{
    const double octaves = knob * kHighPassOctaves;
    return octaves < kHighPassFoot ? 5.0 * std::exp2(octaves * (kHighPassFoot + 2.0) / kHighPassFoot) : 20.0 * std::exp2(octaves);
}
double highPassKnob(double hertz)
{
    const double octaves = std::log2(std::max(hertz, 5.0) / 20.0);
    return std::clamp((octaves < kHighPassFoot ? (octaves + 2.0) * kHighPassFoot / (kHighPassFoot + 2.0) : octaves) / kHighPassOctaves, 0.0, 1.0);
}
double lowPassHertz(double knob) { return 100.0 * std::pow(400.0, knob); }
double lowPassKnob(double hertz) { return std::clamp(logOf(std::max(hertz, 100.0) / 100.0, 400.0), 0.0, 1.0); }

} // namespace spirals
