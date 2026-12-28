// SPDX-License-Identifier: MIT
//
// The CLAP plumbing, from the sp16plugins template: the clap_plugin_t itself, parameters (clap.params), the six encoders
// (clap.remote-controls), the audio ports (clap.audio-ports) and the saved state (clap.state). The plug-in derives from
// PluginBase, describes its parameters in a table and writes its sound in onProcess(). Added here: data of any size
// after the parameters in the saved state, and the host's sides of clap.state and clap.remote-controls.
//
// Threads, as CLAP and SPEC 10 (Threads and lifecycle) have them: [main] is the host's main thread, [audio] its
// audio thread. Code marked [audio] never allocates, locks, waits or touches files.
//
// Parameter values live in one atomic per parameter, the single place everyone reads them:
//   - the host's edits arrive on the audio thread (PARAM_VALUE events, or flush) and are stored there;
//   - the plug-in's own edits (its screen, a state or preset load) are stored on the main thread, picked up by the
//     audio thread at the start of the next block, and, for the screen's edits, reported to the host as output
//     events so it can record them.
#pragma once

#include <clap/clap.h>
#include <sixteen/screen.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace spirals
{

// One parameter, as the host sees it. Projects and presets store the id: never change or reuse one.
struct ParamInfo
{
    clap_id id;
    const char* name;
    double min, max, def;
    uint32_t flags;                                         // CLAP_PARAM_IS_AUTOMATABLE, CLAP_PARAM_IS_STEPPED, ...
    void (*toText)(double value, char* out, uint32_t size); // how the host shows a value; null: a plain number
    bool (*fromText)(const char* text, double* value);      // what the user typed; null: a plain number
};

// One remote-controls page: up to eight parameter ids (CLAP_INVALID_ID for an empty slot). Slots 1 to 6 are the six
// encoders of the unit; hosts MAY put 7 and 8 under SHIFT (SPEC 6, Parameters and the encoders).
struct RemotePage
{
    const char* name;
    clap_id params[CLAP_REMOTE_CONTROLS_COUNT];
};

struct PluginDef
{
    const clap_plugin_descriptor_t* descriptor;
    const ParamInfo* params;
    uint32_t paramCount;
    const RemotePage* pages;
    uint32_t pageCount;
    bool effect;          // true: a main stereo input as well as the main stereo output (SPEC 3, Audio)
    uint8_t stateVersion; // the first byte of the saved state; raise it when the meaning of a saved value changes
};

constexpr uint32_t kMaxParams = 48;
constexpr uint32_t kMaxFrames = 64; // the largest block: hosts call activate(rate, 1, 64) (SPEC 3, Audio)

// The number of parameters in a table, for PluginDef::paramCount; a table larger than kMaxParams does not compile.
template <uint32_t N> constexpr uint32_t paramCountOf(const ParamInfo (&)[N])
{
    static_assert(N <= kMaxParams, "raise kMaxParams in plugin_base.h");
    return N;
}

// Lock-free on the unit (ARMv7-A has 64-bit exclusive loads and stores) and on desktop CPUs. If this ever fails,
// store floats instead: a lock here would make the audio thread wait for the main thread.
static_assert(std::atomic<double>::is_always_lock_free, "parameter values must be lock-free atomics");

class PluginBase
{
  public:
    PluginBase(const clap_host_t* host, const PluginDef& def);
    virtual ~PluginBase() = default;
    const clap_plugin_t* clapPlugin() const { return &plugin_; }
    static PluginBase* from(const void* p)
    {
        return static_cast<PluginBase*>(static_cast<const clap_plugin_t*>(p)->plugin_data);
    }

    // Parameters by index into the table. Any thread.
    double value(uint32_t index) const { return values_[index].load(std::memory_order_relaxed); }
    const ParamInfo& param(uint32_t index) const { return def_.params[index]; }
    int indexOf(clap_id id) const;

    // An edit made on the plug-in's own screen [main]. Wrap a drag in begin ... end so the host records one gesture.
    enum class Gesture
    {
        None,   // update an open drag
        Begin,
        End,
        Single // begin, value and end at once: a button press or a turn of the selector
    };
    void editFromScreen(uint32_t index, double value, Gesture gesture);
    // Close without changing the value, e.g. when the screen closes. A load that ends a drag is no edit.
    void endScreenGesture(uint32_t index, bool edited = true);

    // Ask the host to call the screen's render soon (any thread). Coalesced: one request until the next render.
    void screenChanged();
    // render calls this before it reads what it shows [main].
    void screenRendered();
    // Shows a page of encoders on the host's controls [main].
    void suggestPage(uint32_t page);
    // Something that the state holds beside the parameters changed [main].
    void markDirty();
    // Processing must go on, or start again [any].
    void wake();
    // The texts of the parameters changed, though their values did not [any].
    void textsChanged();

  protected:
    // ---- What a plug-in fills in ----
    virtual bool onActivate(double sampleRate) { return true; }      // [main]
    virtual void onReset() {}                                        // [audio]
    virtual clap_process_status onProcess(const clap_process_t* p) = 0; // [audio]
    virtual const void* onExtension(const char* id) { return nullptr; }
    // How the host shows a value, and what the user typed. A plug-in whose texts depend on other parameters overrides them.
    // [main]
    virtual void valueText(uint32_t index, double value, char* out, uint32_t size) const;
    virtual bool textValue(uint32_t index, const char* text, double* value) const;
    // A parameter's value changed (from the host or the main thread). [audio], or [main] while not active.
    virtual void onParamChanged(uint32_t index, double value) {}
    // What the saved state holds after the parameters. readMore only checks and keeps it, and refuses damaged data by
    // returning false; after the parameters have been set, applyMore puts it to use. [main]
    virtual bool writeMore(const clap_ostream_t* stream) { return true; }
    virtual bool readMore(const uint8_t* data, size_t size, const double* values) { return size == 0; }
    virtual void applyMore() {}
    static constexpr size_t kLargestState = 24u << 20;
    static bool writeAll(const clap_ostream_t* stream, const void* data, size_t size);

    // ---- Helpers for onProcess ----
    // Handles a CLAP_EVENT_PARAM_VALUE (returns true); any other event returns false. [audio]
    bool paramEvent(const clap_event_header_t* e);
    // Runs render(from, to) for each stretch of frames between events and handle(event) for each event at its frame,
    // in time order. This is how a plug-in times everything by frames rather than by blocks. [audio]
    template <class Render, class Handle> static void slices(const clap_process_t* p, Render&& render, Handle&& handle);

    // Sets every parameter at once, e.g. from a bundled preset [main]. Values are clamped to their ranges.
    void setAllFromMain(const double* values);

    const clap_host_t* host_;
    const clap_host_params_t* hostParams_ = nullptr;
    const clap_host_preset_load_t* hostPresetLoad_ = nullptr;
    const sixteen_host_screen_t* hostScreen_ = nullptr;
    const clap_host_state_t* hostState_ = nullptr;
    const clap_host_remote_controls_t* hostPages_ = nullptr;
    double sampleRate_ = 44100;
    bool active_ = false; // between activate and deactivate [main]

  private:
    void syncParams();                                    // [audio] picks up values the main thread set
    bool sendScreenEdits(const clap_input_events_t* in, const clap_output_events_t* out);
    void requestScreenFlush(); // [main]
    void setFromHost(uint32_t index, double value);
    double clamp(uint32_t index, double value, bool fromHost = false) const;
    bool saveState(const clap_ostream_t* stream);
    bool loadState(const clap_istream_t* stream);

    // The screen's edits on their way to the host: a single-producer (main), single-consumer (audio) ring, one slot
    // per output event, so a drain that stops part-way resumes exactly where the host stopped accepting events.
    struct ScreenEdit
    {
        double value;
        uint32_t index;
        uint16_t type;
        uint32_t loadGeneration;
        uint32_t hostRevision;
    };
    static constexpr uint32_t kQueueSize = 512;
    ScreenEdit queue_[kQueueSize];
    std::atomic<uint32_t> queueWrite_{0}, queueRead_{0};
    std::atomic<uint32_t> loadGeneration_{0};
    std::atomic<uint32_t> hostRevision_[kMaxParams]{};
    bool screenGestureOpen_[kMaxParams]{}; // [main] each open drag reserves two slots for its final value and END
    uint32_t reservedSlots_ = 0;         // [main]
    bool sentBegin_[kMaxParams]{};        // [consumer] gestures for which the host accepted BEGIN

    const PluginDef& def_;
    std::atomic<double> values_[kMaxParams];
    double applied_[kMaxParams]; // what the audio side has seen; [audio] (or [main] while not active)
    std::atomic<uint32_t> mainEdits_{0}; // counts up after the main thread has stored values
    uint32_t seenEdits_ = 0;             // the count at the last look [audio]
    std::atomic<bool> redrawAsked_{false}, textsAsked_{false};
    clap_plugin_t plugin_;

    friend struct Glue;
};

inline int PluginBase::indexOf(clap_id id) const
{
    // Spirals assigns ids in order, starting at one. Keep the search for
    // non-contiguous ids and check the candidate before using it.
    if (id - 1 < def_.paramCount && def_.params[id - 1].id == id)
        return static_cast<int>(id - 1);
    for (uint32_t i = 0; i < def_.paramCount; ++i)
        if (def_.params[i].id == id)
            return static_cast<int>(i);
    return -1;
}

inline double PluginBase::clamp(uint32_t index, double v, bool fromHost) const
{
    const ParamInfo& p = def_.params[index];
    if (! std::isfinite(v))
        return p.def;
    v = std::min(p.max, std::max(p.min, v));
    // CLAP events truncate stepped values. The panel snaps to the nearest choice.
    if (p.flags & CLAP_PARAM_IS_STEPPED)
        return fromHost ? std::trunc(v) : std::round(v);
    return v;
}

inline void PluginBase::setFromHost(uint32_t index, double v)
{
    v = clamp(index, v, true);
    hostRevision_[index].fetch_add(1, std::memory_order_relaxed);
    values_[index].store(v, std::memory_order_relaxed);
    if (applied_[index] != v)
    {
        applied_[index] = v;
        onParamChanged(index, v);
    }
}

inline bool PluginBase::paramEvent(const clap_event_header_t* e)
{
    if (e->space_id != CLAP_CORE_EVENT_SPACE_ID || e->type != CLAP_EVENT_PARAM_VALUE)
        return false;
    const auto* ev = reinterpret_cast<const clap_event_param_value_t*>(e);
    // A value with a note id, key or channel would be per-note automation; these parameters have none (no
    // CLAP_PARAM_IS_AUTOMATABLE_PER_* flag), so every value applies to the whole plug-in.
    const int i = indexOf(ev->param_id);
    if (i >= 0)
        setFromHost(static_cast<uint32_t>(i), ev->value);
    return true;
}

template <class Render, class Handle> void PluginBase::slices(const clap_process_t* p, Render&& render, Handle&& handle)
{
    const uint32_t frames = p->frames_count;
    const uint32_t count = p->in_events ? p->in_events->size(p->in_events) : 0;
    uint32_t frame = 0, next = 0;
    for (;;)
    {
        // Every event due at this frame (or, at the end of the block, any left over).
        while (next < count)
        {
            const clap_event_header_t* e = p->in_events->get(p->in_events, next);
            if (e->time > frame && frame < frames)
                break;
            handle(e);
            ++next;
        }
        if (frame >= frames)
            return;
        uint32_t end = frames;
        if (next < count)
            end = std::min(end, p->in_events->get(p->in_events, next)->time);
        render(frame, end);
        frame = end;
    }
}

} // namespace spirals
