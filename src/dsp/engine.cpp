// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
#include "engine.h"
#include "audio_curves.h"
#include "arm_ticks.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

namespace spirals
{

namespace
{
constexpr int kFew = 4;                    // fewer frames than this go one by one
constexpr int kGuard = 16;                 // frames repeated behind the end of the line
constexpr size_t kCacheLine = 32;          // bytes: what begins on one is read from as few of them as there can be
constexpr double kLongest = 3.05;          // seconds: 1/2 at 40 bpm is 3
constexpr float kQuiet = 1e-6f;
constexpr double kTurn = 4294967296.0;     // a whole turn of a phase
constexpr double kPart = 16777216.0;       // one frame of a reading place
constexpr float kMostPull = 1.0f, kMostDrag = 0.6f; // how fast the delay time moves, in frames for each frame: up an octave, down 16 semitones

// The smear's stages, in milliseconds at 100 %. Both channels delay by the same in all.
constexpr float kLengths[Engine::kStages][2] = {{31.804f, 29.891f}, {24.239f, 25.837f}, {18.070f, 16.915f}, {13.302f, 14.725f}, {9.631f, 8.779f}, {6.554f, 7.453f}};
constexpr float kLongestStage = 32.0f;

// While it lives, numbers too small to matter are 0. They would cost the processor a lot of time.
class FlushTiny
{
public:
#if defined(__aarch64__)
    FlushTiny()
    {
        asm volatile("mrs %0, fpcr" : "=r"(old_));
        asm volatile("msr fpcr, %0" : : "r"(old_ | (1ull << 24)));
    }
    ~FlushTiny() { asm volatile("msr fpcr, %0" : : "r"(old_)); }

private:
    uint64_t old_;
#elif defined(__arm__)
    FlushTiny()
    {
        asm volatile("vmrs %0, fpscr" : "=r"(old_));
        asm volatile("vmsr fpscr, %0" : : "r"(old_ | (1u << 24)));
    }
    ~FlushTiny() { asm volatile("vmsr fpscr, %0" : : "r"(old_)); }

private:
    uint32_t old_;
#elif defined(__SSE__)
    FlushTiny() : old_(__builtin_ia32_stmxcsr()) { __builtin_ia32_ldmxcsr(old_ | 0x8040); }
    ~FlushTiny() { __builtin_ia32_ldmxcsr(old_); }

private:
    unsigned old_;
#endif
};

// 2^x for -100 .. 100, within 2 parts in 10 million.
inline float exp2Of(float x)
{
    const int whole = static_cast<int>(x + 128.5f) - 128;
    const float f = x - static_cast<float>(whole);
    const float y = 1.0f + f * (0.69314718f + f * (0.24022651f + f * (0.055504109f + f * (0.0096181291f + f * (0.0013333558f + f * 0.00015403530f)))));
    const int32_t bits = (whole + 127) << 23;
    float scale;
    std::memcpy(&scale, &bits, sizeof scale);
    return y * scale;
}
// tan(x) for 0 .. 1.5
inline float tangent(float x)
{
    const float y = 0.5f * x, q = y * y;
    const float h = y * (945.0f + q * (-105.0f + q)) / (945.0f + q * (-420.0f + 15.0f * q));
    return 2.0f * h / (1.0f - h * h);
}
inline float clampTo(float x, float low, float high) { return x < low ? low : x > high ? high : x; }
inline double clampTo(double x, double low, double high) { return x < low ? low : x > high ? high : x; }
inline float higher(float a, float b) { return a > b ? a : b; }
inline float absolute(float x) { return x < 0.0f ? -x : x; }
inline double absolute(double x) { return x < 0.0 ? -x : x; }
inline int32_t floorOf(double x)
{
    const auto i = static_cast<int32_t>(x);
    return static_cast<double>(i) > x ? i - 1 : i;
}
inline int nearest(double x) { return floorOf(x + 0.5); }
// To the nearest whole turn: -0.5 .. 0.5
inline float wrapped(float turns)
{
    if (turns >= -0.5f && turns < 0.5f)
        return turns;
    return turns - static_cast<float>(nearest(turns));
}
inline uint32_t turnOf(double turns) { return static_cast<uint32_t>((turns - floorOf(turns)) * kTurn); }
inline uint32_t turnOf(float turns) { return static_cast<uint32_t>(static_cast<int32_t>(wrapped(turns) * 4294967040.0f)); }
inline void sinCos(float turns, float& s, float& c)
{
    // Preserve the two original conversions, including the rounding of
    // the quarter turn before multiplying by the phase scale.
    const uint32_t at[4] = {turnOf(turns - 0.25f) + 0x40000000u, turnOf(turns) + 0x40000000u, 0, 0};
    unpair(first(sine(angles(at))), &s, &c);
}
inline void follow(float& x, float aim, float amount)
{
    const float d = aim - x;
    x = absolute(d) < 1e-5f ? aim : x + d * amount;
}

inline int nextPower(int n)
{
    int p = 1;
    while (p < n)
        p *= 2;
    return p;
}

// The phase network: two chains of all-pass sections in z^-2 that stay a quarter turn apart. It is worked out so that the
// other sideband is where the ear does not find it, and the lows are not held back longer than that takes: a quarter turn
// costs time, most of it below 200 Hz. At 44.1 kHz the other sideband is 83 dB down from 300 Hz up, 72 dB from 120 Hz,
// 58 dB from 60 Hz and 40 dB from 30 Hz.
alignas(16) constexpr float kQuarter[2][Engine::kSections + 2] = {{0.0556947781f, 0.3817677122f, 0.6964875935f, 0.8727366918f, 0.9533324568f, 0.9876200452f},
                                                                  {0.1998893319f, 0.5553370422f, 0.8005051263f, 0.9212743797f, 0.9742174122f, 0.9964136133f}};

// ---- Reading between two frames ------------------------------------------------------------------------------------

constexpr int kPhases = 128, kTaps = 16;
// The reading place moves at a speed. Above 1 the pitch goes up, and what would pass half the sample rate has to go first:
// one filter for each of these speeds.
constexpr int kSpeeds = 8, kNear = kSpeeds, kNearest = kSpeeds + 1;
constexpr float kSpeed[kSpeeds] = {1.0f, 1.125f, 1.25f, 1.5f, 1.75f, 2.0f, 2.5f, 3.0f};

// 16 weights for each of 129 places between two frames, the oldest frame first.
struct Kernels
{
    alignas(kCacheLine) float rows[kSpeeds + 2][kPhases + 1][2 * kTaps];
    Kernels();
};
const Kernels& kernels()
{
    static const Kernels k;
    return k;
}

double sinc(double x) { return std::fabs(x) < 1e-9 ? 1.0 : std::sin(3.14159265358979323846 * x) / (3.14159265358979323846 * x); }

Kernels::Kernels()
{
    std::memset(rows, 0, sizeof rows);
    double wave[160]; // 64 is half a turn. The loudness below asks for a quarter of a million of these.
    for (int n = 0; n < 160; ++n)
        wave[n] = std::sin(3.14159265358979323846 * n / 64.0);
    // From 8 frames on, eight frames on each side: the weights with the least error below `pass`, and the least left above
    // `stop` (both in turns for each frame), of those whose sum is 1.
    for (int s = 0; s < kSpeeds; ++s)
    {
        const double pass = s == 0 ? 0.37 : 0.35 / kSpeed[s], stop = s == 0 ? 0.5 : std::min(0.575 / kSpeed[s], 0.4999);
        double band[kTaps]; // the error's matrix: the same along each diagonal
        for (int d = 0; d < kTaps; ++d)
            band[d] = 2.0 * pass * sinc(2.0 * pass * d) + sinc(d) - 2.0 * stop * sinc(2.0 * stop * d);
        double m[kTaps][kTaps]; // its Cholesky factor
        for (int i = 0; i < kTaps; ++i)
            for (int j = 0; j <= i; ++j)
            {
                double x = band[i - j] + (i == j ? 1e-12 : 0.0);
                for (int k = 0; k < j; ++k)
                    x -= m[i][k] * m[j][k];
                m[i][j] = i == j ? std::sqrt(x) : x / m[j][j];
            }
        const auto solve = [&](double* x) {
            for (int i = 0; i < kTaps; ++i)
            {
                for (int k = 0; k < i; ++k)
                    x[i] -= m[i][k] * x[k];
                x[i] /= m[i][i];
            }
            for (int i = kTaps - 1; i >= 0; --i)
            {
                for (int k = i + 1; k < kTaps; ++k)
                    x[i] -= m[k][i] * x[k];
                x[i] /= m[i][i];
            }
        };
        double even[kTaps], evenSum = 0.0;
        std::fill(even, even + kTaps, 1.0);
        solve(even);
        for (const double x : even)
            evenSum += x;
        double loudest = 1.0;
        double w[kPhases + 1][kTaps];
        for (int p = 0; p <= kPhases; ++p)
        {
            double sum = 0.0;
            for (int j = 0; j < kTaps; ++j)
                w[p][j] = 2.0 * pass * sinc(2.0 * pass * (j - 7 - static_cast<double>(p) / kPhases));
            solve(w[p]);
            for (const double x : w[p])
                sum += x;
            for (int j = 0; j < kTaps; ++j)
                w[p][j] += even[j] * (1.0 - sum) / evenSum;
            if (p % 8 == 0)
                for (int k = 1; k < 64; ++k)
                {
                    double re = 0.0, im = 0.0;
                    for (int j = 0; j < kTaps; ++j)
                    {
                        re += w[p][j] * wave[k * j % 128 + 32];
                        im += w[p][j] * wave[k * j % 128];
                    }
                    loudest = std::max(loudest, std::sqrt(re * re + im * im));
                }
        }
        // A repeat must not come back louder, at any pitch: the loudest is 0.006 dB up, while the time moves. All places get
        // the same, or the level would flutter with them.
        for (int p = 0; p <= kPhases; ++p)
            for (int j = 0; j < kTaps; ++j)
                rows[s][p][kTaps - 1 - j] = static_cast<float>(w[p][j] / (loudest * 1.0001));
    }

    for (int p = 0; p <= kPhases; ++p)
    {
        const double f = static_cast<double>(p) / kPhases;
        // Below that there are not enough newer frames: a first-order all-pass filter, written out as weights.
        const double s = std::min(std::max((f - 0.35) / 0.3, 0.0), 1.0), blend = s * s * (3.0 - 2.0 * s);
        const double about[2] = {1.0 + f, std::max(f, 0.3)};
        double weights[kTaps + 1] = {}, sum = 0.0;
        for (int which = 0; which < 2; ++which)
        {
            const double a = (1.0 - about[which]) / (1.0 + about[which]);
            double h = a;
            for (int n = 0; n + which < kTaps; ++n)
            {
                weights[n + which] += (which ? blend : 1.0 - blend) * h;
                h = n == 0 ? 1.0 - a * a : -a * h;
            }
        }
        for (int j = 0; j < kTaps; ++j)
            sum += weights[j];
        for (int j = 0; j < kTaps; ++j)
            rows[kNear][p][kTaps - 1 - j] = static_cast<float>(weights[j] / sum);

        // Between 1 and 2 frames: a straight line.
        rows[kNearest][p][kTaps - 2] = static_cast<float>(1.0 - f);
        rows[kNearest][p][kTaps - 3] = static_cast<float>(f);
    }
    // Keep the rounded difference beside each row. Every read now
    // loads a contiguous row of weights and slopes.
    for (auto& bank : rows)
        for (int p = 0; p < kPhases; ++p)
            for (int j = 0; j < kTaps; ++j)
                bank[p][kTaps + j] = bank[p + 1][j] - bank[p][j];
}

// ---- Above full scale ----------------------------------------------------------------------------------------------

// What the feedback loses at a level of x: nothing up to 1, then more and more, so that twice full scale is the end.
SPIRALS_INLINE F4 lost(F4 x)
{
    const F4 over = x - higher(all(-1.0f), lower(all(1.0f), x)), w = higher(all(-2.0f), lower(all(2.0f), over));
    return less(w, w * size(w), all(0.25f)) - over;
}

inline void repeat(float* ring, int size, int write, int frames) // the first frames of a ring, behind its end once more
{
    if (write < kGuard)
        std::memcpy(ring + 2 * (size + write), ring + 2 * write, sizeof(float) * 2 * static_cast<size_t>(frames));
}
} // namespace

// ---- Memory -----------------------------------------------------------------------------------------------------

bool Engine::init(double sampleRate)
{
    rate_ = sampleRate;
    tempoSeen_ = 0.0; // beats per frame alone no longer identify the displayed tempo
    size_ = (static_cast<int>(kLongest * sampleRate) + 64 + kTick - 1) / kTick * kTick; // so that no tick goes over the end
    smearSize_ = nextPower(static_cast<int>(kLongestStage * 0.001 * sampleRate) + 64);
    smearMask_ = smearSize_ - 1;
    // Rings of a power of two would share their places in the cache: a little more between them keeps them apart.
    const int each = 2 * (size_ + kGuard) + 48, eachSmear = smearSize_ + kGuard + 24;
    static_assert(kTick * 2 * sizeof(float) % kCacheLine == 0, "every ring begins where a cache line does");
    total_ = static_cast<size_t>(each + 2 * kStages * eachSmear) + kCacheLine / sizeof(float);
    memory_.reset(new (std::nothrow) float[total_]());
    if (! memory_)
        return false;
    line_ = memory_.get() + (kCacheLine - reinterpret_cast<uintptr_t>(memory_.get()) % kCacheLine) % kCacheLine / sizeof(float);
    for (int k = 0; k < kStages; ++k)
        for (int i = 0; i < 2; ++i)
            smear_[k][i] = line_ + each + (2 * k + i) * eachSmear;

    const auto each16 = [&](double seconds) { return static_cast<float>(1.0 - std::exp(-kTick / (seconds * sampleRate))); };
    follow_ = each16(0.010);
    followFast_ = each16(0.0012);
    followLock_ = each16(0.020);
    followTime_ = each16(0.080);
    followLength_ = each16(0.060);
    delaySeen_ = -1.0f; // the free delay is cached in frames at this rate
    shiftScale_ = static_cast<float>(kTurn / rate_);
    shiftLimit_ = static_cast<float>(0.4999 * rate_);
    filterScale_ = static_cast<float>(3.14159265358979 / rate_);
    filterFloor_ = static_cast<float>(14.0 / 44100.0 * rate_);
    filterKnee_ = static_cast<float>(0.3175 * rate_);
    filterTop_ = static_cast<float>(0.465 * rate_);
    directStep_ = static_cast<float>(6.28318530718 * 4.0 / sampleRate);
    const double edge = 1.3 * std::pow(sampleRate / 44100.0, 1.5); // a little above what it is from 8 to 192 kHz
    lowEdge_ = static_cast<float>(edge / (1.0 + edge));
    kernels_ = kernels().rows;
    // Both rings are zero-initialized. Only reused rings need old frames cleared.
    firstLine_ = firstSmear_ = true;
    reset();
    return true;
}

void Engine::reset()
{
    resting_ = true;
    quiet_ = 0;
    note_ = static_cast<float>(kFirstNote);
    view_.note.store(note_, std::memory_order_relaxed);
    wasPlaying_ = false;
    view_.level.store(0.0f, std::memory_order_relaxed);
}

// From silence. The rings are not cleared: what is older than this moment is cleared shortly before it would be read.
void Engine::begin()
{
    resting_ = false;
    fresh_ = true;
    at_ = 0;
    quiet_ = 0;
    write_ = 0;
    filled_ = firstLine_ ? size_ : 0;
    firstLine_ = false;
    // Even a full step x + (aim - x) can retain a rounding bit of the previous patch.
    // Start the control ramps from the same values as a newly constructed engine.
    knob_ = highKnob_ = 0.0f;
    lowKnob_ = 1.0f;
    std::memset(depth_, 0, sizeof depth_);
    smearGain_.jump(0.0f);
    smearing_ = false;
    std::memset(&shifter_, 0, sizeof shifter_);
    std::memset(&cleaner_, 0, sizeof cleaner_);
    std::memset(high_, 0, sizeof high_);
    std::memset(low_, 0, sizeof low_);
    std::memset(direct_, 0, sizeof direct_);
    std::memset(back_, 0, sizeof back_);
    cleaning_ = false;
    stepKnown_[0] = stepKnown_[1] = false;
    std::memset(grown_, 0, sizeof grown_);
    std::memset(closed_, 0, sizeof closed_);
    std::memset(shut_, 0, sizeof shut_);
    edgesMoving_ = false;
    ticks_ = 0;
    watching_ = false;
    limit_ = 1.0f;
    loudest_ = 0.0f;
    std::memset(turn_, 0, sizeof turn_);
    std::memset(phaseTurn_, 0, sizeof phaseTurn_);
    lfoTurns_ = lfoOffset_ = 0.0;
    wasPlaying_ = false;
}

uint32_t Engine::tail() const
{
    const Controls& c = controls;
    if (c.feedback > 0.9999f)
        return UINT32_MAX;
    const auto framesFor = [&](double repeats) {
        return (std::min(repeats, 100000.0) + 1.0) * (kLongest + 0.2) * rate_;
    };
    const auto length = [](double frames) {
        return frames < 2.0e9 ? static_cast<uint32_t>(frames) : UINT32_MAX;
    };
    if (c.feedback < 1e-6f)
        return length(framesFor(1.0));
    // Only the integer frame count is observable. Near an integer or
    // the infinite-tail threshold, retain the full library calculation.
    const double frames = framesFor(1.0 + std::log(1e-6) / feedbackLog(c.feedback));
    const double error = frames * 1e-12;
    const uint32_t low = length(frames - error);
    if (low == length(frames + error))
        return low;
    return length(framesFor(1.0 + std::log(1e-6) / std::log(static_cast<double>(c.feedback))));
}

// ---- Every 16 frames ----------------------------------------------------------------------------------------------

void Engine::Glide::to(float x)
{
    now = end;
    end = x;
    step = (x - now) * (1.0f / kTick);
}

// For the frame loops: four values at the start of the tick, or where they stay, and what each frame adds to them.
void Engine::ramp(float (&r)[8], bool moving, const Glide& g)
{
    store4(r, all(moving ? g.now : g.end));
    store4(r + 4, all(g.step));
}

float Engine::random(int32_t step)
{
    auto x = static_cast<uint32_t>(step) * 0x9e3779b9u + 0x7f4a7c15u;
    x = (x ^ (x >> 15)) * 0x85ebca6bu;
    x = (x ^ (x >> 13)) * 0xc2b2ae35u;
    x ^= x >> 16;
    return static_cast<float>(static_cast<int32_t>(x)) * (1.0f / 2147483648.0f);
}

namespace
{
bool alike(const Controls& a, const Controls& b)
{
    static_assert(sizeof(Controls) % 4 == 0, "whole words");
    uint32_t other = 0;
    for (size_t i = 0; i < sizeof(Controls); i += 4)
    {
        uint32_t x, y;
        std::memcpy(&x, reinterpret_cast<const char*>(&a) + i, 4);
        std::memcpy(&y, reinterpret_cast<const char*>(&b) + i, 4);
        other |= x ^ y;
    }
    return other == 0;
}
} // namespace

// Returns false when it all has faded away.
bool Engine::tick(const Song& song, bool first)
{
    const bool now = fresh_;
    if (! now)
    {
        if (! (loudest_ < 1.0e6f)) // the host sent something that is no sound
        {
            std::memset(memory_.get(), 0, sizeof(float) * total_);
            resting_ = true;
            return false;
        }
        filled_ = std::min(filled_ + kTick, size_);
        smearFilled_ = std::min(smearFilled_ + kTick, smearSize_);
        quiet_ = loudest_ > kQuiet ? 0 : quiet_ + kTick;
        if (watching_)
            watchDelay();
        loudest_ = 0.0f;
        if (quiet_ > smearSize_ + 4096)
        {
            const double reach = std::max({place_[0][0], place_[0][1], place_[0][2], place_[1][0], place_[1][1], place_[1][2]});
            if (quiet_ > static_cast<int>(reach) + smearSize_ + 4096)
            {
                resting_ = true;
                return false;
            }
        }
    }

    // Host events split process() calls. Only the first tick of this slice
    // can see a new control value or tempo, unless the engine just woke.
    if (now || (first && (song.perFrame != perFrame_ || ! alike(controls, seen_))))
    {
        if (now || controls.target != seen_.target || controls.amount != seen_.amount)
            depthStands_ = false;
        std::memcpy(&seen_, &controls, sizeof seen_);
        perFrame_ = song.perFrame;
        levelsStand_ = shiftStands_ = filtersStand_ = smearStands_ = delayStands_ = false;
    }
    moveLfo(song, now);
    if (! levelsStand_)
        moveLevels(now);
    if (! shiftStands_)
        moveShift(song, now);
    if (edgesMoving_)
        moveEdges();
    if (! filtersStand_ || depth_[kToLowPass] != 0.0f)
        moveFilters(now);
    if (! smearStands_)
        moveSmear(now);
    if (! delayStands_ || depth_[kToDelay] != 0.0f)
        moveDelay(song, now);
    if (filled_ < clearUntil_ || (smearing_ && smearFilled_ < smearSize_))
        clearAhead();
    fresh_ = false;
    if (! passing_)
        oscillate();
    if ((++ticks_ & 3) == 0 && (risky_ || closed_[0] || closed_[1]))
        watchEdges();

    view_.lfo.store(lfoSmooth_, std::memory_order_relaxed);
    view_.turn.store(turn_[0], std::memory_order_relaxed);
    return true;
}

void Engine::moveLfo(const Song& song, bool now)
{
    const Controls& c = controls;
    const double ahead = kTick * song.perFrame;
    bool stands = false;
    if (c.lfoSync)
    {
        const int step = stepOf(c.rate, kRateSteps);
        const double period = kRateBeats[step], forward = ahead / period;
        if (song.playing)
        {
            // In step with the song. A new rate starts where the old one was, and finds its place without a jump.
            const double aim = (song.beat + ahead) / period;
            if (! wasPlaying_ || absolute(song.beat - lfoBeat_) > 0.01)
                lfoOffset_ = 0.0;
            else if (step != lfoStep_)
            {
                lfoOffset_ = lfoTurns_ + forward - aim;
                lfoOffset_ -= nearest(lfoOffset_);
            }
            const double most = std::max(0.5 * forward, 0.5 * kTick / rate_);
            lfoOffset_ -= clampTo(lfoOffset_, -most, most);
            lfoTurns_ = aim + lfoOffset_;
        }
        else
            lfoTurns_ += forward;
        lfoStep_ = step;
    }
    else
    {
        if (c.rate != rateSeen_)
        {
            rateSeen_ = c.rate;
            rateHertz_ = audioRate(c.rate);
        }
        stands = rateHertz_ <= 0.0f && c.shape != kRandom;
        lfoTurns_ += kTick * static_cast<double>(rateHertz_) / rate_;
        if (lfoTurns_ > 1.0e9)
            lfoTurns_ -= 1.0e9;
        lfoStep_ = -1;
    }
    lfoBeat_ = song.beat + ahead;
    wasPlaying_ = song.playing;

    // The wave keeps running. Only the depth ramps stop, including the one on the previous target.
    if (! depthStands_)
    {
        depthStands_ = true;
        for (int i = 0; i < kTargets; ++i)
        {
            const float aim = i == c.target ? c.amount : 0.0f;
            follow(depth_[i], aim, now ? 1.0f : follow_);
            depthStands_ = depthStands_ && depth_[i] == aim;
        }
    }

    // lfoRaw_ is the shape. lfoSum_ is what DELAY follows: the shape added up, so that the speed of the reading place, and
    // with it the pitch, has the shape.
    if (stands)
        lfoRaw_ = lfoSum_ = 1.0f;
    else
        wave();
    lfoSmooth_ = now ? lfoRaw_ : lfoSmooth_ + (lfoRaw_ - lfoSmooth_) * followFast_;
}

void Engine::wave()
{
    const Controls& c = controls;
    const int32_t turn = floorOf(lfoTurns_);
    const auto p = static_cast<float>(lfoTurns_ - turn);
    switch (c.shape)
    {
    case kSaw:
        lfoRaw_ = 1.0f - 2.0f * p;
        lfoSum_ = 8.0f * p * (1.0f - p) - 1.0f;
        break;
    case kSquare:
        lfoRaw_ = p < 0.5f ? 1.0f : -1.0f;
        lfoSum_ = p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;
        break;
    case kRandom:
    {
        const float a = random(turn), b = random(turn + 1);
        lfoRaw_ = c.lfoSync ? a : a + (b - a) * p * p * (3.0f - 2.0f * p);
        lfoSum_ = c.lfoSync ? a + (b - a) * p : lfoRaw_;
        break;
    }
    default:
        float cosine;
        sinCos(p, lfoRaw_, cosine);
        if (depth_[kToDelay] != 0.0f)
            lfoSum_ = -cosine;
        break;
    }
}

void Engine::updateMix()
{
    const float mix = controls.mix;
    if (mix != mixSeen_)
    {
        mixSeen_ = mix;
        if (mix <= 0.0f || mix >= 1.0f)
        {
            dryAim_ = mix <= 0.0f ? 1.0f : 0.0f;
            wetAim_ = 1.0f - dryAim_;
        }
        else
            sinCos(0.25f * mix, wetAim_, dryAim_);
    }
}

void Engine::moveLevels(bool now)
{
    const Controls& c = controls;
    updateMix();
    // Track the four continuous levels together. The two switches
    // keep their own ramps so they can finish independently.
    const float feedback = c.feedback * limit_;
    const float targets[4] = {feedback, dryAim_, wetAim_, c.sideband};
    const F4 aim = load4(targets), from = now ? aim : load4(levelEnd_);
    const F4 difference = aim - from;
#if SPIRALS_NEON
    const F4 end{vbslq_f32(vcltq_f32(vabsq_f32(difference.v), vdupq_n_f32(1e-5f)), aim.v, plus(from, difference, all(follow_)).v)};
#else
    F4 end = from;
    for (int i = 0; i < 4; ++i)
        follow(end.v[i], targets[i], follow_);
#endif
    const F4 steps = (end - from) * all(1.0f / kTick);
    float before[4], step[4];
    store4(before, from);
    store4(step, steps);
    store4(levelEnd_, end);
    const auto move = [&](Glide& g, float target) {
        if (now)
            return g.jump(target);
        float x = g.end;
        follow(x, target, follow_);
        g.to(x);
    };
    // A settled switch has the same ramp for both moving and
    // stationary levels. Only a switch change needs to rebuild it.
    const float cross = c.cross ? 1.0f : 0.0f, clean = c.antiReflect ? 1.0f : 0.0f;
    if (now || ! cross_.stands(cross) || ! clean_.stands(clean))
    {
        move(cross_, cross);
        move(clean_, clean);
        const bool cleaning = clean_.now != 0.0f || clean_.end != 0.0f;
        if (cleaning && ! cleaning_)
            std::memset(&cleaner_, 0, sizeof cleaner_);
        cleaning_ = cleaning;
        crossing_ = cross_.now != 0.0f || cross_.end != 0.0f;
        ramp(cleanRamp_, true, clean_);
        ramp(crossRamp_, true, cross_);
    }
    looping_ = before[0] != 0.0f || levelEnd_[0] != 0.0f;
    feedbackMost_ = higher(absolute(before[0]), absolute(levelEnd_[0]));
    risky_ = 2.0f * feedbackMost_ * feedbackMost_ > 1.0f && ! (clean_.now == 1.0f && clean_.end == 1.0f);
    if (! looping_)
        std::memset(back_, 0, sizeof back_);

    const auto set = [&](float* r, int lane, bool moving) {
        store4(r, all(moving ? before[lane] : levelEnd_[lane]));
        store4(r + 4, all(step[lane]));
    };
    turnMoves_ = step[3] != 0.0f || clean_.step != 0.0f;
    upper_ = ! turnMoves_ && levelEnd_[3] == 1.0f;
    set(sideRamp_, 3, turnMoves_);
    levelsMove_ = step[0] != 0.0f || step[1] != 0.0f || step[2] != 0.0f || cross_.step != 0.0f;
    set(feedbackRamp_, 0, levelsMove_);
    set(dryRamp_, 1, levelsMove_);
    set(wetRamp_, 2, levelsMove_);
    levelsStand_ = ! levelsMove_ && ! turnMoves_ && highest(size(difference)) == 0.0f &&
                   cross_.stands(c.cross ? 1.0f : 0.0f) && clean_.stands(c.antiReflect ? 1.0f : 0.0f);
}

void Engine::moveShift(const Song& song, bool now)
{
    const Controls& c = controls;
    follow(knob_, c.shift, now ? 1.0f : follow_);
    const float semitones = note_ + static_cast<float>(nearest(c.shift * kNoteReach));
    pitch_ = now ? semitones : pitch_ + (semitones - pitch_) * followFast_;
    // At zero free rate the LFO adds a constant offset. Once depth and phase have settled, only the
    // oscillators still need to run. A control change or a new note wakes the calculation again.
    const bool modulated = depth_[kToShift] != 0.0f || depth_[kToPhase] != 0.0f;
    bool stands = c.range != kBeat && knob_ == c.shift && pitch_ == semitones;
    if (modulated)
        stands = stands && depthStands_ && ! c.lfoSync && rateHertz_ == 0.0f && c.shape != kRandom && lfoSmooth_ == 1.0f;
    else if (! depthStands_ && (c.target == kToShift || c.target == kToPhase))
        stands = false;
    const float phase = wrapped(c.phase - phaseKnob_);
    phaseKnob_ = now || absolute(phase) < 1e-5f ? c.phase : phaseKnob_ + phase * follow_;
    stands = stands && phaseKnob_ == c.phase;

    const uint32_t previous = advance_[0] | advance_[1];
    const float depth = depth_[kToShift];
    const auto toTurn = shiftScale_;
    // The beat correction depends on the accumulated turn as well as the
    // controls. After stereo modulation stops, the phases can still differ.
    const bool together = (! c.stereo || ! modulated) && turn_[0] == turn_[1] && phaseNow_[0] == phaseNow_[1] &&
                          phaseTurn_[0] == phaseTurn_[1] && shift_[0] == shift_[1];
    for (int i = 0; i < (together ? 1 : 2); ++i)
    {
        const float sign = i == 1 && c.stereo ? -1.0f : 1.0f;
        const float moved = depth * lfoSmooth_ * sign;
        float hertz = 0.0f;
        int32_t pull = 0;
        const auto steadily = [&](float f) { return static_cast<int32_t>(f * toTurn); };
        if (c.range == kNote)
            hertz = 440.0f * exp2Of((pitch_ + static_cast<float>(kNoteReach) * moved - 69.0f) * (1.0f / 12.0f));
        else if (c.range == kBeat)
        {
            // Cycles in a beat: 1/32 at the first step, twice that at each one after it.
            const bool steady = depth == 0.0f;
            const float at = steady ? static_cast<float>(nearest(c.shift * kCycles)) : clampTo(c.shift + moved, -1.0f, 1.0f) * kCycles;
            const float steps = absolute(at);
            const float cycles = (steps < 1.0f ? steps : exp2Of(steps - 1.0f)) * (at < 0.0f ? -1.0f / 32.0f : 1.0f / 32.0f);
            hertz = cycles * static_cast<float>(song.perFrame * rate_);
            if (steady && song.playing && steps > 0.0f)
            {
                const uint32_t aim = turnOf((song.beat + kTick * song.perFrame) * static_cast<double>(cycles));
                const uint32_t there = turn_[i] - phaseTurn_[i] + static_cast<uint32_t>(steadily(hertz)) * kTick;
                const auto off = static_cast<int32_t>(aim - there);
                if (now)
                    turn_[i] = phaseTurn_[i] + turnOf(song.beat * static_cast<double>(cycles));
                else
                    pull = static_cast<int32_t>(static_cast<float>(off) * followLock_ * (1.0f / kTick));
            }
        }
        else
        {
            const float k = clampTo(knob_ + moved, -1.0f, 1.0f);
            hertz = (exp2Of(absolute(k) * 6.6438562f) - 1.0f) * (c.range == kWide ? 20000.0f / 99.0f : 200.0f / 99.0f);
            hertz = k < 0.0f ? -hertz : hertz;
        }

        const auto most = shiftLimit_;
        hertz = clampTo(hertz, -most, most);

        // PHASE goes the short way round, so a full turn of a saw has no seam.
        const float aim = phaseKnob_ + 0.5f * depth_[kToPhase] * lfoRaw_ * sign, before = phaseNow_[i];
        phaseNow_[i] = now ? wrapped(aim) : wrapped(phaseNow_[i] + wrapped(aim - phaseNow_[i]) * followFast_);
        if (aim == 0.0f && absolute(phaseNow_[i]) < 1e-12f)
            phaseNow_[i] = 0.0f; // or it would never quite arrive, and the sound would not go past the shifter
        const uint32_t to = turnOf(phaseNow_[i]);
        if (now)
        {
            turn_[i] += to - phaseTurn_[i];
            phaseTurn_[i] = to;
        }
        const int32_t turned = static_cast<int32_t>(to - phaseTurn_[i]) >> 4;
        phaseTurn_[i] += static_cast<uint32_t>(turned) * kTick;
        // The shift goes to its new place in a straight line: in steps, a fast LFO would be heard as a buzz.
        const int32_t to16 = steadily(hertz), from16 = now ? to16 : shift_[i];
        bend_[i] = static_cast<uint32_t>((to16 >> 4) - (from16 >> 4));
        shift_[i] = to16;
        advance_[i] = static_cast<uint32_t>(from16) + static_cast<uint32_t>(static_cast<int32_t>(bend_[i]) >> 1) + static_cast<uint32_t>(pull) + static_cast<uint32_t>(turned);
        // A sub-16 increment can still be in advance_ when the rounded bend has reached zero.
        stands = stands && phaseNow_[i] == before && turned == 0 && from16 == to16;
        if (i == 0)
            view_.hertz.store(hertz, std::memory_order_relaxed);
    }

    if (together)
    {
        turn_[1] = turn_[0];
        phaseNow_[1] = phaseNow_[0];
        phaseTurn_[1] = phaseTurn_[0];
        shift_[1] = shift_[0];
        advance_[1] = advance_[0];
        bend_[1] = bend_[0];
    }

    // Nothing to shift and nothing to turn: then the sound goes past the shifter. Its phase network holds the lows back, a
    // little more in each repeat, and a drum would lose its edge for nothing.
    const bool idle = depth_[kToShift] == 0.0f && depth_[kToPhase] == 0.0f && phaseNow_[0] == 0.0f && phaseNow_[1] == 0.0f && phaseKnob_ == 0.0f &&
                      (advance_[0] | advance_[1] | bend_[0] | bend_[1]) == 0;
    // The network starts from silence, so it runs for a while before it is heard.
    constexpr int kWarm = 6;
    warm_ = idle ? 0 : now ? kWarm : std::min(warm_ + 1, kWarm);
    if (! now && warm_ == kWarm && ! joining_ && ! passing_ && straight_.end == 0.0f)
    {
        // The shifter is fully in the path. No straight signal to ramp.
        shiftStands_ = stands;
        return;
    }
    const float aim = idle || warm_ < kWarm ? 1.0f : 0.0f;
    float past = straight_.end;
    // Ease out of a final sub-step. Its bend rounded to zero before the shifter could fade out.
    const bool lastStep = stands && idle && previous > 0 && previous < kTick;
    follow(past, aim, now ? 1.0f : lastStep ? 0.5f * follow_ : follow_);
    now ? straight_.jump(past) : straight_.to(past);
    const bool passed = passing_ && ! now;
    passing_ = warm_ == 0 && straight_.now == 1.0f && straight_.end == 1.0f;
    joining_ = ! passing_ && (straight_.now != 0.0f || straight_.end != 0.0f);
    ramp(straightRamp_, true, straight_);
    if (passing_)
        turn_[0] = turn_[1] = 0;
    else if (passed)
    {
        std::memset(&shifter_, 0, sizeof shifter_);
        std::memset(&cleaner_, 0, sizeof cleaner_);
    }
    shiftStands_ = stands && straight_.stands(idle ? 1.0f : 0.0f);
}

Engine::Svf Engine::svf(float g)
{
    constexpr float kSoft = 1.41421356f; // no resonance
    const float d = g * (g + kSoft), a = 1.0f / (1.0f + d), b = 2.0f * g * a;
    return {(1.0f - d) * a, b, g * b};
}

void Engine::moveEdges()
{
    // Where watchEdges asks for it, the lows below 14 Hz at 44.1 kHz go, and the way past the low-pass is never all the way
    // open. That takes 100 ticks, or it would click.
    const float shut[2] = {closed_[0] ? 1.0f : 0.0f, closed_[1] ? 1.0f : 0.0f};
    if (shut_[0] != shut[0])
    {
        shut_[0] = clampTo(shut[0], shut_[0] - 0.01f, shut_[0] + 0.01f);
        highSeen_ = -1.0f;
        filtersStand_ = false;
    }
    if (shut_[1] != shut[1])
    {
        shut_[1] = clampTo(shut[1], shut_[1] - 0.01f, shut_[1] + 0.01f);
        // Advance the guard even where the path around the low-pass was already silent. In that
        // case the coefficients and mix still stand until the knob or the LFO moves.
        for (int i = 0; i < 2; ++i)
            if (open_[i] != 0.0f)
            {
                lowSeen_[i] = -1.0f;
                filtersStand_ = false;
            }
    }
    edgesMoving_ = shut_[0] != shut[0] || shut_[1] != shut[1];
}

void Engine::moveFilters(bool now)
{
    const Controls& c = controls;
    const float amount = now ? 1.0f : follow_;
    const auto turn = filterScale_;

    follow(highKnob_, c.highPass, amount);
    if (now || highKnob_ != highSeen_)
    {
        highSeen_ = highKnob_;
        const float octaves = highKnob_ * kHighPassOctaves;
        const float hertz = octaves < kHighPassFoot ? 5.0f * exp2Of(octaves * ((kHighPassFoot + 2.0f) / kHighPassFoot)) : 20.0f * exp2Of(octaves);
        const float least = shut_[0] * filterFloor_;
        highCoef_ = svf(tangent(higher(hertz, least) * turn));
    }

    follow(lowKnob_, c.lowPass, amount);
    // Equal targets only share ramps once their starting values match.
    // Invalidate both together when an edge guard changes.
    const bool shared = (! c.stereo || depth_[kToLowPass] == 0.0f) && (now || (lowSeen_[0] >= 0.0f && lowSeen_[0] == lowSeen_[1]));
    for (int i = 0; i < (shared ? 1 : 2); ++i)
    {
        const float moved = 5.0f * depth_[kToLowPass] * lfoSmooth_ * (i == 1 && c.stereo ? -1.0f : 1.0f);
        const float octave = clampTo(lowKnob_ * kLowPassOctaves + moved, 0.0f, kLowPassOctaves);
        if (! now && octave == lowSeen_[i])
            continue;
        lowSeen_[i] = octave;
        // Near the end of the range the filter keeps its shape below 20 kHz instead of folding over, and at the end it lets
        // everything through.
        const float hertz = 100.0f * exp2Of(octave);
        const auto knee = filterKnee_, top = filterTop_;
        float place = hertz;
        if (hertz > knee)
            place = std::min(knee + (top - knee) * (hertz - knee) / std::max(40000.0f - knee, 1.0f), top);
        lowCoef_[i] = svf(tangent(place * turn) * hertz / place);
        const float most = 1.0f - 0.4f * shut_[1];
        open_[i] = clampTo((octave - (kLowPassOctaves - 0.5f)) * 2.0f, 0.0f, most);
    }

    if (shared)
    {
        lowSeen_[1] = lowSeen_[0];
        lowCoef_[1] = lowCoef_[0];
        open_[1] = open_[0];
    }

    // Build the ramps in playback order: a stereo high-pass and the
    // previous frame's stereo low-pass advance in the same vector.
    F4 largest = all(0.0f);
    const auto line = [&](float* r, F4& end, F4 to) {
        const F4 from = now ? to : end, step = (to - from) * all(1.0f / kTick);
        largest = higher(largest, size(step));
        store4(r, from);
        store4(r + 4, step);
        end = to;
    };
    const auto coefficients = [&](int i, float Svf::*value) {
        line(filterRamp_[i], filterEnd_[i], join(both(highCoef_.*value), pair(&(lowCoef_[0].*value), &(lowCoef_[1].*value))));
    };
    coefficients(0, &Svf::keep);
    coefficients(1, &Svf::in);
    coefficients(2, &Svf::through);
    const F2 open = load2(open_);
    line(openRamp_, filterEnd_[3], join(open, open));
    filtersMove_ = highest(largest) != 0.0f;
    filtersStand_ = ! filtersMove_ && highKnob_ == c.highPass && lowKnob_ == c.lowPass && depth_[kToLowPass] == 0.0f;
    lowOpen_ = openRamp_[0] == 1.0f && open_[0] == 1.0f && openRamp_[1] == 1.0f && open_[1] == 1.0f;
    if (lowOpen_)
        std::memset(low_, 0, sizeof low_);
}

void Engine::moveSmear(bool now)
{
    const Controls& c = controls;
    if (c.smear != smearSeen_ || now)
    {
        smearSeen_ = c.smear;
        const float size = c.smear * (0.25f + 0.75f * c.smear) * static_cast<float>(rate_) * 0.001f;
        float sum = 0.0f;
#if SPIRALS_NEON
        // The lengths are positive and round to whole frames. Even at the
        // highest sample rate their sum is an exact integer in a float.
        float32x4_t total = vdupq_n_f32(0.0f);
        for (int k = 0; k < kStages; k += 2)
        {
            float32x4_t lengths;
            std::memcpy(&lengths, kLengths + k, sizeof lengths);
            const float32x4_t samples = vaddq_f32(vdupq_n_f32(0.5f), vmulq_n_f32(lengths, size));
            const float32x4_t aim = vcvtq_f32_s32(vmaxq_s32(vdupq_n_s32(1), vcvtq_s32_f32(samples)));
            std::memcpy(lengthAim_ + k, &aim, sizeof aim);
            total = vaddq_f32(total, aim);
        }
        const float32x2_t pair = vadd_f32(vget_low_f32(total), vget_high_f32(total));
        sum = vget_lane_f32(vpadd_f32(pair, pair), 0);
#else
        for (int k = 0; k < kStages; ++k)
            for (int i = 0; i < 2; ++i)
            {
                lengthAim_[k][i] = static_cast<float>(std::max(1, nearest(kLengths[k][i] * size)));
                sum += lengthAim_[k][i];
            }
#endif
        smearDelay_ = c.smear > 0.0f ? 0.5f * sum : 0.0f;
    }
    const bool wanted = c.smear > 0.0f;
    const bool starts = wanted && ! smearing_;
    bool arrived = true;
    if (starts)
    {
        smearWrite_ = 0;
        smearFilled_ = firstSmear_ ? smearSize_ : 0;
        firstSmear_ = false;
        std::memcpy(lengthEnd_, lengthAim_, sizeof lengthEnd_);
        smearMix_.jump(0.0f);
    }
    if (now || ! wanted || ! smearMix_.stands(1.0f))
    {
        float mix = smearMix_.end;
        follow(mix, wanted ? 1.0f : 0.0f, now ? 1.0f : follow_);
        now ? smearMix_.jump(mix) : smearMix_.to(mix);
        ramp(smearMixRamp_, true, smearMix_);
    }
    if (wanted)
    {
        const float rest = 1.0f - c.smear, r2 = rest * rest, aim = 0.64f * (1.0f - r2 * r2 * rest);
        float x = smearGain_.end;
        follow(x, aim, now || starts ? 1.0f : follow_);
        now || starts ? smearGain_.jump(x) : smearGain_.to(x);
        arrived = x == aim;
    }
    else
        smearGain_.to(smearGain_.end);
    smearing_ = wanted || smearMix_.now > 0.0f || smearMix_.end > 0.0f;
    smearMoves_ = smearGain_.step != 0.0f || smearMix_.step != 0.0f;
    ramp(smearGainRamp_, true, smearGain_);
    smearStands_ = arrived && smearGain_.stands() && smearMix_.stands(wanted ? 1.0f : 0.0f);
    if (! smearing_)
        return;
#if SPIRALS_NEON
    uint32x4_t same = vdupq_n_u32(~0u);
    int32x4_t least = vdupq_n_s32(INT32_MAX);
    for (int k = 0; k < kStages; k += 2)
    {
        float32x4_t from, aim;
        std::memcpy(&from, lengthEnd_ + k, sizeof from);
        std::memcpy(&aim, lengthAim_ + k, sizeof aim);
        const float32x4_t d = vsubq_f32(aim, from);
        const float32x4_t delta = vmaxq_f32(vdupq_n_f32(-4.0f), vminq_f32(vdupq_n_f32(4.0f), vmulq_n_f32(d, followLength_)));
        const float32x4_t end = vbslq_f32(vcltq_f32(vabsq_f32(d), vdupq_n_f32(0.01f)), aim, vaddq_f32(from, delta));
        const int32x4_t at = vcvtq_n_s32_f32(from, 16);
        const int32x4_t step = vshrq_n_s32(vsubq_s32(vcvtq_n_s32_f32(end, 16), at), 4);
        std::memcpy(lengthEnd_ + k, &end, sizeof end);
        std::memcpy(backAt_ + k, &at, sizeof at);
        std::memcpy(backStep_ + k, &step, sizeof step);
        same = vandq_u32(same, vceqq_f32(from, aim));
        least = vminq_s32(least, vminq_s32(at, vaddq_s32(at, vshlq_n_s32(step, 4))));
    }
    const uint32x2_t match = vand_u32(vget_low_u32(same), vget_high_u32(same));
    const bool fixed = vget_lane_u32(vpmin_u32(match, match), 0) != 0;
    smearStands_ = smearStands_ && fixed;
    const int32x2_t near = vmin_s32(vget_low_s32(least), vget_high_s32(least));
    const int shortest = vget_lane_s32(vpmin_s32(near, near), 0);
    longTaps_ = shortest >= (kTick << 16);
    if (shortest >= (5 << 16))
    {
        std::memset(smearShort_, 0, sizeof smearShort_);
        smearSteady_ = fixed;
        return;
    }
#else
    for (int k = 0; k < kStages; ++k)
        for (int i = 0; i < 2; ++i)
        {
            const float from = lengthEnd_[k][i], d = lengthAim_[k][i] - from;
            constexpr float kMost = 0.25f * kTick;
            lengthEnd_[k][i] = absolute(d) < 0.01f ? lengthAim_[k][i] : from + clampTo(d * followLength_, -kMost, kMost);
            backAt_[k][i] = static_cast<int32_t>(from * 65536.0f);
            backStep_[k][i] = (static_cast<int32_t>(lengthEnd_[k][i] * 65536.0f) - backAt_[k][i]) >> 4;
            smearStands_ = smearStands_ && from == lengthAim_[k][i];
        }
#endif
    // Four frames at a time need a stretch of four, or of five where the place is between two frames.
    smearSteady_ = true;
    for (int k = 0; k < kStages; ++k)
    {
        smearShort_[k] = false;
        for (int i = 0; i < 2; ++i)
        {
            const bool steady = backStep_[k][i] == 0 && (backAt_[k][i] & 0xffff) == 0;
            const int32_t least = std::min(backAt_[k][i], backAt_[k][i] + kTick * backStep_[k][i]);
            smearShort_[k] = smearShort_[k] || least < (steady ? 4 << 16 : 5 << 16);
            smearSteady_ = smearSteady_ && steady && ! smearShort_[k];
        }
    }
}

// Count the thresholds crossed, including the original margin. A
// fast pull used to walk all seven thresholds for each channel.
static int speedIndex(float speed)
{
#if SPIRALS_NEON
    static_assert(kSpeeds == 8);
    // The delay can grow by at most 0.9 frames per sample. Speeds are
    // positive, so the bit patterns have the same order. True lanes
    // count as -1, and the eighth threshold never contributes.
    static constexpr float thresholds[] = {kSpeed[0] + 0.02f, kSpeed[1] + 0.02f, kSpeed[2] + 0.02f, kSpeed[3] + 0.02f,
                                           kSpeed[4] + 0.02f, kSpeed[5] + 0.02f, kSpeed[6] + 0.02f, INFINITY};
    const auto a = vreinterpretq_u32_f32(vld1q_f32(thresholds));
    const auto b = vreinterpretq_u32_f32(vld1q_f32(thresholds + 4));
    const auto v = vreinterpretq_u32_f32(vdupq_n_f32(speed));
    const uint32x4_t counts = vaddq_u32(vcgtq_u32(v, a), vcgtq_u32(v, b));
    const uint32x2_t pair = vadd_u32(vget_low_u32(counts), vget_high_u32(counts));
    return -vget_lane_s32(vreinterpret_s32_u32(vpadd_u32(pair, pair)), 0);
#else
    int i = 0;
    while (i < kSpeeds - 1 && speed > kSpeed[i] + 0.02f)
        ++i;
    return i;
#endif
}

void Engine::moveDelay(const Song& song, bool now)
{
    const Controls& c = controls;
    const double most = size_ - 32;
    const auto frame = [&](double aim) {
        if (aim > 0.008 * rate_)
            aim = nearest(aim); // on a whole frame a repeat loses nothing
        return clampTo(aim, 1.0, most);
    };
    if (c.delaySync)
    {
        double aim = kDelayBeats[stepOf(c.delay, kDelaySteps)] / song.perFrame;
        while (aim > most)
            aim *= 0.5;
        // The smear delays too: the repeats stay on the beat, as long as there is room for it.
        if (smearDelay_ > 0.0f)
            aim = std::max(aim - smearDelay_, 32.0);
        timeAim_ = frame(aim);
    }
    else
    {
        if (c.delay != delaySeen_)
        {
            delaySeen_ = c.delay;
            freeFrames_ = frame(static_cast<double>(audioDelay(c.delay)) * rate_);
        }
        timeAim_ = freeFrames_;
    }

    const double d = timeAim_ - time_;
    if (now || absolute(d) < 0.02)
        time_ = timeAim_;
    else
        time_ += clampTo(d * followTime_, -1.0 * kMostPull * kTick, 1.0 * kMostDrag * kTick);

    const float depth = depth_[kToDelay], reach = 2.0f * depth * absolute(depth);
    bool stands = time_ == timeAim_ && depth == 0.0f;
    for (int i = 0; i < 2; ++i)
    {
        double to = time_;
        if (reach != 0.0f)
            to *= static_cast<double>(exp2Of(reach * lfoSum_ * (i == 1 && c.stereo ? -1.0f : 1.0f)));
        to = clampTo(to, 1.0, most);
        double* const p = place_[i];
        if (now)
            p[0] = p[1] = p[2] = to;
        else
        {
            p[0] = p[1];
            p[1] = p[2];
            p[2] = clampTo(to, p[1] - 2.0 * kTick, p[1] + 0.9 * kTick);
        }
        stands = stands && p[0] == p[1] && p[1] == p[2] && p[2] == to;
        base_[i] = static_cast<int>(p[1]);
        // From the middle between the first two to the middle between the last two, in steps that grow evenly.
        const double bend = (0.5 * (p[0] + p[2]) - p[1]) / (kTick * kTick);
        place24_[i] = static_cast<int32_t>((0.5 * (p[0] + p[1]) - base_[i]) * kPart);
        step24_[i] = static_cast<int32_t>(((p[1] - p[0]) / kTick + bend) * kPart);
        more24_[i] = static_cast<int32_t>(2.0 * bend * kPart);
        const auto speed = static_cast<float>(1.0 - std::min(p[1] - p[0], p[2] - p[1]) / kTick);
        speed_[i] = speedIndex(speed);
    }
    same_ = base_[0] == base_[1] && place24_[0] == place24_[1] && step24_[0] == step24_[1] && more24_[0] == more24_[1];
    still_ = same_ && place24_[0] == 0 && step24_[0] == 0 && more24_[0] == 0;
    // How many frames can be read before the first of them is written.
    const double near = std::min({place_[0][0], place_[0][1], place_[0][2], place_[1][0], place_[1][1], place_[1][2]});
    const double far = std::max({place_[0][0], place_[0][1], place_[0][2], place_[1][0], place_[1][1], place_[1][2]});
    // Past this point even the oldest tap reads audio written since begin(). A longer delay
    // can expose old frames again, so update the bound whenever either reading place moves.
    clearFrom_ = static_cast<int>(near) - 8 - kTick;
    clearUntil_ = static_cast<int>(far) + 16;
    const int back = static_cast<int>(near);
    ahead_ = std::min(std::max(still_ ? back : back >= 8 ? back - 7 : far >= 8.0 ? 1 : back - 1, 1), kTick);
    view_.seconds.store(static_cast<float>((time_ + smearDelay_) / rate_), std::memory_order_relaxed);
    share_ = static_cast<float>(4 * kTick / (near + smearDelay_));
    delayStands_ = stands;
    const bool watch = depth != 0.0f && c.feedback > 0.5f && (c.lfoSync || rateHertz_ > 0.0f);
    if (watch != watching_)
    {
        watching_ = watch;
        inputPeak_ = allowance_ = repeatPeak_ = 0.0f;
        limit_ = 1.0f;
        levelsStand_ = false;
    }
}

// What the next 16 frames may read of the rings from before the sound started becomes silence.
void Engine::clearAhead()
{
    // Until a ring fills, its write position equals the number of frames written. The spare
    // frames beyond the longest delay keep these ranges away from the guard at the start.
    if (filled_ < clearUntil_)
    {
        if (same_)
        {
            const int from = clearUntil_ - filled_, to = std::max(clearFrom_ - filled_, 1);
            std::fill(line_ + 2 * (size_ - from), line_ + 2 * (size_ - to + 1), 0.0f);
        }
        else
        {
            // The two places can be far apart. Only clear what each one needs.
            for (int i = 0; i < 2; ++i)
            {
                const double* const p = place_[i];
                const int far = static_cast<int>(std::max({p[0], p[1], p[2]})) + 16;
                const int near = static_cast<int>(std::min({p[0], p[1], p[2]})) - 8 - kTick;
                for (int back = std::max(near - filled_, 1); back <= far - filled_; ++back)
                    line_[2 * (size_ - back) + i] = 0.0f;
            }
        }
    }
    if (smearing_ && smearFilled_ < smearSize_)
        for (int k = 0; k < kStages; ++k)
            for (int i = 0; i < 2; ++i)
            {
                const int32_t a = backAt_[k][i], b = a + kTick * backStep_[k][i];
                const int far = (std::max(a, b) >> 16) + 2, near = (std::min(a, b) >> 16) - 1 - kTick;
                if (far > smearFilled_)
                {
                    const int from = far - smearFilled_, to = std::max(near - smearFilled_, 1);
                    float* const ring = smear_[k][i];
                    std::fill(ring + smearSize_ - from, ring + smearSize_ - to + 1, 0.0f);
                }
            }
}

// ---- Every frame --------------------------------------------------------------------------------------------------
//
// Each stage works on up to 16 frames before the next one starts, two or four frames at a time where it can. Every value is
// worked out from the start of the tick and never added up from call to call: it is the same wherever a block of the host
// ends. A stage exists twice where that pays: for a whole tick, whose loops have a length the compiler knows (Frames is
// 16), and for any other number of frames (Frames is 0). Both do the same arithmetic in the same order.

namespace
{
// A value for the frames from t on: standing still, or on its way.
template <bool Moving> struct Way
{
    F4 from, slope;
    explicit Way(const float (&ramp)[8]) : from(load4(ramp)), slope(Moving ? load4(ramp + 4) : from) {}
    SPIRALS_INLINE F4 at(F4 t) const { return Moving ? plus(from, slope, t) : from; }
    SPIRALS_INLINE F2 at(F2 t) const { return Moving ? plus(first(from), first(slope), t) : first(from); }
};
template <bool Moving, class F> SPIRALS_INLINE void onward(F& t, F step)
{
    if (Moving)
        t = t + step;
}
// For each step of the frames: a whole tick without a loop.
template <int Frames, int Step, class Body> SPIRALS_INLINE void each(int frames, const Body& body)
{
    if constexpr (Frames != 0)
    {
        SPIRALS_UNROLL
        for (int n = 0; n < Frames; n += Step)
            body(n);
    }
    else
        for (int n = 0; n < frames; n += Step)
            body(n);
}
alignas(16) constexpr float kPairTimes[4] = {0.0f, 0.0f, 1.0f, 1.0f}, kFourTimes[4] = {0.0f, 1.0f, 2.0f, 3.0f};
template <bool Moving> SPIRALS_INLINE F4 timesOf(int at, const float (&each)[4])
{
    return Moving ? all(static_cast<float>(at)) + load4(each) : all(0.0f);
}
} // namespace

// The shifter's oscillators for the whole tick.
void Engine::oscillate()
{
    // A steady one is worked out for four frames, and turned on from those.
    const auto wave = [this](int i, F4 (&s)[4], F4 (&c)[4]) {
        const uint32_t a = turn_[i], d = advance_[i], b = bend_[i];
        if (b == 0)
        {
            const uint32_t at[4] = {a, a + d, a + 2 * d, a + 3 * d};
            const U4 here = angles(at);
            s[0] = sine(here);
            c[0] = sine(here + quarterTurn());
            if (! stepKnown_[i] || d != stepOf_[i])
            {
                const uint32_t on[4] = {4 * d, 4 * d + (1u << 30), 0, 0};
                float turned[4];
                store4(turned, sine(angles(on)));
                step_[i][0] = turned[0];
                step_[i][1] = turned[1];
                stepOf_[i] = d;
                stepKnown_[i] = true;
            }
            const F2 step = load2(step_[i]);
            for (int k = 1; k < 4; ++k)
            {
                s[k] = plusLane<0>(timesLane<1>(s[k - 1], step), c[k - 1], step);
                c[k] = lessLane<0>(timesLane<1>(c[k - 1], step), s[k - 1], step);
            }
            return;
        }
#if SPIRALS_NEON
        const uint32x4_t index = {0, 1, 2, 3}, curve = {0, 0, 1, 3}, delta = {6, 10, 14, 18};
        U4 here{vmlaq_n_u32(vmlaq_n_u32(vdupq_n_u32(a), index, d), curve, b)};
        U4 step{vmlaq_n_u32(vdupq_n_u32(4 * d), delta, b)};
        const U4 more{vdupq_n_u32(16 * b)};
        for (int k = 0; k < 4; ++k)
        {
            s[k] = sine(here);
            c[k] = sine(here + quarterTurn());
            here = here + step;
            step = step + more;
        }
#else
        uint32_t at[4] = {a, a + d, a + 2 * d + b, a + 3 * d + 3 * b};
        for (uint32_t k = 0; k < 4; ++k)
        {
            const U4 here = angles(at);
            s[k] = sine(here);
            c[k] = sine(here + quarterTurn());
            // Four frames on: n d + n (n - 1) / 2 b
            for (uint32_t j = 0; j < 4; ++j)
                at[j] += 4 * d + (6 + 4 * (4 * k + j)) * b;
        }
#endif
    };
    F4 sl[4], cl[4], sr[4], cr[4];
    wave(0, sl, cl);
    const bool alike = turn_[0] == turn_[1] && advance_[0] == advance_[1] && bend_[0] == bend_[1];
    if (! alike)
        wave(1, sr, cr);
    for (int k = 0; k < 4; ++k)
    {
        store44(sine_ + 8 * k, sl[k], alike ? sl[k] : sr[k]);
        store44(cosine_ + 8 * k, cl[k], alike ? cl[k] : cr[k]);
    }
    for (int i = 0; i < 2; ++i)
        turn_[i] += kTick * advance_[i] + kTick * (kTick - 1) / 2 * bend_[i];
}

// At the edges of the range the two chains of the phase network are no longer a quarter turn apart: what lies below 30 Hz, or
// within 30 Hz of half the sample rate, can come out up to 3 dB louder. No one hears that. But with FEEDBACK above 70 % it
// would grow with each repeat until it bends all the rest. So this adds up how much each edge can have grown, and closes the
// filters there before it matters.
void Engine::watchEdges()
{
    constexpr float kMuch = 4.0f, kMost = 6.0f; // as powers of e: 17 and 26 dB
    const float loop = feedbackMost_ * feedbackMost_, side = absolute(levelEnd_[3]);
    // The LFO meets the same sound at the same angle again and again, and on DELAY it also squeezes it together.
    const bool squeezes = depth_[kToDelay] != 0.0f, swings = squeezes || depth_[kToShift] != 0.0f || depth_[kToPhase] != 0.0f;
    const float gain[2] = {squeezes ? 1.0f : lowEdge_, 1.0f}; // how much of the 3 dB gets through the high-pass, at 5 Hz or above
    float more[2] = {-1.0f, -1.0f}; // for each repeat
    const bool shifting = risky_ && ! passing_;
    if (shifting && swings)
        for (int k = 0; k < 2; ++k)
            more[k] = loop * (1.0f + side * side * gain[k]) - 1.0f;
    for (int i = 0; i < 2 && shifting && ! swings; ++i)
    {
        const auto by = static_cast<float>(static_cast<int32_t>(advance_[i]));
        const float c = cosine_[2 * kTick - 2 + i], s = levelEnd_[3] * sine_[2 * kTick - 2 + i], tilt = 2.0f * c * s;
        for (int k = 0; k < 2; ++k)
        {
            const float worst = 1.0f + side * side * gain[k];
            if (by == 0.0f) // PHASE stands: at one of the edges it takes away
                more[k] = higher(more[k], loop * (c * c + s * s + higher(k == 0 ? -tilt : tilt, 0.0f) * gain[k]) - 1.0f);
            else if (absolute(by) < static_cast<float>(1 << 22)) // each repeat may meet the worst angle
                more[k] = higher(more[k], loop * worst - 1.0f);
            else if ((k == 0) == (by * levelEnd_[3] < 0.0f))
            {
                // Faster than 43 Hz at 44.1 kHz: a repeat takes it away from the edge in two halves, and the next one brings
                // both back together.
                const float back = 0.5f + 0.5f * side;
                more[k] = higher(more[k], 0.5f * (loop * loop * worst * back * back - 1.0f));
            }
        }
    }
    for (int k = 0; k < 2; ++k)
    {
        grown_[k] = clampTo(grown_[k] + (more[k] > 0.001f ? more[k] : more[k] - 0.1f) * share_, 0.0f, kMost);
        const bool closed = grown_[k] > kMuch || (closed_[k] && grown_[k] > 0.0f);
        edgesMoving_ = edgesMoving_ || closed != closed_[k];
        closed_[k] = closed;
    }
}

// A moving delay can stretch the same part of a repeat again and again. Even without the shifter, the
// filtered sound can then grow. Measure before writing in place, including when the host splits a tick.
void Engine::hearInput(const float* left, const float* right, int count)
{
    F4 peak = all(inputPeak_);
    if (count == kTick)
    {
        for (int i = 0; i < kTick; i += 4)
            peak = higher(peak, higher(size(load4(left + i)), size(load4(right + i))));
        inputPeak_ = highest(peak);
        return;
    }
    int n = 0;
    for (; n + 4 <= count; n += 4)
        peak = higher(peak, higher(size(load4(left + n)), size(load4(right + n))));
    inputPeak_ = highest(peak);
    for (; n < count; ++n)
        inputPeak_ = higher(inputPeak_, higher(absolute(left[n]), absolute(right[n])));
}

void Engine::watchDelay()
{
    // Leave room for repeats to overlap. Follow the input down more slowly than a normal tail, by
    // half the requested loss per repeat. At full feedback a steady repeat may last indefinitely.
    // A tail already in the ring counts as input on entry.
    constexpr float kRoom = 4.0f; // 12 dB above the input
    if (allowance_ == 0.0f && repeatPeak_ == 0.0f)
        allowance_ = kRoom * loudest_;
    const float part = std::min(share_ * 0.25f, 0.02f); // at least 50 ticks per repeat for short delays
    const float loss = 0.5f * (1.0f - controls.feedback);
    allowance_ = higher(kRoom * inputPeak_, allowance_ * (1.0f - loss * part));
    inputPeak_ = 0.0f;
    // Hold the correction through the gaps between echoes. Let an old peak fall by at least 2 %
    // per repeat so it can let go even at full feedback. Use the usual FEEDBACK glide.
    repeatPeak_ = higher(loudest_, repeatPeak_ * (1.0f - higher(loss, 0.02f) * part));
    const float limit = repeatPeak_ > allowance_ ? allowance_ / repeatPeak_ : 1.0f;
    if (limit != limit_)
    {
        limit_ = limit;
        levelsStand_ = false;
    }
}

// DELAY, while the place moves or stands between two frames: 16 weights for each frame, from between two rows of them.
struct Engine::Place
{
    Place() = default;
    Place(const Engine& e, int i)
        : line(e.line_), rows(e.kernels_[e.speed_[i]]), kernels(e.kernels_), size(e.size_), at(e.write_ - 8), base(e.base_[i])
    {
        const auto m = static_cast<int32_t>(static_cast<uint32_t>(e.at_));
        place = e.place24_[i] + m * e.step24_[i] + m * (m - 1) / 2 * e.more24_[i];
        step = e.step24_[i] + m * e.more24_[i];
        more = e.more24_[i];
    }
    // The weights of the next frame, and the first of the 16 frames they are for.
    SPIRALS_INLINE const float* next(F4 (&h)[4])
    {
        const int back = base + (place >> 24), part = place & 0xffffff;
        place += step;
        step += more;
        int from = at - back;
        ++at;
        const float* row = rows[part >> 17];
        F4 t = part17(part & 0x1ffff);
        if (back < 8) // so near that there are no 8 frames on the far side of it
        {
            row = kernels[back >= 2 ? kNear : kNearest][back < 1 ? 0 : part >> 17];
            t = back < 1 ? all(0.0f) : t;
            from = at - 7 - std::max(back, 1); // these begin six frames earlier
        }
        for (int k = 0; k < 4; ++k)
        {
            const F4 low = load4(row + 4 * k);
            h[k] = plus(low, load4(row + kTaps + 4 * k), t);
        }
        return line + 2 * (from < 0 ? from + size : from);
    }
    SPIRALS_INLINE F2 both()
    {
        F4 h[4], l[4], r[4];
        const float* const p = next(h);
        for (int k = 0; k < 4; ++k)
            load44(p + 8 * k, l[k], r[k]);
        return sums(plus(h[0] * l[0], h[1], l[1]) + plus(h[2] * l[2], h[3], l[3]), plus(h[0] * r[0], h[1], r[1]) + plus(h[2] * r[2], h[3], r[3]));
    }
    template <int Side> SPIRALS_INLINE F2 one() // twice
    {
        F4 h[4], x[4][2];
        const float* const p = next(h);
        for (int k = 0; k < 4; ++k)
            load44(p + 8 * k, x[k][0], x[k][1]);
        const F4 sum = plus(h[0] * x[0][Side], h[1], x[1][Side]) + plus(h[2] * x[2][Side], h[3], x[3][Side]);
        return sums(sum, sum);
    }

    const float* line = nullptr;
    const float (*rows)[2 * kTaps] = nullptr;
    const float (*kernels)[kPhases + 1][2 * kTaps] = nullptr;
    int size = 0, at = 0, base = 0;
    int32_t place = 0, step = 0, more = 0;
};

template <int Frames> void Engine::read(float* out, int count) const
{
    const int frames = Frames ? Frames : count;
    Place l(*this, 0);
    if (same_)
    {
        for (int n = 0; n < frames; ++n)
            store2(out + 2 * n, l.both());
        return;
    }
#if SPIRALS_ARM_TICKS
    // ahead_ == kTick requires a minimum delay of at least kTick + 7
    // across all three control points for a fractional read.
    if (Frames == kTick && ahead_ == kTick)
    {
        arm::readSide<0>(line_, size_, write_ - 8 - base_[0], l.rows, place24_[0], step24_[0], more24_[0], out);
        arm::readSide<1>(line_, size_, write_ - 8 - base_[1], kernels_[speed_[1]], place24_[1], step24_[1], more24_[1], out + 1);
        return;
    }
#endif
    for (int n = 0; n < frames; ++n)
        storeFirst(out + 2 * n, l.one<0>());
    Place r(*this, 1);
    for (int n = 0; n < frames; ++n)
        storeFirst(out + 2 * n + 1, r.one<1>());
}

namespace
{
SPIRALS_INLINE F2 smearSample(F2 x, F2 gain, F2 late, float* left, float* right, int again)
{
    const F2 into = plus(x, gain, late);
    unpair(into, left, right);
    if (again)
        unpair(into, left + again, right + again);
    return less(late, gain, into);
}
} // namespace

// One of the smear's all-pass filters, for both channels at once and frame by frame: frame n from here, one after the other.
struct Engine::Stage
{
    Stage() {}
    Stage(const Engine& e, int k) : again(e.smearWrite_ < kGuard ? e.smearSize_ : 0), mask(e.smearMask_)
    {
        const int at = e.smearWrite_;
        uint32_t from[4], on[4];
        steady = true;
        for (int i = 0; i < 2; ++i)
        {
            ring[i] = e.smear_[k][i];
            now[i] = ring[i] + at;
            glide[i] = e.backStep_[k][i];
            const int32_t back = e.backAt_[k][i] + e.at_ * glide[i];
            steady = steady && glide[i] == 0 && (back & 0xffff) == 0;
            late[i] = ring[i] + ((at - (back >> 16)) & mask);
            place[i] = (at << 16) - back - 1; // rounds down to the older of the two frames it lies between, or to the one before
            from[i] = from[i + 2] = static_cast<uint32_t>(back);
            on[i] = on[i + 2] = static_cast<uint32_t>(glide[i]);
        }
        backs = angles(from);
        glides = angles(on);
    }
    SPIRALS_INLINE F2 next(F2 x, F2 g, int n)
    {
        const F2 delayed = steady ? pair(late[0] + n, late[1] + n) : between();
        return smearSample(x, g, delayed, now[0] + n, now[1] + n, again);
    }
    F2 between()
    {
        // The older frame of each channel, and the one after it.
        F2 two[2];
        for (int i = 0; i < 2; ++i)
        {
            two[i] = load2(ring[i] + ((place[i] >> 16) & mask));
            place[i] += (1 << 16) - glide[i];
        }
        F4 before, after;
        split(join(two[0], two[1]), join(two[0], two[1]), before, after);
        const F4 part = parts16(backs);
        backs = backs + glides;
        return first(plus(after, before - after, part));
    }

    float *ring[2], *now[2];
    const float* late[2];
    int again, mask;
    int32_t place[2], glide[2];
    U4 backs, glides;
    bool steady;
};

// SMEAR: six all-pass filters after each other. Where they are long enough, each channel is done by itself and four frames
// at a time.
template <bool Moving, int Frames> void Engine::smear(const float* in, float* out, int count)
{
    const int frames = Frames ? Frames : count;
    alignas(16) float y[2][kTick + 4];
    for (int n = 0; n < frames; n += 4)
    {
        F4 l, r;
        load44(in + 2 * n, l, r);
        store4(y[0] + n, l);
        store4(y[1] + n, r);
    }
    const Way<Moving> gain(smearGainRamp_), mix(smearMixRamp_);
    const F4 four = all(4.0f), start = timesOf<Moving>(at_, kFourTimes);
    const int write = smearWrite_, again = write < kGuard ? smearSize_ : 0; // the guard behind the end, right away
#if SPIRALS_NEON
    // Four consecutive frames move by at most 3/4 of a frame. Their
    // integer offsets differ by at most one, so six samples supply
    // both neighbours for every tap, even across the ring boundary.
    const bool gliding = Frames == kTick && ! smearSteady_ && longTaps_;
    if (gliding)
    {
        F4 g[4];
        F4 t = start;
        for (int n = 0; n < 4; ++n)
        {
            g[n] = gain.at(t);
            onward<Moving>(t, four);
        }
        for (int i = 0; i < 2; ++i)
        {
            F4 x[4];
            for (int n = 0; n < 4; ++n)
                x[n] = load4(y[i] + 4 * n);
            for (int k = 0; k < kStages; ++k)
            {
                float* const ring = smear_[k][i];
                const int glide = backStep_[k][i];
                const int bias = std::min(3 * glide, 0);
                int back = backAt_[k][i] + bias;
                const int32x4_t indices = {0, 1, 2, 3};
                const int32x4_t distance = vmlaq_s32(vdupq_n_s32(-bias), indices, vdupq_n_s32(glide));
#if SPIRALS_ARM_TICKS
                arm::smearStage(x, g, ring, write, smearMask_, back, glide, distance);
#else
                float* const now = ring + write;
                if (glide != 0 || (back & 0xffff))
                {
                    for (int n = 0; n < 4; ++n)
                    {
                        const float* const p = ring + ((write + 4 * n - 2 - (back >> 16)) & smearMask_);
                        const uint32x4_t parts = vreinterpretq_u32_s32(vaddq_s32(vdupq_n_s32(back & 0xffff), distance));
                        const uint32x4_t older = vcgeq_u32(parts, vdupq_n_u32(1u << 16));
                        const float32x4_t a = vld1q_f32(p), b = vld1q_f32(p + 1), c = vld1q_f32(p + 2);
                        const F4 before{vbslq_f32(older, a, b)}, after{vbslq_f32(older, b, c)};
                        const F4 late = plus(after, before - after, parts16({parts}));
                        const F4 into = plus(x[n], g[n], late);
                        store4(now + 4 * n, into);
                        x[n] = less(late, g[n], into);
                        back += 4 * glide;
                    }
                }
                else
                {
                    const float* from = ring + ((write - (back >> 16)) & smearMask_);
                    SPIRALS_UNROLL
                    for (int n = 0; n < 4; ++n)
                    {
                        const F4 late = load4(from + 4 * n);
                        const F4 into = plus(x[n], g[n], late);
                        store4(now + 4 * n, into);
                        x[n] = less(late, g[n], into);
                    }
                }
#endif
            }
            for (int n = 0; n < 4; ++n)
                store4(y[i] + 4 * n, x[n]);
        }
        // Only the next tick can read any of these writes. Copy the
        // guard once after both channels have passed through all stages.
        if (again)
            for (const auto& stage : smear_)
                for (float* ring : stage)
                {
                    float* const now = ring + write;
#if SPIRALS_ARM_TICKS
                    arm::copyGuard(now, again);
#else
                    std::memcpy(now + again, now, sizeof(float) * kTick);
#endif
                }
    }
#else
    const bool gliding = false;
#endif
    const bool plain = smearSteady_;
    for (int k = 0; k < kStages && plain; ++k)
    {
        // The two channels side by side: while one waits for its result, the other goes on.
        float *const l = smear_[k][0], *const r = smear_[k][1];
        float *nowL = l + write, *nowR = r + write, *x = y[0];
        const float *lateL = l + ((write - (backAt_[k][0] >> 16)) & smearMask_), *lateR = r + ((write - (backAt_[k][1] >> 16)) & smearMask_);
        F4 t = start;
        each<Frames, 4>(frames, [&](int) {
            const F4 g = gain.at(t), a = load4(lateL), b = load4(lateR), intoL = plus(load4(x), g, a), intoR = plus(load4(x + kTick + 4), g, b);
            lateL += 4, lateR += 4;
            store4(nowL, intoL);
            store4(nowR, intoR);
            if (again)
            {
                store4(nowL + again, intoL);
                store4(nowR + again, intoR);
            }
            nowL += 4, nowR += 4;
            const F4 outL = less(a, g, intoL), outR = less(b, g, intoR);
            store4(x, outL);
            store4(x + kTick + 4, outR);
            x += 4;
            onward<Moving>(t, four);
        });
    }
    for (int k = 0; k < kStages && ! plain && ! gliding; ++k)
    {
        if (smearShort_[k])
        {
            Stage stage(*this, k);
            F2 t = first(timesOf<Moving>(at_, kPairTimes));
            for (int n = 0; n < frames; ++n)
            {
                unpair(stage.next(pair(y[0] + n, y[1] + n), gain.at(t), n), y[0] + n, y[1] + n);
                onward<Moving>(t, both(1.0f));
            }
            continue;
        }
        for (int i = 0; i < 2; ++i)
        {
            float* const ring = smear_[k][i];
            float* const now = ring + write;
            float* const x = y[i];
            F4 t = start;
            const auto step = [&](int n, F4 late) {
                const F4 g = gain.at(t), into = plus(load4(x + n), g, late);
                store4(now + n, into);
                store4(now + n + again, into);
                store4(x + n, less(late, g, into));
                onward<Moving>(t, four);
            };
            if (backStep_[k][i] == 0 && (backAt_[k][i] & 0xffff) == 0)
            {
                const float* const from = ring + ((write - (backAt_[k][i] >> 16)) & smearMask_);
                for (int n = 0; n < frames; n += 4)
                    step(n, load4(from + n));
                continue;
            }
            const int32_t glide = backStep_[k][i];
            const auto on = static_cast<uint32_t>(glide);
            int32_t back = backAt_[k][i] + at_ * glide;
            const uint32_t each[4] = {static_cast<uint32_t>(back), static_cast<uint32_t>(back) + on, static_cast<uint32_t>(back) + 2 * on,
                                      static_cast<uint32_t>(back) + 3 * on},
                           on4[4] = {4 * on, 4 * on, 4 * on, 4 * on};
            U4 backs = angles(each);
            const U4 further = angles(on4);
            for (int n = 0; n < frames; n += 4)
            {
                F2 near[4]; // each frame's two neighbours, the older one first
                for (int j = 0; j < 4; ++j)
                {
                    near[j] = load2(ring + ((write + n + j - 1 - (back >> 16)) & smearMask_));
                    back += glide;
                }
                F4 before, after;
                split(join(near[0], near[1]), join(near[2], near[3]), before, after);
                step(n, plus(after, before - after, parts16(backs)));
                backs = backs + further;
            }
        }
    }
    F4 t = start;
    for (int n = 0; n < frames; n += 4)
    {
        F4 l, r;
        load44(in + 2 * n, l, r);
        const F4 m = mix.at(t);
        store44(out + 2 * n, plus(l, load4(y[0] + n) - l, m), plus(r, load4(y[1] + n) - r, m));
        onward<Moving>(t, four);
    }
}

// HIGH-PASS, then LOW-PASS: state-variable filters without resonance. The low-pass works one frame behind the high-pass, so
// that one step does both: the first half of each value is the high-pass.
template <bool Moving, int Frames> void Engine::filter(const float* in, float* out, int count)
{
    const int frames = Frames ? Frames : count;
    const Way<Moving> keep(filterRamp_[0]), a(filterRamp_[1]), b(filterRamp_[2]);
    const F2 half = both(0.5f), soft = both(0.70710678f);
    const auto now = static_cast<float>(at_);
    F2 h1 = load2(high_[0]), h2 = load2(high_[1]);
    const auto highOnly = [&](F2 x, F4 t) {
        const F2 v = x - h2, n1 = plus(first(keep.at(t)) * h1, first(a.at(t)), v), n2 = plus(plus(h2, first(a.at(t)), h1), first(b.at(t)), v);
        const F2 y = less(less(x, soft, h1 + n1), half, h2 + n2);
        h1 = n1;
        h2 = n2;
        return y;
    };
    if (lowOpen_)
    {
        F4 t = all(now);
        for (int n = 0; n < frames; ++n)
        {
            store2(out + 2 * n, highOnly(load2(in + 2 * n), t));
            onward<Moving>(t, all(1.0f));
        }
        store2(high_[0], h1);
        store2(high_[1], h2);
        return;
    }

    const Way<Moving> open(openRamp_);
    F2 y = highOnly(load2(in), all(now));
    F4 s1 = join(h1, load2(low_[0])), s2 = join(h2, load2(low_[1]));
    F4 t = join(both(now + 1.0f), both(now));
#if SPIRALS_ARM_TICKS
    if constexpr (Moving && Frames == kTick)
        arm::filter(in, out, filterRamp_, join(second(open.from), second(open.slope)), join(soft, half), s1, s2, t, y);
    else
#endif
    for (int n = 1; n < frames; ++n)
    {
        const F4 x = join(load2(in + 2 * n), y), aa = a.at(t);
        const F4 v = x - s2, n1 = plus(keep.at(t) * s1, aa, v), n2 = plus(plus(s2, aa, s1), b.at(t), v);
        const F4 sum1 = s1 + n1, sum2 = s2 + n2;
        const F2 z = second(sum2) * half;
        store2(out + 2 * n - 2, plus(z, y - z, second(open.at(t))));
        y = less(less(first(x), soft, first(sum1)), half, first(sum2));
        s1 = n1;
        s2 = n2;
        onward<Moving>(t, all(1.0f));
    }
    {
        const F2 l1 = second(s1), l2 = second(s2), aa = second(a.at(t)), v = y - l2;
        const F2 n1 = plus(second(keep.at(t)) * l1, aa, v), n2 = plus(plus(l2, aa, l1), second(b.at(t)), v), z = (l2 + n2) * half;
        store2(out + 2 * frames - 2, plus(z, y - z, second(open.at(t))));
        store2(low_[0], n1);
        store2(low_[1], n2);
    }
    store2(high_[0], first(s1));
    store2(high_[1], first(s2));
}

// Three sections of one chain of the phase network, two frames at a time. y[n] = x[n - 2] - gain (x[n] - y[n - 2]): the
// frames two before are the last F4. What a section gives is upside down, and the next one turns it back.
// Each section works two frames behind the one before it. So the three have nothing to wait for in each other, where the
// processor takes a dozen cycles for each result.
template <int Frames, bool Last, bool Late> SPIRALS_INLINE void sections(float (*past)[4], const float* gains, const float* in, float* out, int frames)
{
#if SPIRALS_ARM_TICKS
    if constexpr (Frames == kTick)
        return arm::sections<Last, Late>(past, gains, in, out);
#endif
    const F2 gain = load2(gains), gain3 = load2(gains + 2);
    F4 x = load4(past[0]), a = load4(past[1]), b = load4(past[2]), c = load4(past[3]), a0 = a, b0 = b; // the last ones, and those before
    const auto give = [&](float* to, F4 y) {
        store4(to, Late ? between(c, y) : y);
        c = y;
    };
    {
        const F4 next = load4(in);
        a = lessLane<0>(x, next - a, gain);
        x = next;
    }
    {
        const F4 next = load4(in + 4), y2 = lessLane<1>(a0, a - b, gain), y1 = lessLane<0>(x, next - a, gain);
        x = next;
        a0 = a, a = y1;
        b = y2;
    }
    each<Frames ? Frames - 4 : 0, 2>(frames - 4, [&](int n) {
        const F4 next = load4(in + 2 * n + 8);
        three(x, a0, b0, next, a, b, c, gain, gain3);
        const F4 y1 = x, y2 = a0, y3 = b0;
        x = next;
        a0 = a, a = y1;
        b0 = b, b = y2;
        give(out + 2 * n, y3);
    });
    {
        const F4 y3 = lessLane<0>(b0, b - c, gain3), y2 = lessLane<1>(a0, a - b, gain);
        b0 = b, b = y2;
        give(out + 2 * frames - 8, y3);
    }
    give(out + 2 * frames - 4, lessLane<0>(b0, b - c, gain3));
    // The next three begin with what these gave before this call, and keep the new frames themselves.
    store4(past[0], x);
    store4(past[1], a);
    store4(past[2], b);
    if (Last)
        store4(past[3], c);
}

// The phase network: two chains whose outputs are a quarter turn apart. The second comes out one frame later.
template <int Frames> void Engine::quarter(Quarter& q, const float* a, const float* b, float* outA, float* outB, int count)
{
    const int frames = Frames ? Frames : count;
    sections<Frames, false, false>(q.past[0], kQuarter[0], a, outA, frames);
    sections<Frames, false, false>(q.past[1], kQuarter[1], b, outB, frames);
    sections<Frames, true, false>(q.past[0] + 3, kQuarter[0] + 3, outA, outA, frames);
    sections<Frames, true, true>(q.past[1] + 3, kQuarter[1] + 3, outB, outB, frames);
}

// The frequency shifter: the signal and its copy a quarter turn later, turned by the oscillator. SIDEBAND weighs the sum
// against the difference.
template <bool Moving, bool Upper, int Frames> float Engine::shift(float* x, int count)
{
    const int frames = Frames ? Frames : count;
    alignas(16) float a[2 * kTick], b[2 * kTick], other[2 * kTick];
    quarter<Frames>(shifter_, x, x, a, b, frames);
    const Way<Moving> side(sideRamp_), clean(cleanRamp_);
    const float *const sine = sine_ + 2 * at_, *const cosine = cosine_ + 2 * at_;
    const F4 two = all(2.0f), start = timesOf<Moving>(at_, kPairTimes);
    F4 t = start, most = all(0.0f);
    if (! cleaning_)
    {
        each<Frames, 2>(frames, [&](int n) {
            const F4 s = load4(sine + 2 * n), sided = Upper ? s : side.at(t) * s, y = less(load4(a + 2 * n) * load4(cosine + 2 * n), load4(b + 2 * n), sided);
            store4(x + 2 * n, y);
            most = higher(most, size(y));
            onward<Moving>(t, two);
        });
        return highest(most);
    }
#if defined(__arm__) && SPIRALS_NEON
#pragma GCC unroll 2
#endif
    for (int n = 0; n < frames; n += 2)
    {
        const F4 real = load4(a + 2 * n), late = load4(b + 2 * n), s = load4(sine + 2 * n), c = load4(cosine + 2 * n);
        const F4 sided = Upper ? s : side.at(t) * s;
        store4(x + 2 * n, less(real * c, late, sided));
        store4(other + 2 * n, plus(late * c, real, sided));
        onward<Moving>(t, two);
    }
    // What went below 0 Hz or above half the sample rate now turns the other way round, and cancels here.
    quarter<Frames>(cleaner_, x, other, a, b, frames);
    t = start;
    if (Moving && crossing_ && ! joining_)
    {
        // Crossing replaces the peak of the shifter. Take the peak
        // once, after the crossfade, while the samples are still here.
        const Way<true> cross(crossRamp_);
#if defined(__arm__) && SPIRALS_NEON
#pragma GCC unroll 2
#endif
        for (int n = 0; n < frames; n += 2)
        {
            const F4 dirty = load4(x + 2 * n), kept = (load4(a + 2 * n) - load4(b + 2 * n)) * all(0.5f);
            const F4 before = plus(dirty, kept - dirty, clean.at(t));
            const F4 y = plus(before, swapped(before) - before, cross.at(t));
            store4(x + 2 * n, y);
            most = higher(most, size(y));
            t = t + two;
        }
        return highest(most);
    }
    const F4 half = all(0.5f);
#if defined(__arm__) && SPIRALS_NEON
#pragma GCC unroll 2
#endif
    for (int n = 0; n < frames; n += 2)
    {
        const F4 dirty = load4(x + 2 * n), kept = (load4(a + 2 * n) - load4(b + 2 * n)) * half, y = plus(dirty, kept - dirty, clean.at(t));
        store4(x + 2 * n, y);
        most = higher(most, size(y));
        onward<Moving>(t, two);
    }
    return highest(most);
}

// The shifter, or the way past it. Returns the peak.
template <int Frames> float Engine::turned(float* x, int count)
{
    const int frames = Frames ? Frames : count;
    const auto shifted = [&] {
        return turnMoves_ ? shift<true, false, Frames>(x, frames) : upper_ ? shift<false, true, Frames>(x, frames) : shift<false, false, Frames>(x, frames);
    };
    if (! passing_ && ! joining_)
        return shifted();
    F4 most = all(0.0f);
    if (passing_)
    {
        each<Frames, 2>(frames, [&](int n) { most = higher(most, size(load4(x + 2 * n))); });
        return highest(most);
    }
    alignas(16) float past[2 * kTick];
    std::memcpy(past, x, sizeof(float) * 2 * static_cast<size_t>(frames));
    shifted();
    const Way<true> straight(straightRamp_);
    F4 t = timesOf<true>(at_, kPairTimes);
    for (int n = 0; n < frames; n += 2)
    {
        const F4 y = load4(x + 2 * n), z = plus(y, load4(past + 2 * n) - y, straight.at(t));
        store4(x + 2 * n, z);
        most = higher(most, size(z));
        onward<true>(t, all(2.0f));
    }
    return highest(most);
}

// CROSS, the feedback into the delay line, and MIX. `loudest` is the peak of x.
template <bool Moving, int Frames> void Engine::finish(const float* inL, const float* inR, float* x, float* outL, float* outR, float loudest, int count)
{
    const int frames = Frames ? Frames : count;
    const F4 two = all(2.0f), start = timesOf<Moving>(at_, kPairTimes);
    // A moving shifter can already have crossed the cleaned signal.
    if (crossing_ && ! (turnMoves_ && cleaning_ && ! passing_ && ! joining_))
    {
        const Way<Moving> cross(crossRamp_);
        F4 t = start, most = all(0.0f);
        each<Frames, 2>(frames, [&](int n) {
            const F4 before = load4(x + 2 * n), y = plus(before, swapped(before) - before, cross.at(t));
            store4(x + 2 * n, y);
            most = higher(most, size(y));
            onward<Moving>(t, two);
        });
        loudest = highest(most);
    }
    loudest_ = higher(loudest_, loudest);

    // Up to full scale the feedback is clean. Above it, it bends, and never gets past twice that. What is lost is not taken
    // at the frames but on the straight line between two of them (Simpson's rule): that keeps most of the new harmonics
    // from folding back as tones that do not belong to the sound.
    const bool bends = looping_ && (! (loudest * feedbackMost_ < 0.999f) || ! (absolute(back_[0]) <= 1.0f) || ! (absolute(back_[1]) <= 1.0f));
    const Way<Moving> feedback(feedbackRamp_), dry(dryRamp_), wet(wetRamp_);
    float* const line = line_ + 2 * write_;
    F4 loud = all(0.0f), heardMost = all(0.0f);
    if (bends)
    {
        F4 last = load4(back_), t = start;
        for (int n = 0; n < frames; n += 2)
        {
            const F4 in = twoFrames(inL + n, inR + n), b = load4(x + 2 * n) * feedback.at(t), previous = join(second(last), first(b));
            const F4 gone = plus(lost(previous) + lost(b), all(4.0f), lost((previous + b) * all(0.5f))) * all(1.0f / 6.0f);
            const F4 into = in + higher(all(-2.0f), lower(all(2.0f), b + gone));
            loud = higher(loud, higher(size(in + b), size(into)));
            store4(line + 2 * n, into);
            last = b;
            onward<Moving>(t, two);
        }
    }

    F2 direct = load2(direct_);
    const F2 step = both(directStep_);
    const auto mix = [&](int n, F4 in, F4 y, F4 t) {
        const F2 y0 = first(y) - direct, then = plus(direct, y0, step), y1 = second(y) - then;
        direct = plus(then, y1, step);
        const F4 heard = join(y0, y1);
        heardMost = higher(heardMost, size(heard));
        channels(plus(in * dry.at(t), heard, wet.at(t)), outL + n, outR + n);
    };
    F4 t = start;
    if (looping_ && ! bends)
    {
#if SPIRALS_ARM_TICKS
        if constexpr (Moving && Frames == kTick)
            arm::finish(inL, inR, x, line, outL, outR, feedbackRamp_, dryRamp_, wetRamp_, t, step, direct, loud, heardMost);
        else
#endif
        for (int n = 0; n < frames; n += 2)
        {
            const F4 in = twoFrames(inL + n, inR + n), y = load4(x + 2 * n), into = plus(in, y, feedback.at(t));
            store4(line + 2 * n, into);
            loud = higher(loud, size(into));
            mix(n, in, y, t);
            onward<Moving>(t, two);
        }
    }
    else
        for (int n = 0; n < frames; n += 2)
        {
            mix(n, twoFrames(inL + n, inR + n), load4(x + 2 * n), t);
            onward<Moving>(t, two);
        }
    store2(direct_, direct);
    wetPeak_ = higher(wetPeak_, highest(heardMost));
    if (! looping_)
        return;
    const F2 b = second(load4(x + 2 * frames - 4) * feedback.at(timesOf<Moving>(at_ + frames - 2, kPairTimes)));
    store4(back_, join(b, b));
    loudest_ = higher(loudest_, highest(loud));
    repeat(line_, size_, write_, frames);
}

// `count` more frames of the tick, an even number.
template <int Frames> void Engine::pass(const float* inL, const float* inR, float* outL, float* outR, int count)
{
    const int frames = Frames ? Frames : count;
    alignas(16) float x[2 * kTick];
    if (! looping_)
    {
        float* const line = line_ + 2 * write_;
        F4 loud = all(loudest_);
        for (int n = 0; n < frames; n += 2)
        {
            const F4 in = twoFrames(inL + n, inR + n);
            store4(line + 2 * n, in);
            loud = higher(loud, size(in));
        }
        loudest_ = highest(loud);
        repeat(line_, size_, write_, frames);
    }
    const float* from = x;
    if (still_)
    {
        const int at = write_ - base_[0];
        from = line_ + 2 * (at < 0 ? at + size_ : at);
    }
    else
        read<Frames>(x, frames);
    if (smearing_)
    {
        // Smear loads four frames at a time. A partial delay read can end with only two in x.
        if (Frames == 0 && ! still_ && (frames & 2))
            store4(x + 2 * frames, all(0.0f));
        smearMoves_ ? smear<true, Frames>(from, x, frames) : smear<false, Frames>(from, x, frames);
        from = x;
        smearWrite_ = (smearWrite_ + frames) & smearMask_;
    }
    filtersMove_ ? filter<true, Frames>(from, x, frames) : filter<false, Frames>(from, x, frames);
    const float loudest = turned<Frames>(x, frames);
    levelsMove_ ? finish<true, Frames>(inL, inR, x, outL, outR, loudest, frames) : finish<false, Frames>(inL, inR, x, outL, outR, loudest, frames);
    write_ = write_ + frames < size_ ? write_ + frames : 0;
    at_ += frames;
}

namespace
{
// The phase network, both chains at once and frame by frame.
struct Chains
{
    template <class Q> void take(const Q& q)
    {
        for (int k = 0; k <= Engine::kSections; ++k)
        {
            const F4 a = load4(q.past[0][k]), b = load4(q.past[1][k]);
            past[0][k] = join(first(a), first(b));
            past[1][k] = join(second(a), second(b));
        }
    }
    template <class Q> void keep(Q& q) const
    {
        const F4(&older)[Engine::kSections + 1] = past[n & 1], (&newer)[Engine::kSections + 1] = past[~n & 1];
        for (int k = 0; k <= Engine::kSections; ++k)
        {
            store4(q.past[0][k], join(first(older[k]), first(newer[k])));
            store4(q.past[1][k], join(second(older[k]), second(newer[k])));
        }
    }
    SPIRALS_INLINE void next(F2 a, F2 b, F2& outA, F2& outB)
    {
        F4 x = join(a, b);
        F4* const older = past[n & 1];
        outB = second(past[~n & 1][Engine::kSections]);
        SPIRALS_UNROLL
        for (int k = 0; k < Engine::kSections; ++k)
        {
            const F4 gain = join(both(kQuarter[0][k]), both(kQuarter[1][k])), y = less(older[k], x - older[k + 1], gain);
            older[k] = x;
            x = y;
        }
        older[Engine::kSections] = x;
        outA = first(x);
        ++n;
    }
    F4 past[2][Engine::kSections + 1];
    unsigned n = 0;
};
} // namespace

// The whole way for each frame before the next one starts: for a delay of a few frames, which repeats what was written just
// before, and for what is left of a pass. It gives the same as pass().
template <bool Moving, bool Passing, bool OneFrame> void Engine::few(const float* inL, const float* inR, float* outL, float* outR, int frames)
{
    const Way<Moving> gain(smearGainRamp_), smearMix(smearMixRamp_), keep(filterRamp_[0]), in(filterRamp_[1]), through(filterRamp_[2]), open(openRamp_),
        side(sideRamp_), clean(cleanRamp_), cross(crossRamp_), feedback(feedbackRamp_), dryGain(dryRamp_), wetGain(wetRamp_), straight(straightRamp_);
    const F2 half = both(0.5f), soft = both(0.70710678f), step = both(directStep_);
    Place left, right;
    if (! OneFrame && ! still_)
    {
        left = {*this, 0};
        right = {*this, 1};
    }
    // A fixed smear can still have stages shorter than four frames. Read their
    // integer taps directly without setting up fractional positions or glides.
    struct Taps
    {
        float *l, *r;
        const float *lateL, *lateR;
    };
    Taps taps[kStages];
    Stage stages[kStages];
    const int again = smearWrite_ < kGuard ? smearSize_ : 0;
    for (int k = 0; k < kStages && (OneFrame || smearing_); ++k)
    {
        if constexpr (OneFrame)
        {
            float *const l = smear_[k][0], *const r = smear_[k][1];
            taps[k] = {l + smearWrite_, r + smearWrite_, l + ((smearWrite_ - (backAt_[k][0] >> 16)) & smearMask_),
                       r + ((smearWrite_ - (backAt_[k][1] >> 16)) & smearMask_)};
        }
        else
            stages[k] = {*this, k};
    }
    Chains shifter, cleaner;
    if (! Passing)
        shifter.take(shifter_);
    if (! OneFrame && ! Passing && cleaning_)
        cleaner.take(cleaner_);
    F2 h1 = load2(high_[0]), h2 = load2(high_[1]), l1 = load2(low_[0]), l2 = load2(low_[1]), direct = load2(direct_);
    F2 last = load2(back_), lostLast = first(lost(join(last, last))), loud = both(loudest_), peak = both(wetPeak_);
    F2 t = both(static_cast<float>(at_));
    // At one frame, the delay reads exactly what the previous iteration wrote.
    F2 previous = both(0.0f);
    if (OneFrame)
        previous = load2(line_ + 2 * (write_ ? write_ - 1 : size_ - 1));
    for (int n = 0; n < frames; ++n)
    {
        const F2 dry = pair(inL + n, inR + n);
        float* const line = line_ + 2 * (write_ + n);
        const auto write = [&](F2 into) {
            if (OneFrame)
                previous = into;
            store2(line, into);
            if (write_ < kGuard)
                store2(line + 2 * size_, into);
            loud = higher(loud, size(into));
        };
        if (! OneFrame && ! looping_)
            write(dry);

        F2 x;
        if (OneFrame)
            x = previous;
        else if (still_)
        {
            const int from = write_ + n - base_[0];
            x = load2(line_ + 2 * (from < 0 ? from + size_ : from));
        }
        else
            x = same_ ? left.both() : sides(left.one<0>(), right.one<1>());

        if (OneFrame || smearing_)
        {
            const F2 g = gain.at(t);
            F2 y = x;
            SPIRALS_UNROLL
            for (int k = 0; k < kStages; ++k)
            {
                if constexpr (OneFrame)
                {
                    const Taps& tap = taps[k];
                    const F2 late = pair(tap.lateL + n, tap.lateR + n);
                    y = smearSample(y, g, late, tap.l + n, tap.r + n, again);
                }
                else
                    y = stages[k].next(y, g, n);
            }
            x = plus(x, y - x, smearMix.at(t));
        }

        {
            const F2 a = in.at(t), v = x - h2, n1 = plus(keep.at(t) * h1, a, v), n2 = plus(plus(h2, a, h1), through.at(t), v);
            x = less(less(x, soft, h1 + n1), half, h2 + n2);
            h1 = n1;
            h2 = n2;
        }
        if (! OneFrame && ! lowOpen_)
        {
            const F2 a = second(in.at(join(t, t))), v = x - l2, n1 = plus(second(keep.at(join(t, t))) * l1, a, v), n2 = plus(plus(l2, a, l1), second(through.at(join(t, t))), v);
            const F2 z = (l2 + n2) * half;
            x = plus(z, x - z, open.at(t));
            l1 = n1;
            l2 = n2;
        }

        if (! Passing)
        {
            F2 a, b;
            const F2 past = x, s = load2(sine_ + 2 * (at_ + n)), c = load2(cosine_ + 2 * (at_ + n)), sided = side.at(t) * s;
            shifter.next(x, x, a, b);
            x = less(a * c, b, sided);
            if (! OneFrame && cleaning_)
            {
                const F2 other = plus(b * c, a, sided);
                cleaner.next(x, other, a, b);
                x = plus(x, (a - b) * half - x, clean.at(t));
            }
            if (Moving && joining_)
                x = plus(x, past - x, straight.at(t));
        }

        if (! OneFrame && crossing_)
            x = plus(x, swapped(x) - x, cross.at(t));
        loud = higher(loud, size(x));
        if (OneFrame || looping_)
        {
            const F2 back = x * feedback.at(t);
            const F4 gone = lost(join(back, (last + back) * half));
            loud = higher(loud, size(dry + back));
            write(dry + higher(both(-2.0f), lower(both(2.0f), back + plus(lostLast + first(gone), both(4.0f), second(gone)) * both(1.0f / 6.0f))));
            last = back;
            lostLast = first(gone);
        }

        const F2 heard = x - direct;
        direct = plus(direct, heard, step);
        peak = higher(peak, size(heard));
        unpair(plus(dry * dryGain.at(t), heard, wetGain.at(t)), outL + n, outR + n);
        onward<Moving>(t, both(1.0f));
    }
    if (OneFrame || smearing_)
        smearWrite_ = (smearWrite_ + frames) & smearMask_;
    store2(high_[0], h1);
    store2(high_[1], h2);
    store2(low_[0], l1);
    store2(low_[1], l2);
    if (! Passing)
        shifter.keep(shifter_);
    if (! OneFrame && ! Passing && cleaning_)
        cleaner.keep(cleaner_);
    if (OneFrame || looping_)
        store4(back_, join(last, last));
    store2(direct_, direct);
    loudest_ = highest(join(loud, loud));
    wetPeak_ = highest(join(peak, peak));
    write_ = write_ + frames < size_ ? write_ + frames : 0;
    at_ += frames;
}

void Engine::run(const float* inL, const float* inR, float* outL, float* outR, int frames)
{
    // A short delay repeats what this very tick writes: then it goes on in smaller steps.
    const int most = looping_ ? ahead_ : kTick;
    if (frames == kTick && most == kTick)
        return pass<kTick>(inL, inR, outL, outR, kTick);
    int n = 0;
    while (most >= kFew && frames - n >= kFew)
    {
        const int count = std::min(most, frames - n) & ~1;
        pass<0>(inL + n, inR + n, outL + n, outR + n, count);
        n += count;
    }
    if (n == frames)
        return;
    const bool moving = filtersMove_ || turnMoves_ || levelsMove_ || smearMoves_ || joining_;
    // A one-frame feedback loop with settled integer smear taps, high-pass
    // and shift only. Crossfade, low-pass or control ramps use the general path.
    if (! moving && ! passing_ && ! cleaning_ && lowOpen_ && ! crossing_ && looping_ &&
        still_ && base_[0] == 1 && smearing_ && smearStands_)
        return few<false, false, true>(inL + n, inR + n, outL + n, outR + n, frames - n);
    const auto way = moving ? (passing_ ? &Engine::few<true, true> : &Engine::few<true, false>) : (passing_ ? &Engine::few<false, true> : &Engine::few<false, false>);
    (this->*way)(inL + n, inR + n, outL + n, outR + n, frames - n);
}

#if SPIRALS_NEON && ! SPIRALS_ARM_TICKS
// For hosts with separate buffers, test both inputs before clearing
// either output. Preserve signed zero on the normal dry path.
static bool silentBlock(const float* left, const float* right, float* outL, float* outR)
{
    uint32x4_t bits = vdupq_n_u32(0);
    for (int i = 0; i < 64; i += 4)
    {
        const auto l = vreinterpretq_u32_f32(vld1q_f32(left + i));
        const auto r = vreinterpretq_u32_f32(vld1q_f32(right + i));
        bits = vorrq_u32(bits, vorrq_u32(l, r));
    }
    const auto pair = vorr_u32(vget_low_u32(bits), vget_high_u32(bits));
    if (vget_lane_u32(vpmax_u32(pair, pair), 0) != 0)
        return false;
    if (outL != left)
        std::memset(outL, 0, 64 * sizeof(float));
    if (outR != right)
        std::memset(outR, 0, 64 * sizeof(float));
    return true;
}
#endif

void Engine::process(const float* inL, const float* inR, float* outL, float* outR, int frames, Song song)
{
#if SPIRALS_NEON
#if SPIRALS_ARM_TICKS
    using arm::silentBlock;
#endif
    // Leave a non-silent first frame to the regular wake path.
    if (resting_ && frames == 64 && song.perFrame == tempoSeen_ && inL[0] == 0.0f && inR[0] == 0.0f &&
        silentBlock(inL, inR, outL, outR))
        return;
#endif
    const FlushTiny flush;
    if (song.perFrame != tempoSeen_)
    {
        tempoSeen_ = song.perFrame;
        view_.tempo.store(static_cast<float>(song.perFrame * rate_ * 60.0), std::memory_order_relaxed);
    }
    int n = 0;
    while (n < frames)
    {
        if (resting_)
        {
            // Sleep until there is something to repeat.
            updateMix();
            const float dry = dryAim_;
            const F4 dry4 = all(dry);
            // Check a whole tick before reducing to a scalar. If anything wakes the
            // effect, the smaller loops below still find the very first audible frame.
            for (; n + kTick <= frames; n += kTick)
            {
                F4 l[kTick / 4], r[kTick / 4], peak = all(0.0f);
                for (int i = 0; i < kTick / 4; ++i)
                {
                    l[i] = load4(inL + n + 4 * i);
                    r[i] = load4(inR + n + 4 * i);
                    peak = higher(peak, higher(size(l[i]), size(r[i])));
                }
                if (! (highest(peak) <= kQuiet))
                    break;
                for (int i = 0; i < kTick / 4; ++i)
                {
                    store4(outL + n + 4 * i, l[i] * dry4);
                    store4(outR + n + 4 * i, r[i] * dry4);
                }
            }
            for (; n + 4 <= frames; n += 4)
            {
                const F4 l = load4(inL + n), r = load4(inR + n);
                if (! (highest(higher(size(l), size(r))) <= kQuiet))
                    break;
                store4(outL + n, l * dry4);
                store4(outR + n, r * dry4);
            }
            for (; n < frames && absolute(inL[n]) <= kQuiet && absolute(inR[n]) <= kQuiet; ++n)
            {
                const float l = inL[n] * dry, r = inR[n] * dry;
                outL[n] = l;
                outR[n] = r;
            }
            if (n == frames)
                break;
            begin();
        }
        if (at_ == 0)
        {
            Song here = song;
            here.beat += n * song.perFrame;
            // The initial partial tick, if any, ends before frame kTick.
            if (! tick(here, n < kTick))
                continue;
        }
        const int count = std::min(kTick - at_, frames - n);
        if (watching_)
            hearInput(inL + n, inR + n, count);
        run(inL + n, inR + n, outL + n, outR + n, count);
        n += count;
        at_ %= kTick;
    }
    view_.level.store(resting_ ? 0.0f : wetPeak_, std::memory_order_relaxed);
    wetPeak_ = 0.0f;
}

} // namespace spirals
