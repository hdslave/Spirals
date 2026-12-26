// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
//
// What the controls mean: the choices, and the curves from a knob's place to hertz, seconds and beats. The engine, the
// texts and the panel share them. A project saves the places, so a curve is as fixed as a parameter's id.
#pragma once

namespace spirals
{

enum Range
{
    kFine, // up to 200 Hz
    kWide, // up to 20 kHz
    kBeat, // one turn in so many beats, in step with the song
    kNote, // the pitch of the last note
    kRanges
};
enum Shape
{
    kSine,
    kSaw, // falling
    kSquare,
    kRandom,
    kShapes
};
enum Target
{
    kToShift,
    kToPhase,
    kToLowPass,
    kToDelay,
    kTargets
};

// SHIFT, -1 .. 1. Five equal steps each way: 3, 11, 30, 78 and 200 Hz, a hundred times that on Wide.
double shiftHertz(double knob, bool wide);
double shiftKnob(double hertz, bool wide);
constexpr int kCycles = 10;           // the lengths of one turn, on either side of 0
double cycleBeats(int step);          // 1 .. kCycles: 8 bars .. 1/64
constexpr double kNoteReach = 24.0;   // semitones
constexpr int kFirstNote = 60;        // until there is a note
// The step that sounds and is shown when a knob stands between two: a half goes up.
inline int nearestStep(double x)
{
    const int i = static_cast<int>(x + 0.5);
    return static_cast<double>(i) > x + 0.5 ? i - 1 : i;
}

constexpr int kDelaySteps = 18;       // 1/128 .. 1/2, by length
extern const float kDelayBeats[kDelaySteps];
double delaySeconds(double knob);     // 0 .. 1: 0.02 ms .. 1 s
double delayKnob(double seconds);

constexpr int kRateSteps = 18;        // 8 bars .. 1/64, by speed
extern const float kRateBeats[kRateSteps];
double rateHertz(double knob);        // 0 .. 1: 0 .. 100 Hz
double rateKnob(double hertz);

// 5 Hz, which leaves the lowest notes alone, then quickly to 28 Hz, and on in even steps to 2 kHz.
double highPassHertz(double knob);
double highPassKnob(double hertz);
constexpr float kHighPassOctaves = 6.6438562f, kHighPassFoot = 0.5f;
double lowPassHertz(double knob);     // 100 Hz .. 40 kHz
double lowPassKnob(double hertz);
constexpr float kLowPassOctaves = 8.6438562f;

// The place of a list on a knob that goes from 0 to 1.
constexpr int stepOf(double knob, int steps)
{
    const int i = static_cast<int>(knob * (steps - 1) + 0.5);
    return i < 0 ? 0 : i >= steps ? steps - 1 : i;
}
constexpr double knobOf(int step, int steps) { return static_cast<double>(step) / (steps - 1); }

} // namespace spirals
