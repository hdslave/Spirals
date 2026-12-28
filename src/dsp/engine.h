// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
//
// The sound. In each frame, for the left and the right channel together:
//
//   input + feedback -> DELAY -> SMEAR -> HIGH-PASS, LOW-PASS -> FREQUENCY SHIFTER -> CROSS -> feedback, and out by MIX
//
// So every repeat is smeared, filtered and shifted once more than the one before it.
//
// What the controls and the LFO ask for is worked out every 16 frames, counted from the moment the sound started, and
// moves in straight lines (the delay time in curves) in between. How the host cuts time into blocks changes nothing.
#pragma once

#include "laws.h"
#include "simd.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace spirals
{

constexpr int kTick = 16;

struct Controls
{
    int range = kFine;
    float shift = 0.0f; // -1 .. 1
    bool antiReflect = false;
    float phase = 0.0f;    // turns, -0.5 .. 0.5
    float sideband = 1.0f; // -1 down .. 0 both .. 1 up
    float delay = 0.5f;
    bool delaySync = true;
    float feedback = 0.0f;
    bool cross = false;
    float highPass = 0.0f, lowPass = 1.0f;
    float smear = 0.0f;
    float mix = 0.5f;
    int shape = kSine;
    float rate = 0.0f;
    bool lfoSync = false;
    float amount = 0.0f; // -1 .. 1
    bool stereo = false;
    int target = kToShift;
};

struct Song
{
    double beat = 0.0, perFrame = 2.0 / 44100.0;
    bool playing = false;
};

class Engine
{
public:
    Controls controls;

    bool init(double sampleRate); // [main] takes the memory
    void reset();                 // [audio] silence, as after init
    // Any number of frames. The outputs may be the inputs.
    void process(const float* inL, const float* inR, float* outL, float* outR, int frames, Song song);
    void noteOn(int key)
    {
        note_ = static_cast<float>(key);
        view_.note.store(note_, std::memory_order_relaxed);
        shiftStands_ = false;
    }
    // Nothing sounds, and nothing will until there is an input.
    bool resting() const { return resting_; }
    uint32_t tail() const; // frames until the repeats are gone, or UINT32_MAX

    // What the panel shows. [audio] writes, [main] reads.
    struct View
    {
        std::atomic<float> lfo{0.0f};     // -1 .. 1
        std::atomic<float> level{0.0f};  // the loudest wet sample of the last blocks
        std::atomic<float> seconds{0.0f}; // from one repeat to the next
        std::atomic<uint32_t> turn{0};   // where the shifter is, a turn is 2^32
        std::atomic<float> tempo{120.0f};
        std::atomic<float> hertz{0.0f};  // the shift, with the LFO
        std::atomic<float> note{static_cast<float>(kFirstNote)};
    };
    const View& view() const { return view_; }

    static constexpr int kSections = 6, kStages = 6;

private:
    // A value that follows its control: `now` in this frame, `step` more in the next.
    struct Glide
    {
        float now = 0.0f, step = 0.0f, end = 0.0f;
        void jump(float x) { now = end = x, step = 0.0f; }
        void to(float x);
        bool stands() const { return step == 0.0f && now == end; }
        bool stands(float aim) const { return stands() && end == aim; }
    };
    // Two all-pass chains whose outputs are a quarter turn apart.
    struct Quarter
    {
        float past[2][kSections + 1][4]; // for each chain, the last two frames before, between and behind its sections
    };
    struct Place;
    struct Stage;
    struct Svf // one channel's coefficients
    {
        float keep, in, through;
    };

    void begin();
    bool tick(const Song& song, bool first);
    void moveLfo(const Song& song, bool now);
    void wave();
    void updateMix();
    void moveLevels(bool now);
    void moveShift(const Song& song, bool now);
    void moveFilters(bool now);
    void moveDelay(const Song& song, bool now);
    void moveSmear(bool now);
    void clearAhead();
    void oscillate();
    void watchEdges();
    void moveEdges();
    void watchDelay();
    void hearInput(const float* left, const float* right, int count);
    template <int Frames> float turned(float* x, int count);
    void run(const float* inL, const float* inR, float* outL, float* outR, int frames);
    template <int Frames> void pass(const float* inL, const float* inR, float* outL, float* outR, int count);
    template <bool Moving, bool Passing, bool OneFrame = false> void few(const float* inL, const float* inR, float* outL, float* outR, int frames);
    template <int Frames> void read(float* out, int count) const;
    template <bool Moving, int Frames> void smear(const float* in, float* out, int count);
    template <bool Moving, int Frames> void filter(const float* in, float* out, int count);
    template <int Frames> static void quarter(Quarter& q, const float* a, const float* b, float* outA, float* outB, int count);
    template <bool Moving, bool Upper, int Frames> float shift(float* x, int count);
    template <bool Moving, int Frames> void finish(const float* inL, const float* inR, float* x, float* outL, float* outR, float loudest, int count);
    static void ramp(float (&r)[8], bool moving, const Glide& g);
    static float random(int32_t step);
    static Svf svf(float g);

    double rate_ = 0.0;
    float shiftScale_ = 0.0f, shiftLimit_ = 0.0f;
    float filterScale_ = 0.0f, filterFloor_ = 0.0f, filterKnee_ = 0.0f, filterTop_ = 0.0f;
    float follow_ = 0.0f, followFast_ = 0.0f, followLock_ = 0.0f, followTime_ = 0.0f, followLength_ = 0.0f; // for each tick
    View view_;

    // The delay line: left and right after each other, and the first frames once more behind the end.
    std::unique_ptr<float[]> memory_;
    size_t total_ = 0;
    float* line_ = nullptr;
    int size_ = 0, write_ = 0;
    int filled_ = 0; // frames already initialized for this sound
    bool firstLine_ = true, firstSmear_ = true;
    const float (*kernels_)[129][32] = nullptr;

    // The smear: a ring like that for each stage and channel.
    float* smear_[kStages][2] = {};
    int smearMask_ = 0, smearSize_ = 0, smearWrite_ = 0, smearFilled_ = 0;
    float lengthEnd_[kStages][2] = {}, lengthAim_[kStages][2] = {};
    int32_t backAt_[kStages][2] = {}, backStep_[kStages][2] = {}; // how far back each reads, in frames times 65536
    bool longTaps_ = false;
    float smearDelay_ = 0.0f; // what all stages delay together
    float smearSeen_ = -1.0f;
    bool smearing_ = false, smearSteady_ = false, smearShort_[kStages] = {}; // which stages go frame by frame

    alignas(16) Quarter shifter_ = {}, cleaner_ = {};
    bool cleaning_ = false;
    float high_[2][2] = {}, low_[2][2] = {}; // the filters' two memories, for both channels
    float direct_[2] = {}, directStep_ = 0.0f; // what stands still in the output
    float back_[4] = {};    // the feedback of the last frame, twice

    // Every tick
    int at_ = 0;        // the frame in the tick
    bool fresh_ = true; // the first tick: everything starts where its control stands
    Controls seen_;     // in the last tick, and the tempo
    double perFrame_ = 0.0;
    bool levelsStand_ = false, shiftStands_ = false, filtersStand_ = false, smearStands_ = false, delayStands_ = false;
    float levelEnd_[4]{}; // feedback, dry, wet, sideband
    Glide cross_, clean_, straight_, smearMix_, smearGain_;
    Svf highCoef_{}, lowCoef_[2]{};
    float open_[2]{};
    F4 filterEnd_[4]{};
    alignas(16) float filterRamp_[3][8] = {}, openRamp_[8] = {}, sideRamp_[8] = {}, cleanRamp_[8] = {}, crossRamp_[8] = {}, feedbackRamp_[8] = {};
    alignas(16) float dryRamp_[8] = {}, wetRamp_[8] = {}, smearGainRamp_[8] = {}, smearMixRamp_[8] = {}, straightRamp_[8] = {};
    float feedbackMost_ = 0.0f;
    bool filtersMove_ = false, turnMoves_ = false, levelsMove_ = false, smearMoves_ = false;
    bool passing_ = false, joining_ = false; // the shifter has nothing to do; it is about to, or has just finished
    int warm_ = 0; // ticks since the shifter was called for
    float grown_[2] = {}, share_ = 0.0f; // what can have grown near 0 Hz and near half the sample rate; repeats in 64 frames
    bool risky_ = false, closed_[2] = {}, edgesMoving_ = false; // FEEDBACK is high enough for that; the filters close there
    float shut_[2] = {}, lowEdge_ = 0.0f; // how far they have closed; how much of the gain near 0 Hz gets through
    uint32_t ticks_ = 0;
    bool upper_ = false, lowOpen_ = false, crossing_ = false, looping_ = false;
    float highKnob_ = 0.0f, lowKnob_ = 1.0f, highSeen_ = -1.0f, lowSeen_[2] = {-1.0f, -1.0f};
    float mixSeen_ = -1.0f, dryAim_ = 0.0f, wetAim_ = 0.0f;

    double lfoTurns_ = 0.0, lfoOffset_ = 0.0, lfoBeat_ = 0.0;
    int lfoStep_ = -1;
    float rateSeen_ = -1.0f, rateHertz_ = 0.0f, delaySeen_ = -1.0f;
    double freeFrames_ = 0.0;
    bool wasPlaying_ = false, depthStands_ = false;
    float lfoRaw_ = 0.0f, lfoSmooth_ = 0.0f, lfoSum_ = 0.0f;
    float depth_[kTargets] = {};

    float knob_ = 0.0f, pitch_ = 0.0f, note_ = static_cast<float>(kFirstNote), phaseKnob_ = 0.0f, phaseNow_[2] = {};
    uint32_t turn_[2] = {}, phaseTurn_[2] = {}; // the shifter's oscillators, and how much of that is PHASE
    uint32_t advance_[2] = {}, bend_[2] = {}; // the turn in each frame, and how much more it is in the next
    int32_t shift_[2] = {};                    // what of it is the shift, at the end of the tick
    alignas(16) float sine_[2 * kTick] = {}, cosine_[2 * kTick] = {}; // left and right, for the whole tick
    // A stereo shift can use opposite increments. Keep each channel's four-frame rotation.
    float step_[2][2] = {};
    uint32_t stepOf_[2] = {};
    bool stepKnown_[2] = {};
    double tempoSeen_ = 0.0;

    double time_ = 0.0, timeAim_ = 0.0;
    double place_[2][3] = {}; // the last three delay times in frames: the reading place moves on a curve between them
    int base_[2] = {};
    int32_t place24_[2] = {}, step24_[2] = {}, more24_[2] = {}; // from there, in frames times 2^24
    int clearFrom_ = 0, clearUntil_ = 0; // range of reads including the interpolation taps
    int ahead_ = 1; // how many frames can be read before they are written
    int speed_[2] = {}; // which kernel: how fast the place moves
    bool same_ = true, still_ = false; // both channels read at one place; at a whole frame that does not move

    bool resting_ = true;
    int quiet_ = 0;
    float loudest_ = 0.0f, wetPeak_ = 0.0f;
    bool watching_ = false;
    float inputPeak_ = 0.0f, allowance_ = 0.0f, repeatPeak_ = 0.0f, limit_ = 1.0f;
};

} // namespace spirals
