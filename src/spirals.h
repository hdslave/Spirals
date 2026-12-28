// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
//
// The plug-in: hands the host's audio, notes, tempo and parameters to the engine.
#pragma once

#include "dsp/engine.h"
#include "params.h"
#include "plugin_base.h"
#include "screen.h"

#include <atomic>

namespace spirals
{

class Spirals final : public PluginBase
{
public:
    explicit Spirals(const clap_host_t* host);

    // --- [main] for the panel ---
    const Engine::View& view() const { return engine_.view(); }
    SpiralsScreen& screen() { return screen_; }
    void screenOpen(bool open);
    bool loadPreset(const char* key);
    void valueText(uint32_t index, double value, char* out, uint32_t size) const override;
    bool textValue(uint32_t index, const char* text, double* value) const override;

    static const clap_plugin_note_ports_t kNotePorts;
    static const clap_plugin_tail_t kTail;
    static const clap_plugin_preset_load_t kPresetLoad;

protected:
    bool onActivate(double sampleRate) override;
    void onStateVersion(uint8_t version) override { engine_.useOriginalSmear(version == 1); }
    void onReset() override;
    clap_process_status onProcess(const clap_process_t* p) override;
    const void* onExtension(const char* id) override;
    void onParamChanged(uint32_t index, double value) override;

private:
    void apply(uint32_t index, double value);
    bool on(Param p) const { return value(p) > 0.5; }
    int choice(Param p) const { return static_cast<int>(value(p) + 0.5); }

    bool noteEvent(const clap_event_header_t* event);
    Engine engine_;
    bool ready_ = false; // [main] the engine has its memory
    double readyRate_ = 0.0;
    std::atomic<uint32_t> tail_{0};
    const clap_host_tail_t* hostTail_ = nullptr;
    SpiralsScreen screen_{*this};
    std::atomic<bool> screenOpen_{false};
    bool tailMoved_ = false;                 // [audio]
    double perFrame_ = 0.0;                  // [audio] the tempo, in beats
    uint32_t sinceDrawn_ = 0, stillFor_ = 0; // [audio]

    // Newest held key wins. Keep note ids so two presses of the same key can end independently.
    struct Held
    {
        int32_t id;
        int16_t channel, key;
    };
    static constexpr int kHeld = 128;
    Held held_[kHeld];
    int heldCount_ = 0; // [audio]
};

} // namespace spirals
