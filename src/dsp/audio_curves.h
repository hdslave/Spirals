// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
#pragma once

#include "laws.h"

namespace spirals
{

// The engine only keeps the float result. The SP-16 math library can take
// millions of instructions to settle the last double bit of pow(). Evaluate
// the same power on a small interval and defer to the original curve if the
// rounding to float is at all close. Both knobs are in [0, 1].
inline double knobPower(double x)
{
    // x is log2(base) * knob, between 0 and 16. Reduce to |r| <= ln(2)/2.
    const int n = static_cast<int>(x + 0.5);
    const double r = (x - n) * 0.69314718055994530942;
    // exp(r) through degree 12. Even at the endpoints the remainder is
    // below 3e-16. Roundoff and range reduction have ample room in 1e-12.
    double p = 1.0 / 479001600.0;
    p = 1.0 / 39916800.0 + r * p;
    p = 1.0 / 3628800.0 + r * p;
    p = 1.0 / 362880.0 + r * p;
    p = 1.0 / 40320.0 + r * p;
    p = 1.0 / 5040.0 + r * p;
    p = 1.0 / 720.0 + r * p;
    p = 1.0 / 120.0 + r * p;
    p = 1.0 / 24.0 + r * p;
    p = 1.0 / 6.0 + r * p;
    p = 0.5 + r * p;
    return (1 << n) * (1.0 + r * (1.0 + r * p));
}

inline float audioRate(float knob)
{
    if (knob == 0.0f)
        return 0.0f;
    if (knob > 0.0f && knob <= 1.0f)
    {
        const double power = knobPower(9.9657842846620870436 * knob); // 1000^knob
        const double y = (power - 1.0) / 999.0 * 100.0;
        // Use the size before subtracting one, especially near zero.
        const double error = power * 1e-12;
        const float lo = static_cast<float>(y - error);
        if (lo == static_cast<float>(y + error))
            return lo;
    }
    return static_cast<float>(rateHertz(knob));
}

inline float audioDelay(float knob)
{
    if (knob > 0.0f && knob <= 1.0f)
    {
        const double y = 0.02e-3 * knobPower(15.609640474436811739 * knob); // 50000^knob
        const float lo = static_cast<float>(y - y * 1e-12);
        if (lo == static_cast<float>(y + y * 1e-12))
            return lo;
    }
    return static_cast<float>(delaySeconds(knob));
}
} // namespace spirals
