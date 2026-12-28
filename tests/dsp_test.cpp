// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
//
// The sound engine by itself, and the shapes that the panel is drawn with.
#include "canvas.h"
#include "dsp/audio_curves.h"
#include "dsp/engine.h"
#include "measure.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <string>

using namespace spirals;

namespace
{
int failures = 0, checks = 0;
bool gTalk = false;
void check(bool ok, const std::string& what)
{
    ++checks;
    if (! ok)
        ++failures;
    if (! ok || gTalk)
        std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
}
// --part I N runs every Nth piece of the tests, from piece I on (1 .. N), so that parts can run side by side.
int gPart = 0, gParts = 1, gPiece = 0;
bool mine() { return gPiece++ % gParts == gPart; }

std::string f(const char* format, double a, double b = 0, double c = 0)
{
    char s[256];
    std::snprintf(s, sizeof s, format, a, b, c);
    return s;
}
double db(double x) { return 20.0 * std::log10(std::max(x, 1e-12)); }

constexpr double kRate = 44100.0;
using Buffer = std::vector<float>;
struct Stereo
{
    Buffer l, r;
    explicit Stereo(size_t n = 0) : l(n), r(n) {}
};

Stereo sine(double hertz, double seconds, float level = 0.5f, double after = 0.0)
{
    Stereo x(static_cast<size_t>((seconds + after) * kRate));
    for (size_t i = 0; i < static_cast<size_t>(seconds * kRate); ++i)
        x.l[i] = x.r[i] = level * static_cast<float>(std::sin(measure::kTwoPi * std::fmod(hertz * static_cast<double>(i) / kRate, 1.0)));
    return x;
}
Stereo click(size_t n, size_t at = 0, float l = 1.0f, float r = 1.0f)
{
    Stereo x(n);
    x.l[at] = l;
    x.r[at] = r;
    return x;
}
struct Noise
{
    uint32_t s = 1;
    float next()
    {
        s = s * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<int32_t>(s)) * (1.0f / 2147483648.0f);
    }
};
Stereo noise(double seconds, float level, double after = 0.0)
{
    Stereo x(static_cast<size_t>((seconds + after) * kRate));
    Noise a, b;
    b.s = 77;
    for (size_t i = 0; i < static_cast<size_t>(seconds * kRate); ++i)
        x.l[i] = level * a.next(), x.r[i] = level * b.next();
    return x;
}

using Edit = std::function<void(Engine&, size_t)>; // before each block, with its first frame
struct Play
{
    double bpm = 120.0, beat = 0.0;
    bool playing = true;
    int block = 64;
    Edit edit;
};
Stereo run(Engine& e, const Stereo& in, const Play& p = {})
{
    Stereo out(in.l.size());
    const double perFrame = p.bpm / 60.0 / kRate;
    for (size_t at = 0; at < in.l.size();)
    {
        const int n = static_cast<int>(std::min(in.l.size() - at, static_cast<size_t>(p.block)));
        if (p.edit)
            p.edit(e, at);
        e.process(&in.l[at], &in.r[at], &out.l[at], &out.r[at], n, {p.beat + static_cast<double>(at) * perFrame, perFrame, p.playing});
        at += static_cast<size_t>(n);
    }
    return out;
}
// A clean echo: nothing but the delay, all wet, once.
Controls plain(double seconds)
{
    Controls c;
    c.delaySync = false;
    c.delay = static_cast<float>(delayKnob(seconds));
    c.mix = 1.0f;
    return c;
}
struct Made : Engine
{
    explicit Made(const Controls& c = {})
    {
        if (! init(kRate))
            std::abort();
        controls = c;
    }
};
float peak(const Buffer& x, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = from; i < to; ++i)
        m = std::max(m, std::fabs(x[i]));
    return m;
}
double rms(const Buffer& x, size_t from, size_t to)
{
    double s = 0.0;
    for (size_t i = from; i < to; ++i)
        s += static_cast<double>(x[i]) * x[i];
    return std::sqrt(s / static_cast<double>(to - from));
}
// Where the energy is, from the start of the click.
double centre(const Buffer& x, size_t from, size_t to)
{
    double a = 0.0, b = 0.0;
    for (size_t i = from; i < to; ++i)
    {
        const double p = static_cast<double>(x[i]) * x[i];
        a += p * static_cast<double>(i);
        b += p;
    }
    return a / b;
}
size_t top(const Buffer& x, size_t from, size_t to)
{
    size_t at = from;
    for (size_t i = from; i < to; ++i)
        if (std::fabs(x[i]) > std::fabs(x[at]))
            at = i;
    return at;
}
// Tones are measured over whole seconds, where every whole number of hertz is apart from the others.
double toneAt(const Buffer& x, double hertz, size_t from, size_t count = 44100) { return measure::tone(x, from, from + count, hertz); }

void shiftTests()
{
    // One sideband, exactly where it belongs, and nothing at the other place or at the input's own pitch.
    if (mine())
        for (const double shift : {3.0, 100.0, 200.0, -100.0, 1500.0, -900.0, 9000.0})
        {
            Controls c = plain(0.001);
            c.range = std::fabs(shift) > 200.0 ? kWide : kFine;
            c.shift = static_cast<float>(shiftKnob(shift, c.range == kWide));
            Made e(c);
            const Stereo out = run(e, sine(1000.0, 2.2));
            // The knob is a float: the shift may be a hair off a whole hertz.
            const double real = shiftHertz(c.shift, c.range == kWide);
            check(std::fabs(real - shift) < 0.02, f("the knob reaches %g Hz (%g)", shift, real));
            const double up = toneAt(out.l, 1000.0 + real, 44100), down = toneAt(out.l, 1000.0 - real, 44100), kept = toneAt(out.l, 1000.0, 44100);
            check(std::fabs(db(up / 0.5)) < 0.05, f("shift %g Hz: the shifted tone is at %.3f dB", shift, db(up / 0.5)));
            check(db(down / 0.5) < -72.0, f("shift %g Hz: the other sideband is at %.1f dB", shift, db(down / 0.5)));
            check(db(kept / 0.5) < -72.0, f("shift %g Hz: the input's pitch is at %.1f dB", shift, db(kept / 0.5)));
        }
    // The same at the ends of hearing.
    if (mine())
        for (const double hertz : {20.0, 40.0, 100.0, 5000.0, 12000.0, 16000.0})
        {
            Controls c = plain(0.010);
            c.shift = static_cast<float>(shiftKnob(11.0, false));
            Made e(c);
            const Stereo out = run(e, sine(hertz, 3.2));
            const double real = shiftHertz(c.shift, false);
            const double up = toneAt(out.r, hertz + real, 88200), down = toneAt(out.r, hertz - real, 88200);
            // Below 100 Hz the shifter lets the lows through early rather than keep them clean.
            const double limit = hertz < 30.0 ? -22.0 : hertz < 60.0 ? -48.0 : hertz < 150.0 ? -60.0 : -78.0;
            check(db(down / up) < limit, f("%g Hz: the other sideband is %.1f dB below", hertz, db(up / down)));
        }
    // SIDEBAND
    if (mine())
        for (const float side : {-1.0f, -0.5f, 0.0f, 0.5f, 1.0f})
        {
            Controls c = plain(0.001);
            c.shift = static_cast<float>(shiftKnob(100.0, false));
            c.sideband = side;
            Made e(c);
            const Stereo out = run(e, sine(1000.0, 2.2));
            const double real = shiftHertz(c.shift, false), up = toneAt(out.l, 1000.0 + real, 44100), down = toneAt(out.l, 1000.0 - real, 44100);
            check(std::fabs(up / 0.5 - (1.0 + side) / 2) < 0.002 && std::fabs(down / 0.5 - (1.0 - side) / 2) < 0.002,
                  f("sideband %g: up %.4f, down %.4f", side, up / 0.5, down / 0.5));
        }
    // What falls below 0 Hz comes back upside down, unless ANTI REFLECTION is on. The rest stays as it is.
    if (mine())
        for (const bool on : {false, true})
        {
            Controls c = plain(0.001);
            c.range = kWide;
            c.shift = static_cast<float>(shiftKnob(-2000.0, true));
            c.antiReflect = on;
            const double real = shiftHertz(c.shift, true);
            Made low(c), high(c);
            const double folded = toneAt(run(low, sine(500.0, 2.2)).l, -(500.0 + real), 44100) / 0.5;
            const double stays = toneAt(run(high, sine(5000.0, 2.2)).l, 5000.0 + real, 44100) / 0.5;
            check(on ? db(folded) < -66.0 : std::fabs(db(folded)) < 0.1, f("500 Hz shifted down 2 kHz, anti reflection %g: %.1f dB", on, db(folded)));
            check(std::fabs(db(stays)) < 0.1, f("5 kHz shifted down 2 kHz, anti reflection %g: %.2f dB", on, db(stays)));
            c.shift = static_cast<float>(shiftKnob(15000.0, true));
            Made over(c);
            const double up = shiftHertz(c.shift, true), above = toneAt(run(over, sine(12000.0, 2.2)).l, kRate - 12000.0 - up, 44100) / 0.5;
            check(on ? db(above) < -66.0 : std::fabs(db(above)) < 0.1, f("12 kHz shifted up 15 kHz, anti reflection %g: %.1f dB", on, db(above)));
        }
    // With SHIFT at 0 a repeat goes past the shifter: it is as sharp as the first sound, and on time, for as long as it lasts.
    if (mine())
    {
        Controls c = plain(0.25);
        c.feedback = 1.0f;
        Made e(c);
        Stereo in(kRate * 6);
        in.l[0] = in.r[0] = 0.5f;
        const Stereo out = run(e, in);
        for (const size_t k : {1u, 4u, 16u})
        {
            const size_t at = k * kRate / 4;
            check(out.l[at] > 0.495f && peak(out.l, at - 5000, at) < 0.01f && peak(out.l, at + 1, at + 5000) < 0.01f, f("SHIFT at 0, repeat %g is still a click (%g)", k, out.l[at]));
        }
    }
    // Leaving 0 and coming back is a short fade, not a click.
    if (mine())
        for (const double hertz : {60.0, 220.0})
        {
            Made e(plain(0.010));
            Play p;
            p.edit = [](Engine& engine, size_t at) { engine.controls.shift = at > 30000 && at < 60000 ? 0.02f : 0.0f; };
            Buffer x = run(e, sine(hertz, 2.0), p).l;
            const float level = peak(x, 20000, 80000);
            for (int pass = 0; pass < 4; ++pass) // what is above 2 kHz
            {
                float before = 0.0f, y = 0.0f;
                for (float& v : x)
                {
                    y = 0.752f * (y + v - before);
                    before = v;
                    v = y;
                }
            }
            check(level < 0.55f && peak(x, 20000, 80000) < 0.0004f, f("SHIFT leaves 0 and returns under a tone of %g Hz: level %g, above 2 kHz %g", hertz, level, peak(x, 20000, 80000)));
        }
    // PHASE turns the tone, and does not move its pitch.
    if (mine())
    {
        // With PHASE and SHIFT at 0 the sound goes past the shifter, so all three are away from there.
        Controls c = plain(0.010);
        c.phase = -0.1f;
        Made a(c);
        const Stereo in = sine(441.0, 2.2), zero = run(a, in);
        c.phase = 0.4f;
        Made b(c);
        const Stereo turned = run(b, in);
        c.phase = 0.15f;
        Made d(c);
        const Stereo quarter = run(d, in);
        double sum = 0.0, product = 0.0;
        for (size_t i = 44100; i < 88200; ++i)
        {
            sum = std::max(sum, std::fabs(static_cast<double>(zero.l[i]) + turned.l[i]));
            product += static_cast<double>(zero.l[i]) * quarter.l[i];
        }
        check(sum < 1e-4, f("half a turn is the opposite (%g)", sum));
        check(std::fabs(product / 44100 / 0.125) < 1e-3, f("a quarter turn is a quarter turn (%g)", product / 44100 / 0.125));
        // The shift moves the pitch by itself; the saw on PHASE does the same: one turn in each cycle.
        Controls saw = plain(0.010);
        saw.target = kToPhase;
        saw.shape = kSaw;
        saw.amount = 1.0f;
        saw.rate = static_cast<float>(rateKnob(7.0));
        Made s(saw);
        const Stereo out = run(s, sine(1000.0, 2.2));
        const double real = rateHertz(saw.rate);
        check(std::fabs(db(toneAt(out.l, 1000.0 - real, 44100) / 0.5)) < 0.1 && db(toneAt(out.l, 1000.0 + real, 44100) / 0.5) < -50.0,
              f("a full saw on the phase shifts by its rate: %.2f dB, the other side %.1f dB", db(toneAt(out.l, 1000.0 - real, 44100) / 0.5),
                db(toneAt(out.l, 1000.0 + real, 44100) / 0.5)));
    }
    // The note range: the last note's pitch, and two octaves around it.
    if (mine())
        for (const auto& [key, knob, hertz] : {std::tuple<int, float, double>{69, 0.0f, 440.0}, {57, 0.5f, 440.0}, {69, -1.0f, 110.0}, {45, 0.02f, 110.0}})
        {
            Controls c = plain(0.001);
            c.range = kNote;
            c.shift = knob;
            Made e(c);
            e.noteOn(key);
            const Stereo out = run(e, sine(3000.0, 2.2));
            check(std::fabs(db(toneAt(out.l, 3000.0 + hertz, 44100) / 0.5)) < 0.05, f("note %g with the knob at %g shifts by %g Hz", key, knob, hertz));
        }
    // Turns in step with the song: after a whole number of turns the phase is back where it was at beat 0.
    if (mine())
        for (const double start : {0.0, 3.37})
        {
            Controls c = plain(0.010);
            c.range = kBeat;
            c.shift = 0.6f; // the 6th step: one turn in each beat
            check(cycleBeats(6) == 1.0, "the 6th step is one beat");
            Made e(c);
            Play p;
            p.beat = start;
            const Stereo in = sine(1000.0, 4.2), out = run(e, in, p);
            check(std::fabs(db(toneAt(out.l, 1002.0, 88200) / 0.5)) < 0.05, f("one turn a beat at 120 bpm is 2 Hz (%.3f dB)", db(toneAt(out.l, 1002.0, 88200) / 0.5)));
            // Correlate against the input, which is in phase at the start of every beat.
            double i = 0.0, q = 0.0, base = start;
            const auto at = static_cast<size_t>((std::ceil(start + 5.0) - base) / 2.0 * kRate + 0.5);
            Controls still = plain(0.010);
            still.phase = 1e-4f; // through the shifter, not past it
            Made reference(still);
            const Stereo flat = run(reference, in);
            for (size_t k = at - 441; k < at + 441; ++k) // 20 ms around a beat
            {
                i += static_cast<double>(out.l[k]) * flat.l[k];
                q += static_cast<double>(out.l[k]) * flat.l[k + 11]; // about a quarter of 1 kHz later
            }
            check(std::fabs(std::atan2(q, i)) < 0.03, f("starting at beat %g, on a beat the oscillator is at 0 (%g turns off)", start, std::atan2(q, i) / measure::kTwoPi));
        }
}

void delayTests()
{
    // The time from the click to its repeat, at every length.
    if (mine())
        for (const double ms : {0.0227, 0.034, 0.05, 0.1, 0.17, 0.181, 0.19, 0.3, 1.0, 3.3, 7.77, 10.0, 100.0, 333.0, 1000.0})
        {
            Controls c = plain(ms / 1000.0);
            Made e(c), none(plain(1.0 / kRate));
            const size_t n = 88200;
            // Against one frame of delay, so that the filters and the shifter count in both.
            const Stereo in = noise(0.05, 0.5f, 1.95), a = run(none, in), b = run(e, in);
            const double frames = delaySeconds(c.delay) * kRate, want = std::max(frames > 0.008 * kRate ? std::floor(frames + 0.5) : frames, 1.0) - 1.0;
            // The low part of the noise, compared at the time that fits best.
            Buffer x(a.l), y(b.l);
            for (Buffer* z : {&x, &y})
                for (int pass = 0; pass < 2; ++pass)
                {
                    float m = 0.0f;
                    for (float& v : *z)
                        v = m += (v - m) * 0.15f;
                }
            double best = -1.0, at = 0.0;
            const int about = static_cast<int>(want);
            std::vector<double> fit;
            for (int d = about - 3; d <= about + 4; ++d)
            {
                double s = 0.0;
                for (size_t i = 8; i < 4000; ++i)
                    s += static_cast<double>(x[i]) * y[static_cast<size_t>(std::max(static_cast<int>(i) + d, 0))];
                fit.push_back(s);
            }
            for (size_t i = 1; i + 1 < fit.size(); ++i)
                if (fit[i] > best)
                {
                    best = fit[i];
                    at = about - 3 + static_cast<double>(i) + 0.5 * (fit[i - 1] - fit[i + 1]) / (fit[i - 1] - 2.0 * fit[i] + fit[i + 1]);
                }
            check(std::fabs(at - want) < (frames < 8.0 ? 0.07 : 0.02), f("%g ms: %.3f frames after the shortest, wanted %.3f", ms, at, want));
            check(n == b.l.size(), "length");
        }
    // On whole frames a repeat is exactly the last one, but for the filters: twenty repeats lose next to nothing.
    if (mine())
    {
        Controls c = plain(0.1);
        c.feedback = 1.0f;
        Made e(c);
        const Stereo out = run(e, sine(2000.0, 0.08, 0.5f, 3.0));
        const double first = rms(out.l, 4410 + 1000, 4410 + 2000), last = rms(out.l, 4410 * 21 + 1000, 4410 * 21 + 2000);
        check(std::fabs(db(last / first)) < 0.3, f("20 repeats at full feedback change by %.2f dB", db(last / first)));
    }
    // FEEDBACK is the level from each repeat to the next.
    if (mine())
    {
        Controls c = plain(0.1);
        c.feedback = 0.5f;
        Made e(c);
        const Stereo out = run(e, sine(1000.0, 0.09, 0.5f, 1.0));
        for (size_t k = 1; k < 6; ++k)
        {
            const double a = rms(out.l, 4410 * k + 1500, 4410 * k + 3500), b = rms(out.l, 4410 * (k + 1) + 1500, 4410 * (k + 1) + 3500);
            check(std::fabs(b / a - 0.5) < 0.01, f("repeat %g is %.4f of the one before", static_cast<double>(k + 1), b / a));
        }
    }
    // Each repeat is shifted once more.
    if (mine())
    {
        Controls c = plain(1.0);
        c.feedback = 1.0f;
        c.shift = static_cast<float>(shiftKnob(50.0, false));
        Made e(c);
        const Stereo out = run(e, sine(1000.0, 0.9, 0.5f, 4.3));
        const double real = shiftHertz(c.shift, false);
        for (int k = 1; k <= 4; ++k)
        {
            const double t = toneAt(out.l, 1000.0 + k * real, static_cast<size_t>(k) * 44100 + 4410, 30000);
            check(std::fabs(db(t / 0.5)) < 0.1, f("repeat %g is shifted that many times (%.2f dB)", k, db(t / 0.5)));
        }
    }
    // SYNC: every length on the beat, at any tempo, halved when it is too long.
    if (mine())
        for (const double bpm : {40.0, 73.0, 120.0, 300.0})
            for (int step = 0; step < kDelaySteps; ++step)
            {
                Controls c = plain(1.0);
                c.delaySync = true;
                c.delay = static_cast<float>(knobOf(step, kDelaySteps));
                Made e(c), none(plain(1.0 / kRate));
                Play p;
                p.bpm = bpm;
                const Stereo in = click(150000, 100), a = run(none, in, p), b = run(e, in, p);
                const double want = kDelayBeats[step] * 60.0 / bpm * kRate - 1.0;
                const double got = static_cast<double>(top(b.l, 0, 150000)) - static_cast<double>(top(a.l, 0, 150000));
                check(std::fabs(got - want) <= 0.51 || std::fabs(got - want) <= 1.0, f("%g beats at %g bpm: %g frames off", kDelayBeats[step], bpm, got - want));
            }
    // CROSS swaps the sides at every pass.
    if (mine())
    {
        Controls c = plain(0.1);
        c.feedback = 1.0f;
        c.cross = true;
        Made e(c);
        const Stereo out = run(e, click(4410 * 6, 0, 0.8f, 0.0f));
        for (size_t k = 1; k < 5; ++k)
        {
            const float l = peak(out.l, 4410 * k - 5, 4410 * k + 2000), r = peak(out.r, 4410 * k - 5, 4410 * k + 2000);
            check(k & 1 ? r > 0.1f && l < 1e-2f * r : l > 0.1f && r < 1e-2f * l, f("repeat %g is on the other side (%g, %g)", static_cast<double>(k), l, r));
        }
    }
    // A turn of the knob bends the pitch of what is in the line, without a click.
    if (mine())
        for (const double to : {0.003, 0.05, 0.6, 1.0})
        {
            Controls c = plain(0.3);
            Made e(c);
            Play p;
            p.edit = [&](Engine& x, size_t at) {
                if (at >= 44100)
                    x.controls.delay = static_cast<float>(delayKnob(to));
            };
            const Stereo out = run(e, sine(300.0, 3.0), p);
            float most = 0.0f; // the second difference of a clean 300 Hz sine is under 0.001, and 9 times that at 3 times the speed
            for (size_t i = 30000; i + 1 < out.l.size(); ++i)
                most = std::max(most, std::fabs(out.l[i + 1] - 2.0f * out.l[i] + out.l[i - 1]));
            check(most < 0.01f, f("from 300 ms to %g ms without a click (%g)", to * 1000.0, most));
        }
}

void filterTests()
{
    if (mine())
    {
        const auto level = [](double hertz, float high, float low) {
            Controls c = plain(0.010);
            c.highPass = high;
            c.lowPass = low;
            Made e(c);
            return db(toneAt(run(e, sine(hertz, 2.2)).l, hertz, 44100) / 0.5);
        };
        const auto high = static_cast<float>(highPassKnob(500.0)), low = static_cast<float>(lowPassKnob(1000.0));
        check(std::fabs(level(500.0, high, 1.0f) + 3.0) < 0.1, f("the high-pass is 3 dB down at its corner (%.2f)", level(500.0, high, 1.0f)));
        check(std::fabs(level(125.0, high, 1.0f) + 24.1) < 0.4, f("and 12 dB for each octave below (%.2f)", level(125.0, high, 1.0f)));
        check(std::fabs(level(1000.0, 0.0f, low) + 3.0) < 0.1, f("the low-pass is 3 dB down at its corner (%.2f)", level(1000.0, 0.0f, low)));
        check(std::fabs(level(4000.0, 0.0f, low) + 24.4) < 0.6, f("and 12 dB for each octave above (%.2f)", level(4000.0, 0.0f, low)));
        for (const double hertz : {100.0, 1000.0, 10000.0, 18000.0})
            check(std::fabs(level(hertz, 0.0f, 1.0f)) < 0.05, f("open filters leave %g Hz alone (%.3f dB)", hertz, level(hertz, 0.0f, 1.0f)));
        double last = -100.0;
        for (int i = 0; i <= 20; ++i) // the top of the range has no step and no bump
        {
            const double now = level(15000.0, 0.0f, 0.7f + 0.015f * static_cast<float>(i));
            check(now > last - 0.1 && now < 0.05, f("low-pass at %.0f Hz: 15 kHz at %.2f dB", lowPassHertz(0.7 + 0.015 * i), now));
            last = now;
        }
    }
    // The low-pass moves with the LFO.
    if (mine())
    {
        Controls c = plain(0.010);
        c.lowPass = static_cast<float>(lowPassKnob(1000.0));
        c.target = kToLowPass;
        c.shape = kSquare;
        c.rate = static_cast<float>(rateKnob(1.0));
        c.amount = 0.4f; // two octaves
        c.stereo = true;
        Made e(c);
        const Stereo out = run(e, sine(1000.0, 1.1));
        const double openL = rms(out.l, 8000, 20000), shutL = rms(out.l, 30000, 42000), openR = rms(out.r, 30000, 42000), shutR = rms(out.r, 8000, 20000);
        check(std::fabs(db(shutL / openL) + 24.3) < 0.6, f("two octaves up and down: %.1f dB apart", db(openL / shutL)));
        check(std::fabs(db(openL / openR)) < 0.05 && std::fabs(db(shutL / shutR)) < 0.05, "STEREO: the right side moves the other way");
    }
}

void smearTests()
{
    // The smear spreads a click over time, evenly in level, and the repeats stay on the beat.
    if (mine())
        for (const float s : {0.05f, 0.2f, 0.5f, 1.0f})
        {
            Controls c = plain(0.3);
            Made none(c);
            c.smear = s;
            Made e(c);
            const Stereo in = click(80000, 0, 0.9f, 0.9f), a = run(none, in), b = run(e, in);
            const double ea = rms(a.l, 0, 80000), eb = rms(b.l, 0, 80000);
            check(std::fabs(db(eb / ea)) < 0.15, f("smear %g keeps the energy (%.3f dB)", s, db(eb / ea)));
            check(s < 0.1f || peak(b.l, 0, 80000) < 0.6f * peak(a.l, 0, 80000), f("smear %g spreads the click: %g of its peak", s, peak(b.l, 0, 80000) / peak(a.l, 0, 80000)));
            c.delaySync = true;
            c.delay = static_cast<float>(knobOf(11, kDelaySteps)); // 1/8: 11025 frames at 120 bpm
            Made synced(c);
            c.smear = 0.0f;
            Made dry(c);
            const double late = centre(run(synced, in).l, 0, 80000) - centre(run(dry, in).l, 0, 80000);
            check(std::fabs(late) < 60.0, f("smear %g on 1/8: the energy is %.1f frames off the beat", s, late));
        }
    // Turning it, and switching it, makes no click and no level jump.
    if (mine())
        for (int way = 0; way < 2; ++way)
        {
            Controls c = plain(0.050);
            c.feedback = 0.5f;
            Made e(c);
            Play p;
            p.edit = [&](Engine& x, size_t at) {
                const double t = static_cast<double>(at) / kRate;
                x.controls.smear = way == 0 ? static_cast<float>(std::min(std::max(t - 0.5, 0.0), 1.0)) : std::fmod(t, 0.1) < 0.05 ? 0.0f : 0.7f;
            };
            const Stereo out = run(e, sine(200.0, 3.0, 0.3f), p);
            float most = 0.0f;
            for (size_t i = 30000; i + 1 < out.l.size(); ++i)
                most = std::max(most, std::fabs(out.l[i + 1] - 2.0f * out.l[i] + out.l[i - 1]));
            check(most < 0.01f && peak(out.l, 0, out.l.size()) < 1.0f, f(way ? "switching smear: no click (%g), peak %g" : "turning smear: no click (%g), peak %g", most, peak(out.l, 0, out.l.size())));
        }
}

void lfoTests()
{
    // On DELAY the LFO bends the pitch: a sine wobbles, a square plays two pitches.
    if (mine())
    {
        Controls c = plain(0.100);
        c.target = kToDelay;
        c.shape = kSquare;
        c.rate = static_cast<float>(rateKnob(1.0));
        c.amount = 0.3f;
        Made e(c);
        const Stereo out = run(e, sine(1000.0, 3.0));
        const int low = measure::strongest(out.l, 48000, 62000, 1000.0, 5.0, -100, 100), high = measure::strongest(out.l, 70000, 84000, 1000.0, 5.0, -100, 100);
        check(low < -5 && high > 5 && std::abs(low + high) < 30, f("a square on the delay: %g and %g cents", low * 5.0, high * 5.0));
    }
    // STEREO moves the shift on the right the other way.
    if (mine())
    {
        Controls c = plain(0.001);
        c.target = kToShift;
        c.amount = 0.5f; // rate 0: the LFO stays at the top, so the amount is a second shift
        c.stereo = true;
        Made e(c);
        const Stereo out = run(e, sine(1000.0, 2.2));
        const double by = shiftHertz(0.5, false);
        check(std::fabs(db(toneAt(out.l, 1000.0 + by, 44100) / 0.5)) < 0.05 && std::fabs(db(toneAt(out.r, 1000.0 - by, 44100) / 0.5)) < 0.05,
              f("rate 0 with STEREO: %+.1f Hz on the left and the opposite on the right", by));
    }
    // In step with the song, whatever happened before.
    if (mine())
        for (const int shape : {kSine, kSaw, kSquare, kRandom})
        {
            Controls c = plain(0.010);
            c.target = kToLowPass;
            c.lowPass = 0.5f;
            c.amount = 0.6f;
            c.shape = shape;
            c.lfoSync = true;
            c.rate = static_cast<float>(knobOf(8, kRateSteps)); // one beat
            Made a(c), b(c);
            Play p, q;
            p.bpm = q.bpm = 125.0; // a beat is 21168 frames, a whole number of ticks
            q.beat = 4.0;
            constexpr size_t kFour = 4 * 21168;
            const Stereo in = noise(5.0, 0.5f);
            Stereo late(in.l.size() - kFour);
            std::copy(in.l.begin() + kFour, in.l.end(), late.l.begin());
            std::copy(in.r.begin() + kFour, in.r.end(), late.r.begin());
            const Stereo x = run(a, in, p), y = run(b, late, q);
            float most = 0.0f;
            for (size_t i = 22050; i < y.l.size(); ++i)
                most = std::max(most, std::fabs(y.l[i] - x.l[i + kFour]));
            check(most < 2e-3f, f("shape %g: a start at beat 4 sounds like beat 4 (%g)", shape, most));
        }
    // The free random one is smooth, the synced one steps; both reach far and stay in range.
    if (mine())
        for (const bool sync : {false, true})
        {
            Controls c = plain(0.010);
            c.shape = kRandom;
            c.lfoSync = sync;
            c.rate = static_cast<float>(sync ? knobOf(14, kRateSteps) : rateKnob(8.0));
            Made e(c);
            Buffer v;
            Play p;
            p.block = 16;
            p.edit = [&](Engine& x, size_t) { v.push_back(x.view().lfo.load()); };
            run(e, noise(10.0, 0.1f), p);
            float low = 1.0f, high = -1.0f, step = 0.0f;
            for (size_t i = 2; i < v.size(); ++i)
                low = std::min(low, v[i]), high = std::max(high, v[i]), step = std::max(step, std::fabs(v[i] - v[i - 1]));
            check(low < -0.8f && high > 0.8f && low >= -1.0f && high <= 1.0f, f("random reaches %g .. %g", low, high));
            check(sync ? step > 0.2f : step < 0.02f, f(sync ? "synced it steps (%g)" : "free it glides (%g)", step));
        }
}

// Settings that move everything.
Controls wild(int k)
{
    Controls c;
    c.range = k % kRanges;
    c.shift = 0.37f - 0.21f * static_cast<float>(k % 5);
    c.antiReflect = k & 1;
    c.phase = 0.1f * static_cast<float>(k % 4);
    c.sideband = 1.0f - 0.4f * static_cast<float>(k % 6);
    c.delaySync = k & 2;
    c.delay = 0.2f + 0.07f * static_cast<float>(k % 11);
    c.feedback = 0.8f;
    c.cross = k & 4;
    c.highPass = 0.1f;
    c.lowPass = 0.8f;
    c.smear = k % 3 == 0 ? 0.0f : 0.3f * static_cast<float>(k % 3);
    c.mix = 0.6f;
    c.shape = k % kShapes;
    c.rate = 0.4f;
    c.lfoSync = k & 1;
    c.amount = 0.5f;
    c.stereo = k & 2;
    c.target = (k / 2) % kTargets;
    return c;
}

void ruleTests()
{
    // Compare a sleeping 64-frame callback with two shorter calls. The
    // latter always exercise the ordinary dry path and first-frame search.
    if (mine())
    {
        Made a(plain(0.001)), b(plain(0.001));
        const Song song{0.0, 1.5 / kRate, true};
        bool same = true;
        for (int side = 0; side < 2; ++side)
            for (int at = 0; at < 64; ++at)
            {
                a.reset();
                b.reset();
                a.controls.mix = b.controls.mix = 0.0f;
                float l[64]{}, r[64]{}, x[64], y[64];
                std::fill_n(x, 64, 1.0f);
                std::fill_n(y, 64, -1.0f);
                a.process(l, r, x, y, 64, song);
                b.process(l, r, l, r, 64, song);
                same &= a.resting() && b.resting() && a.view().tempo.load() == 90.0f && a.view().level.load() == 0.0f;
                same &= ! std::memcmp(l, x, sizeof l) && ! std::memcmp(r, y, sizeof r);
                a.controls.mix = b.controls.mix = 0.65f;
                const auto compare = [&] {
                    a.process(l, r, x, y, 64, song);
                    b.process(l, r, l, r, 31, song);
                    b.process(l + 31, r + 31, l + 31, r + 31, 33, song);
                    same &= ! std::memcmp(l, x, sizeof l) && ! std::memcmp(r, y, sizeof r);
                    std::fill_n(l, 64, 0.0f);
                    std::fill_n(r, 64, 0.0f);
                };
                l[3] = -0.0f;
                compare();
                r[60] = -1e-6f;
                compare();
                same &= a.resting() && b.resting();
                (side ? r : l)[at] = -0.75f;
                compare();
                same &= ! a.resting() && ! b.resting();
                compare(); // the repeat must arrive on the same frame too
            }
        check(same, "a sleeping block preserves tiny inputs and wakes on every frame of either channel");
    }
    if (mine())
    {
        Made reused(plain(0.012)), fresh(reused.controls);
        const Stereo in = click(2048);
        run(reused, in);
        if (! reused.init(96000.0) || ! fresh.init(96000.0))
            std::abort();
        const auto a = run(reused, in), b = run(fresh, in);
        check(a.l == b.l && a.r == b.r && peak(a.l, 1100, 1200) > 0.5f, "a free delay follows a new sample rate with its knob unchanged");
    }
    // How time is cut into blocks changes nothing, not a bit.
    if (mine())
        for (int k = 0; k < 16; ++k)
        {
            Made a(wild(k)), b(wild(k));
            Stereo in = noise(0.6, 0.6f, 0.4);
            Play p;
            p.beat = 1.0;
            const Stereo x = run(a, in, p);
            Stereo y(in.l.size());
            Noise n;
            const double perFrame = 2.0 / kRate;
            for (size_t at = 0; at < in.l.size();)
            {
                const auto want = static_cast<size_t>(1 + static_cast<int>((n.next() + 1.0f) * 31.9f));
                const size_t count = std::min(want, in.l.size() - at);
                // In place, too.
                std::copy(&in.l[at], &in.l[at] + count, &y.l[at]);
                std::copy(&in.r[at], &in.r[at] + count, &y.r[at]);
                b.process(&y.l[at], &y.r[at], &y.l[at], &y.r[at], static_cast<int>(count), {1.0 + static_cast<double>(at) * perFrame, perFrame, true});
                at += count;
            }
            check(x.l == y.l && x.r == y.r, f("setting %g: any blocks give the same sound", k));
            check(rms(x.l, 20000, 40000) > 0.01, f("setting %g: and it sounds", k));
        }
    // Ten controls moving together, with independent reads, gliding
    // smear taps and both chains of the shifter. Split every tick so
    // that the reference never runs a whole-tick kernel.
    if (mine())
    {
        Controls c = plain(0.01);
        c.antiReflect = c.cross = c.stereo = true;
        c.target = kToDelay;
        c.amount = 1.0f;
        Made a(c), b(c);
        Play p;
        p.playing = false;
        p.edit = [](Engine& e, size_t at) {
            const auto x = static_cast<float>(0.5 + 0.4 * std::sin(0.05 * static_cast<double>(at / 64)));
            Controls& values = e.controls;
            values.shift = values.sideband = 2.0f * x - 1.0f;
            values.phase = x - 0.5f;
            values.delay = values.smear = values.feedback = values.highPass = values.lowPass = values.mix = values.rate = x;
        };
        const Stereo in = noise(1.0, 0.3f), blocks = run(a, in, p);
        p.block = 1;
        const Stereo reference = run(b, in, p);
        check(blocks.l == reference.l && blocks.r == reference.r, "ten moving controls agree frame by frame");
    }
    // Delays of a few frames repeat what was only just written, and go through the engine another way. Frame by frame, in
    // odd pieces and in whole blocks it is still the same sound.
    for (int k = 0; k < 5 * 16; ++k)
        if (mine())
        {
            constexpr double kFrames[16] = {1, 1.4, 2, 3, 4, 5, 6.5, 7, 8, 9, 10.3, 12, 15, 17, 23, 31};
            constexpr float kSmear[5] = {0.0f, 0.02f, 0.1f, 0.3f, 1.0f};
            Controls c = plain(kFrames[k % 16] / kRate);
            c.smear = kSmear[k / 16];
            c.range = k % 3 == 0 ? kWide : kFine;
            c.shift = k % 4 == 0 || k % 7 == 5 ? 0.0f : 0.4f;
            c.sideband = k % 5 == 0 ? 0.2f : 1.0f;
            c.antiReflect = k % 2 == 0;
            c.cross = k % 7 == 3;
            c.feedback = k % 6 == 1 ? 1.0f : 0.7f;
            c.lowPass = k % 3 == 1 ? 1.0f : 0.8f;
            c.highPass = k % 3 == 2 ? 0.4f : 0.0f;
            c.mix = 0.6f;
            c.target = k % kTargets;
            c.amount = k % 4 == 1 ? 0.0f : 0.3f;
            c.stereo = k % 8 > 3;
            c.rate = 0.6f;
            const Stereo in = noise(0.08, k % 5 == 2 ? 1.5f : 0.5f, 0.02);
            Buffer sound[3][2];
            for (int way = 0; way < 3; ++way)
            {
                Made e(c);
                Stereo out(in.l.size());
                Noise n;
                for (size_t at = 0; at < in.l.size();)
                {
                    const size_t piece = way == 0 ? 64 : way == 1 ? 1 : static_cast<size_t>(1 + static_cast<int>((n.next() + 1.0f) * 10.9f));
                    // SMEAR and DELAY are on their way after the first, SHIFT leaves or reaches 0 after both.
                    const size_t turns = 1600, again = 2705;
                    const size_t count = std::min({piece, in.l.size() - at, at < turns ? turns - at : at < again ? again - at : in.l.size()});
                    if (at == turns || at == again)
                        e.controls.shift = e.controls.shift == 0.0f ? 0.4f : 0.0f;
                    if (at == turns)
                    {
                        e.controls.smear = 0.5f - 0.4f * c.smear;
                        e.controls.delay = static_cast<float>(delayKnob((kFrames[k % 16] + 4.0) / kRate));
                        e.controls.sideband = -0.5f;
                    }
                    e.process(&in.l[at], &in.r[at], &out.l[at], &out.r[at], static_cast<int>(count), {0.0, 2.0 / kRate, false});
                    at += count;
                }
                sound[way][0] = out.l;
                sound[way][1] = out.r;
            }
            const std::string what = f("delay of %g frames, smear %g, setting %g: ", kFrames[k % 16], c.smear, k);
            check(sound[0][0] == sound[1][0] && sound[0][1] == sound[1][1], what + "the same frame by frame");
            check(sound[0][0] == sound[2][0] && sound[0][1] == sound[2][1], what + "the same in odd pieces");
            check(rms(sound[0][0], 1000, 4000) > 0.01, what + "it sounds");
        }
    // Full feedback stays in bounds, for a minute, from any setting.
    if (mine())
        for (int k = 0; k < 12; ++k)
        {
            Controls c = wild(k);
            c.feedback = 1.0f;
            c.mix = 1.0f;
            Made e(c);
            const Stereo out = run(e, noise(2.0, 1.0f, 28.0));
            check(peak(out.l, 0, out.l.size()) < 6.0f, f("setting %g at full feedback peaks at %g", k, peak(out.l, 0, out.l.size())));
            check(peak(out.l, out.l.size() - 44100, out.l.size()) < 2.2f, f("setting %g settles at %g", k, peak(out.l, out.l.size() - 44100, out.l.size())));
        }
    // Moving every control at once does no harm.
    if (mine())
    {
        Made e;
        Noise n;
        Play p;
        p.edit = [&](Engine& x, size_t at) {
            if (at % 640 != 0)
                return;
            const auto pick = [&](int count) { return static_cast<int>((n.next() + 1.0f) * 0.4999f * static_cast<float>(count)); };
            const auto one = [&] { return std::min(std::max((n.next() + 1.0f) * 0.55f - 0.05f, 0.0f), 1.0f); };
            Controls& c = x.controls;
            c = {pick(kRanges), n.next(), pick(2) == 1, n.next() * 0.5f, n.next(), one(), pick(2) == 1, one(), pick(2) == 1, one(), one(),
                 one(), one(), pick(kShapes), one(), pick(2) == 1, n.next(), pick(2) == 1, pick(kTargets)};
            x.noteOn(pick(128));
        };
        const Stereo out = run(e, noise(60.0, 0.7f), p);
        const float most = std::max(peak(out.l, 0, out.l.size()), peak(out.r, 0, out.r.size()));
        check(most < 8.0f, f("a minute of random edits peaks at %g", most));
    }
    // MIX: 0 is the input, untouched.
    if (mine())
    {
        Controls c = wild(3);
        c.mix = 0.0f;
        Made e(c);
        const Stereo in = noise(0.5, 0.9f), out = run(e, in);
        check(in.l == out.l && in.r == out.r, "MIX 0 is the input");
    }
    // Quiet input still passes through MIX, even when the first sound arrives
    // part way through a vector. Compare the in-place block with single frames.
    if (mine())
    {
        Controls c = plain(0.00002);
        c.mix = 0.45f;
        c.feedback = 0.55f;
        c.shift = 0.4f;
        c.range = kBeat;
        c.smear = 0.03f;
        Made whole(c), split(c);
        Play one;
        one.block = 1;
        one.playing = false;
        for (int at = 0; at <= 64; ++at)
        {
            whole.reset();
            split.reset();
            Stereo in(64);
            for (int i = 0; i < 64; ++i)
            {
                in.l[i] = (i & 1) ? 1e-6f : -5e-7f;
                in.r[i] = (i & 2) ? -1e-6f : 5e-7f;
            }
            if (at < 64)
                (at & 1 ? in.l : in.r)[at] = 0.25f;
            const Stereo expected = run(split, in, one);
            whole.process(in.l.data(), in.r.data(), in.l.data(), in.r.data(), 64, {});
            check(in.l == expected.l && in.r == expected.r && whole.resting() == (at == 64), f("wake in place at frame %g", at));
        }
    }
    // Opposite depths exchange left and right. When both depths reach
    // zero, the two oscillators must keep their different phase histories.
    if (mine())
    {
        Controls c = plain(0.002);
        c.stereo = true;
        c.shift = 0.25f;
        c.amount = 0.07f;
        Made a(c), b(c);
        b.controls.amount = -c.amount;
        Play p;
        p.edit = [](Engine& e, size_t at) {
            if (at >= 4096)
                e.controls.amount = 0.0f;
        };
        const Stereo in = sine(440.0, 0.5);
        const Stereo x = run(a, in, p), y = run(b, in, p);
        check(x.l != x.r && x.l == y.r && x.r == y.l, "stereo phase history survives a return to zero depth");
    }
    // Integer smear taps wrap while the shortest delay is feeding back. Compare
    // the steady path with partial ticks and the transition to moving taps.
    if (mine())
    {
        Controls c = plain(0.00002);
        c.range = kBeat;
        c.shift = 0.4f;
        c.feedback = 0.55f;
        c.smear = 0.03f;
        Made a(c), b(c);
        Play odd;
        odd.block = 7;
        odd.playing = false;
        Play whole;
        whole.playing = false;
        const Stereo in = noise(0.2, 0.5f);
        for (float amount : {0.03f, 0.75f, 0.03f})
        {
            a.controls.smear = b.controls.smear = amount;
            const Stereo x = run(a, in, whole), y = run(b, in, odd);
            check(x.l == y.l && x.r == y.r, f("short feedback with smear %g matches in odd blocks", amount));
        }
    }
    // It goes to rest when all has faded, starts again like new, and never carries anything over.
    if (mine())
        for (int k = 0; k < 8; ++k)
        {
            Controls c = wild(k);
            c.feedback = 0.4f;
            Made e(c), fresh(c);
            Play still;
            still.playing = false;
            const Stereo burst = noise(0.2, 0.8f, 30.0), first = run(e, burst, still);
            check(e.resting(), f("setting %g rests in the end", k));
            size_t last = 0;
            for (size_t i = 0; i < first.l.size(); ++i)
                if (std::fabs(first.l[i]) > 1e-6f || std::fabs(first.r[i]) > 1e-6f)
                    last = i;
            check(last < e.tail() + 8820.0, f("setting %g is quiet after %.1f s, and says %.1f s", k, static_cast<double>(last) / kRate, e.tail() / kRate));
            check(run(e, burst, still).l == run(fresh, burst, still).l, f("setting %g starts again like new", k));
            e.reset();
            check(peak(run(e, Stereo(44100), still).l, 0, 44100) == 0.0f, "nothing in, nothing out");
        }
    // Also where the whole delay line is full of old sound, and the time is so short that much of what is read is older.
    if (mine())
        for (const double frames : {1.5, 2.4, 3.3, 4.7, 5.6, 6.5, 7.5, 8.6})
        {
            Controls c = plain(frames / kRate);
            Made e(c), fresh(c);
            Play still;
            still.playing = false;
            run(e, noise(3.5, 1.0f, 1.0), still);
            check(e.resting(), "it rests");
            const Stereo burst = noise(0.05, 0.3f);
            check(run(e, burst, still).l == run(fresh, burst, still).l, f("a delay of %g frames starts again like new", frames));
        }
    if (mine())
    {
        Made e(wild(5));
        Stereo in = noise(0.5, 0.5f);
        in.l[9000] = std::numeric_limits<float>::quiet_NaN();
        in.r[9001] = std::numeric_limits<float>::infinity();
        run(e, in);
        const Stereo out = run(e, noise(0.5, 0.5f));
        bool fine = true;
        for (size_t i = 0; i < out.l.size(); ++i)
            fine &= std::isfinite(out.l[i]) && std::isfinite(out.r[i]);
        check(fine && rms(out.l, 0, out.l.size()) > 0.01, "it gets over a broken input");
    }
    if (mine())
        for (int side = 0; side < 2; ++side)
        {
            Controls c = wild(5);
            c.cross = false;
            Made e(c);
            Stereo in = noise(0.5, 0.5f);
            (side ? in.r : in.l)[9000] = std::numeric_limits<float>::quiet_NaN();
            run(e, in);
            const Stereo out = run(e, noise(0.5, 0.5f));
            check(std::isfinite(peak(out.l, 0, out.l.size())) && rms(out.l, 0, out.l.size()) > 0.01 && rms(out.r, 0, out.r.size()) > 0.01,
                  "and over one that is broken on one side");
        }
}

// Nothing grows from repeat to repeat, whatever PHASE is: also not where no one hears it, next to 0 Hz and to half the
// sample rate.
void edgeTests()
{
    for (const double degrees : {-180.0, -150.0, -135.0, -110.0, -90.0, -60.0, -45.0, -30.0, -10.0, 10.0, 30.0, 45.0, 60.0, 90.0, 135.0, 160.0})
        if (mine())
            for (int k = 0; k < 8; ++k)
            {
                Controls c = plain(0.003);
                c.phase = static_cast<float>(degrees / 360.0);
                c.feedback = 0.95f;
                c.sideband = k & 1 ? -1.0f : 1.0f;
                c.antiReflect = (k & 2) != 0;
                c.lowPass = k & 4 ? 0.9f : 1.0f;
                Made e(c);
                const Stereo out = run(e, noise(0.2, 0.5f, 4.8));
                const float left = std::max(peak(out.l, 200000, 220000), peak(out.r, 200000, 220000));
                check(left < 1e-4f && peak(out.l, 0, 44100) < 4.0f, f("phase %g, setting %g: %g is left after 1500 repeats", degrees, k, left));
            }
    // One turn in 50 seconds
    if (mine())
    {
        Controls c = plain(0.003);
        c.range = kFine;
        c.shift = static_cast<float>(shiftKnob(0.02, false));
        c.feedback = 0.97f;
        Made e(c);
        const Stereo out = run(e, noise(1.0, 0.2f, 59.0));
        check(peak(out.l, 5 * 44100, 60 * 44100) < 1e-3f, f("turning slowly: %g after five seconds", peak(out.l, 5 * 44100, 60 * 44100)));
    }
    // An echo that is fed all the time, for as long as it would take
    if (mine())
        for (const double degrees : {-135.0, 45.0, -45.0})
        {
            Controls c = plain(0.25);
            c.phase = static_cast<float>(degrees / 360.0);
            c.feedback = 0.9f;
            Made e(c);
            const Stereo out = run(e, sine(441.0, 60.0, 0.1f));
            const size_t from = out.l.size() - 44100;
            check(toneAt(out.l, 22049.0, from) + toneAt(out.l, 22045.0, from) < 1e-4, f("phase %g, fed for a minute: %g near half the sample rate", degrees, toneAt(out.l, 22049.0, from)));
            check(peak(out.l, from, out.l.size()) < 1.2f, f("phase %g, fed for a minute, peaks at %g", degrees, peak(out.l, from, out.l.size())));
        }
    // Any shift: what a repeat takes away from an edge, the next one can bring back. And a slow one, or an LFO, in step with
    // the delay, meets the same sound at the same angle each time.
    const auto gone = [](const Controls& c, const std::string& what) {
        Made e(c);
        const Stereo out = run(e, noise(1.0, 0.1f, 39.0));
        const float left = std::max(peak(out.l, 35 * 44100, 40 * 44100), peak(out.r, 35 * 44100, 40 * 44100));
        check(left < 0.01f, what + f(": %g is left after 40 seconds", left));
    };
    for (const double hertz : {77.0, 130.0, 300.0, 700.0, -85.0, -200.0, 1.84, -0.4})
        for (const double seconds : {0.125, 0.25})
            if (mine())
            {
                Controls c = plain(seconds);
                c.range = std::fabs(hertz) > 200.0 ? kWide : kFine;
                c.shift = static_cast<float>(shiftKnob(hertz, c.range == kWide));
                c.feedback = 0.93f;
                gone(c, f("shift %g Hz, %g s", hertz, seconds));
            }
    for (const int target : {kToPhase, kToShift})
        if (mine())
        {
            Controls c = plain(0.25);
            c.shape = kSquare;
            c.rate = static_cast<float>(rateKnob(target == kToPhase ? 2.0 : 4.0));
            c.amount = target == kToPhase ? 0.25f : 0.1f;
            c.target = target;
            c.feedback = 0.93f;
            gone(c, f("an LFO in step with the delay, target %g", target));
        }
    // A moving delay can stretch a return enough to build up even with the shifter bypassed. The
    // input stays well below the bend in the feedback path. Check both while feeding it and after.
    struct Sweep
    {
        double seconds, hertz;
        int shape;
        float depth, feedback;
    };
    const Sweep sweeps[] = {{0.025, 16, kSine, 1.0f, 0.9f}, {0.25, 20, kSine, 1.0f, 0.9f},
                            {0.012, 20, kSquare, 0.5f, 0.95f}, {0.005, 32, kSine, 0.5f, 0.95f}};
    for (const Sweep& sweep : sweeps)
        if (mine())
        {
            Controls c = plain(sweep.seconds);
            c.target = kToDelay;
            c.shape = sweep.shape;
            c.rate = static_cast<float>(rateKnob(sweep.hertz));
            c.amount = sweep.depth;
            c.feedback = sweep.feedback;
            Made e(c);
            const Stereo in = noise(2.0, 0.02f, 28.0);
            const Stereo out = run(e, in);
            const float most = std::max(peak(out.l, 0, out.l.size()), peak(out.r, 0, out.r.size()));
            const std::string what = f("delay %g ms, LFO %g Hz", 1000.0 * sweep.seconds, sweep.hertz);
            check(most > 0.01f && most < 0.2f, what + f(": peak %g", most));
            check(e.resting(), what + ": the repeats die away");
            if (sweep.hertz == 16)
            {
                e.reset();
                Play odd;
                odd.block = 13;
                const Stereo split = run(e, in, odd);
                check(split.l == out.l && split.r == out.r, "the moving delay gives the same sound after reset in odd blocks");
            }
        }
    // The edges are where the sample rate puts them.
    for (const double rate : {48000.0, 96000.0, 192000.0})
        if (mine())
        {
            Engine e;
            e.init(rate);
            e.controls = plain(0.05);
            e.controls.phase = -0.125f;
            e.controls.feedback = 1.0f;
            const Stereo out = run(e, noise(1.0, 0.1f, 39.0));
            const auto second = static_cast<size_t>(rate);
            const float early = peak(out.l, second, 2 * second), late = peak(out.l, out.l.size() - second, out.l.size());
            check(late < 1.1f * early, f("phase -45 at %g Hz: %g at first, %g later", rate, early, late));
        }
    // The filters close without a click, and once.
    if (mine())
        for (const double hertz : {0.3, -0.3})
        {
            Controls c = plain(0.004);
            c.range = kFine;
            c.shift = static_cast<float>(shiftKnob(hertz, false));
            c.feedback = 0.75f;
            Made e(c);
            const Stereo out = run(e, sine(55.0, 20.0, 0.25f));
            float bend = 0.0f;
            for (size_t i = 2 * 4410; i + 3 < out.l.size() - 64; ++i)
                bend = std::max(bend, std::fabs(out.l[i + 3] - 3.0f * out.l[i + 2] + 3.0f * out.l[i + 1] - out.l[i]));
            check(bend < 1e-3f, f("the filters close softly at %g Hz: the largest bend is %g", hertz, bend));
        }
    // The last increment of a Fine shift can be too small for a bend but still turn the oscillator.
    if (mine())
    {
        Controls c = plain(0.01);
        c.shift = 0.01f;
        Made e(c);
        run(e, noise(0.1, 0.1f));
        e.controls.shift = 0.0f;
        run(e, noise(1.0, 0.1f));
        check(e.view().turn.load() == 0, "returning a small positive shift to zero bypasses the shifter");
        run(e, noise(0.01, 0.1f));
        check(e.view().turn.load() == 0, "the oscillator stays at zero");
    }
    // A different patch was playing before the reset.
    if (mine())
    {
        Controls c = plain(0.001);
        c.range = kWide;
        c.shift = -1.0f;
        Made used(c);
        run(used, noise(0.1, 0.1f));
        used.reset();
        c.shift = 0.2f;
        used.controls = c;
        Made fresh(c);
        const Stereo in = noise(0.1, 0.1f);
        check(run(used, in).l == run(fresh, in).l, "after reset, a new shift starts like a fresh instance");
    }
    // A reset leaves the delay and smear rings full. Only their first reads clear old sound.
    if (mine())
    {
        Controls c = plain(0.8);
        c.smear = 1.0f;
        Made used(c), fresh(c);
        run(used, noise(3.2, 0.2f));
        used.reset();
        Play p;
        p.block = 37;
        p.edit = [](Engine& e, size_t at) {
            e.controls.delay = at < 10000 ? 1.0f : 0.5f;
            e.controls.target = kToDelay;
            e.controls.rate = 0.7f;
            e.controls.amount = at < 6000 ? 0.0f : 0.8f;
            e.controls.stereo = true;
            e.controls.smear = at < 20000 || at > 40000 ? 1.0f : 0.0f;
        };
        const Stereo in = noise(1.2, 0.1f);
        const Stereo a = run(used, in, p), b = run(fresh, in, p);
        check(a.l == b.l && a.r == b.r, "shared and split delay taps read silence before the first frame after reset");
    }
    // PHASE goes back to nothing: then a drum keeps its edge again, as if it had never moved.
    if (mine())
    {
        Controls c = plain(0.1);
        c.feedback = 0.9f;
        Made a(c), b(c);
        Play turns;
        turns.edit = [](Engine& e, size_t at) { e.controls.phase = at > 4410 && at < 22050 ? 0.2f : 0.0f; };
        Stereo in = noise(4.0, 1e-3f); // it stays awake
        in.l[88200] = in.r[88200] = 1.0f;
        const auto tenth = [&](Engine& e, const Play& p) { return peak(run(e, in, p).l, 88200 + 44000, 88200 + 44200); };
        const float still = tenth(a, {}), after = tenth(b, turns);
        check(still > 0.3f && after > 0.99f * still, f("after PHASE the tenth repeat of a click is at %g, before at %g", after, still));
    }
    if (mine())
    {
        Made e;
        e.noteOn(72);
        e.reset();
        check(e.view().note.load() == static_cast<float>(kFirstNote), f("after a reset the panel shows note %g", e.view().note.load()));
    }
    // At 100 % the filters open again where nothing grows.
    if (mine())
    {
        Controls c = plain(0.01);
        c.feedback = 1.0f;
        c.phase = 0.25f;
        Made a(c), b(c);
        Play turns;
        turns.edit = [](Engine& e, size_t at) { e.controls.phase = at < 5 * 44100 ? -0.125f : 0.25f; };
        Stereo in = noise(1.0, 1e-4f, 29.0);
        in.l[28 * 44100] = in.r[28 * 44100] = 1.0f;
        const float fresh = peak(run(a, in).l, 29 * 44100, 30 * 44100), after = peak(run(b, in, turns).l, 29 * 44100, 30 * 44100);
        check(std::fabs(after - fresh) < 0.02f * fresh, f("the filters open again: a click after 100 repeats at %g, without them at %g", after, fresh));
    }
}

void lawTests()
{
    if (! mine())
        return;
    bool rate = true, delay = true;
    const auto match = [&](float x) {
        rate = rate && audioRate(x) == static_cast<float>(rateHertz(x));
        delay = delay && audioDelay(x) == static_cast<float>(delaySeconds(x));
    };
    for (int i = 0; i <= 4096; ++i)
        match(i / 4096.0f);
    for (int i = 1; i <= 100; ++i)
        match(std::ldexp(1.0f, -i));
    for (int i = 0; i < 2100; ++i)
        match(static_cast<float>(0.5 + 0.4 * std::sin(0.05 * i)));
    check(rate, "audio rate matches the saved curve rounded to float");
    check(delay, "audio delay matches the saved curve rounded to float");
    for (double sr : {8000.0, kRate, 48000.0, 192000.0})
    {
        Engine e;
        if (! e.init(sr))
            std::abort();
        bool same = true;
        const auto compare = [&](float feedback) {
            e.controls.feedback = feedback;
            const double repeats = feedback < 1e-6f ? 1.0 : 1.0 + std::log(1e-6) / std::log(static_cast<double>(feedback));
            const double frames = (std::min(repeats, 100000.0) + 1.0) * (3.05 + 0.2) * sr;
            const uint32_t expected = feedback > 0.9999f || frames >= 2.0e9 ? UINT32_MAX : static_cast<uint32_t>(frames);
            same = same && e.tail() == expected;
        };
        for (int i = 0; i < 4096; ++i)
            compare(i / 4096.0f);
        for (int i = 0; i < 2100; ++i)
            compare(static_cast<float>(0.5 + 0.4 * std::sin(0.05 * i)));
        for (float edge : {1e-6f, 0.9999f})
        {
            compare(std::nextafter(edge, 0.0f));
            compare(edge);
            compare(std::nextafter(edge, 1.0f));
        }
        check(same, f("tail agrees to the frame with the original logarithm at %g Hz", sr));
    }
    const double marks[] = {0.0, 3.1, 10.7, 30.0, 78.4, 200.0};
    for (int i = 0; i <= 5; ++i)
        check(std::fabs(shiftHertz(i / 5.0, false) - marks[i]) < 0.6, f("shift %g: %g Hz", i / 5.0, shiftHertz(i / 5.0, false)));
    for (const double x : {0.0, 0.1, 0.33, 0.5, 0.77, 1.0})
    {
        check(std::fabs(shiftKnob(shiftHertz(-x, true), true) + x) < 1e-9, "shift, there and back");
        check(std::fabs(delayKnob(delaySeconds(x)) - x) < 1e-9, "delay, there and back");
        check(std::fabs(rateKnob(rateHertz(x)) - x) < 1e-9, "rate, there and back");
        check(std::fabs(highPassKnob(highPassHertz(x)) - x) < 1e-9, "high-pass, there and back");
        check(std::fabs(lowPassKnob(lowPassHertz(x)) - x) < 1e-9, "low-pass, there and back");
    }
    check(delaySeconds(0.0) == 0.02e-3 && std::fabs(delaySeconds(1.0) - 1.0) < 1e-9 && rateHertz(0.0) == 0.0 && std::fabs(rateHertz(1.0) - 100.0) < 1e-9, "the ends");
    for (int i = 1; i < kDelaySteps; ++i)
        check(kDelayBeats[i] > kDelayBeats[i - 1], "delay steps rise");
    for (int i = 1; i < kRateSteps; ++i)
        check(kRateBeats[i] < kRateBeats[i - 1], "rate steps rise");
}

void drawingTests()
{
    if (! mine())
        return;
    double worst = 0.0;
    for (int i = -40000; i <= 40000; ++i)
    {
        const float turns = static_cast<float>(i) * 0.02513f;
        const Around a(turns);
        const double angle = measure::kTwoPi * static_cast<double>(turns);
        worst = std::max({worst, std::fabs(static_cast<double>(a.across) - std::sin(angle)), std::fabs(static_cast<double>(a.up) - std::cos(angle))});
    }
    check(worst < 1e-6, f("a place on a circle is right to %g", worst));
    worst = 0.0;
    for (float x = 1e-30f; x < 1e30f; x *= 1.0137f)
        worst = std::max(worst, std::fabs(static_cast<double>(log2Of(x)) - std::log2(static_cast<double>(x))));
    check(worst < 1e-5, f("a logarithm is right to %g", worst));
    check(log2Of(1.0f) == 0.0f && log2Of(8.0f) == 3.0f && log2Of(0.0f) < -100.0f, "logarithms of 1, 8 and 0");

    // Strokes and dots leave out what they do not reach. Every pixel must be what the whole canvas, pixel by pixel, gives.
    constexpr int kWide = 97, kHigh = 61, kStride = 101;
    std::vector<uint32_t> drawn(kStride * kHigh), whole(kStride * kHigh);
    uint32_t seed = 5;
    const auto random = [&](float from, float to) {
        seed = seed * 1664525u + 1013904223u;
        return from + (to - from) * static_cast<float>(seed >> 8) * (1.0f / 16777216.0f);
    };
    int wrong = 0;
    for (int n = 0; n < 1500; ++n)
    {
        const float x0 = random(-12, 109), y0 = random(-12, 73), weight = random(1.0f, 24.0f), reach = n % 5 == 0 ? 120.0f : 14.0f;
        float x1 = x0 + random(-reach, reach), y1 = y0 + random(-reach, reach);
        if (n % 3 == 0)
            x1 = x0, y1 = y0;
        else if (n % 7 == 0)
            y1 = y0 + random(-0.7f, 0.7f);
        else if (n % 11 == 0)
            x1 = x0;
        const Rect clip = n % 2 ? Rect{0, 0, kWide, kHigh} : Rect{static_cast<int>(random(0, 50)), static_cast<int>(random(0, 30)), static_cast<int>(random(1, 47)), static_cast<int>(random(1, 31))};
        const uint32_t ink = 0xff000000u | seed >> 8;
        for (size_t i = 0; i < drawn.size(); ++i)
            drawn[i] = whole[i] = 0xff000000u | static_cast<uint32_t>(i) * 2654435u >> 8;
        Canvas c(drawn.data(), kWide, kHigh, kStride);
        c.setClip(clip);
        c.stroke(x0, y0, x1, y1, ink, weight);
        const float edge = 0.25f * (weight + 1) * (weight + 1), dx = x1 - x0, dy = y1 - y0, inv = 1.0f / std::max(0.0001f, dx * dx + dy * dy);
        int off = 0;
        for (int y = 0; y < kHigh; ++y)
            for (int x = 0; x < kStride; ++x)
            {
                uint32_t& pixel = whole[static_cast<size_t>(y * kStride + x)];
                const float px = static_cast<float>(x) - x0, py = static_cast<float>(y) - y0;
                const float t = std::min(std::max((px * dx + py * dy) * inv, 0.0f), 1.0f), u = px - t * dx, v = py - t * dy;
                const float covered = edge - u * u - v * v;
                if (covered > 0.0f && clip.contains(x, y))
                {
                    const uint32_t a = std::min(256u, static_cast<uint32_t>(covered * (256.0f / weight)));
                    const auto part = [&](uint32_t mask) { return (((ink & mask) * a + (pixel & mask) * (256 - a)) >> 8) & mask; };
                    pixel = 0xff000000u | part(0xff00ff) | part(0xff00);
                }
                const uint32_t is = drawn[static_cast<size_t>(y * kStride + x)];
                for (int shift = 0; shift < 32; shift += 8)
                    off = std::max(off, std::abs(static_cast<int>(is >> shift & 255) - static_cast<int>(pixel >> shift & 255)));
            }
        wrong += off > 1; // the two ways round their sums a little differently
    }
    check(wrong == 0, f("%g of 1500 strokes are not whole", wrong));
}
} // namespace

int main(int argc, char** argv)
{
    for (int i = 1; i < argc; ++i)
        if (! std::strcmp(argv[i], "--part") && i + 2 < argc)
        {
            gPart = std::atoi(argv[i + 1]) - 1;
            gParts = std::max(std::atoi(argv[i + 2]), 1);
        }
        else if (! std::strcmp(argv[i], "--talk"))
            gTalk = true;
    lawTests();
    drawingTests();
    shiftTests();
    delayTests();
    filterTests();
    smearTests();
    lfoTests();
    ruleTests();
    edgeTests();
    std::printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
