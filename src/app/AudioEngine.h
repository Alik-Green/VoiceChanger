#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

#include "core/InputHealth.h"
#include "core/BufferSizeTuner.h"
#include "core/LatencyBreakdown.h"
#include "core/LevelMeter.h"
#include "core/OverloadPolicy.h"
#include "graph/GraphRuntime.h"
#include "core/SettingsStore.h"
#include "core/DeviceOpenPlanner.h"
#include "core/DeviceProbe.h"
#include "core/LatencyReport.h"
#include "sound/SoundboardEngine.h"
#include "graph/VoiceLibrary.h"
#include "app/MonitorOutput.h"
#include "app/ChannelInput.h"
#include "graph/SharedBlock.h"
#include "core/GlobalHotkeys.h"
#include "core/MicGate.h"

#include <array>
#include <atomic>
#include <functional>
#include <future>
#include <memory>
#include <vector>

namespace vc {

/**
    Owns the AudioDeviceManager and runs the live mic -> output path directly
    inside the device callback (no FIFO, no extra buffering, no resampling, no
    thread hop).

    All public methods are message-thread only, except the AudioIODeviceCallback
    overrides, which JUCE calls on its audio thread.
*/
class AudioEngine final : private juce::AudioIODeviceCallback,
                          private juce::ChangeListener
{
public:
    struct Status
    {
        bool deviceOpen = false;      // verified: opened AND running (not just created)
        juce::String deviceType;      // "Device mode"
        juce::String inputDevice, outputDevice;
        double sampleRate = 0.0;
        int bufferSize = 0;
        LatencyBreakdown latency;     // input/output REPORTED BY THE DRIVER, app = algorithmic
        int xruns = 0;                // since the device was (re)opened
        bool xrunsRecently = false;   // new xruns within the last few seconds
        bool xrunsSupported = true;   // false if the driver can't report them natively
        double cpuLoad = 0.0;         // proportion of the callback period
        OverloadPolicy::State overload = OverloadPolicy::State::ok;   // averaged, with hysteresis
        int mutedBlocks = 0;          // blocks muted by the NaN/Inf fail-safe
        juce::String message;         // last error / tuner state
        int inputChannels = 0;        // channels the callback actually receives
        InputHealth::State inputHealth = InputHealth::State::unknown;

        // Preference vs actual (the preference is never overwritten by a fallback)
        juce::String preferredMode;   // "auto" or a type name
        double preferredRate = 0.0;   // 0 = Auto (device rate)
        double requestedRate = 0.0;   // what the open plan asked for
        bool fallback = false;        // what opened differs from the preference's first choice
        juce::String fallbackReason;  // plain language, incl. JUCE's error strings and the Windows fix
    };

    /** Plain-text report of devices, setup and input health, for bug reports
        ("Copy diagnostics"). Message thread. */
    juce::String getDiagnostics() const;

    /** `graphFileToUse`: where the graph (EQ, mixer, limiter values) persists;
        default = app-data/graph.json. */
    explicit AudioEngine (juce::File graphFileToUse = {});

    /** Test hook: custom settings file and device types (instead of the
        platform's), used by --engine-selftest with simulated devices. */
    using DeviceTypeFactory = std::function<void (juce::OwnedArray<juce::AudioIODeviceType>&)>;
    /** Creates a read-only device probe (may be called on a background thread;
        each call must return a new, independent probe). Default = the platform's. */
    using ProbeFactory = std::function<std::unique_ptr<IDeviceProbe>()>;
    AudioEngine (juce::File graphFileToUse, juce::File settingsFileToUse, DeviceTypeFactory deviceTypes,
                 ProbeFactory probes = {});
    ~AudioEngine() override;

    /** Loads settings and opens the lowest-latency device mode that works. */
    void start();

    /** Call ~30x per second from the UI timer: buffer auto-tuning, xrun tracking. */
    void tick();   // also frees retired graph plans

    Status getStatus() const;

    juce::AudioDeviceManager& getDeviceManager() noexcept { return deviceManager; }

    /** Device changes: each one re-plans and opens the PREFERENCE (probe ->
        Auto rate -> ordered attempts, each verified). If the preferred mode can't
        open, the next one is used for this session only and the reason is
        reported (Status::fallback/fallbackReason, getLatencyReport()). The
        preference is never replaced by what opened. These block the message
        thread while Windows opens the device. */
    void setDeviceType (const juce::String& typeNameOrAuto);   // "auto" = lowest-latency mode that opens
    void setInputDevice (const juce::String& name);
    void setOutputDevice (const juce::String& name);
    /** The user's preference (what the app tries to open). */
    const DeviceSettings& getChosenDevices() const noexcept { return settings; }
    void setSampleRate (double rate);          // 0 = Auto (device rate)
    void setMaxAutoRate (double rate);         // 48000 / 96000 / 192000
    /** Re-probe and reopen the preference now (e.g. after changing the Windows format). */
    void retryPreference();
    /** Everything behind "Why this latency?". Message thread. */
    LatencyReportData getLatencyReport() const;
    /** --diagnostics: loads the saved preference, probes and plans, but opens
        NO stream and writes nothing. Call instead of start(). */
    LatencyReportData diagnoseWithoutOpening();
    void setBufferSize (int samples);   // disables auto-tuning
    /** The size to offer after dropouts / overload: the smallest available
        buffer at least twice the current one (else the next larger), 0 if
        there is none or no device is open. */
    int getLargerBufferSize();
    void setAutoBufferSize (bool shouldAutoTune);
    bool isAutoBufferSize() const noexcept { return settings.autoBufferSize; }

    void setMuted (bool shouldMute);
    bool isMuted() const noexcept { return muted; }

    /** Bypass = every voice effect is skipped (each effect's own on/off state
        is kept and comes back when bypass is turned off). Zero latency. */
    void setBypassed (bool shouldBypass);
    bool isBypassed() const noexcept { return bypassed.load(); }

    /** The voice's effects in order (with live parameter values). Message thread. */
    std::vector<NodeSpec> getVoiceEffects() const;
    /** Chain: the effects in order. Custom graph: every adjustable node in
        signal order (`voice::adjustableNodes`). For read-only listings. */
    std::vector<NodeSpec> getAdjustableNodes() const;
    /** Replaces the voice's effect list. Existing effects (same id) keep their
        instance and state; new ones are prepared before going live. Returns ""
        or an error (the running graph is then unchanged). Message thread. */
    juce::String setVoiceEffects (const std::vector<NodeSpec>& effects);

    /** The whole running graph (live values) of the channel being edited
        (getEditChannel()). Message thread. */
    NodeGraph getGraphSnapshot() const { return editRt().snapshotGraph(); }
    /** Runs any graph the rules allow (Graph editor, graph voices). Nodes with
        the same id and type keep their instance and state; the swap is faded.
        Rejected graphs (GraphRules errors) leave the running voice unchanged
        and return the reason. A graph that is a plain chain switches the app
        back to chain mode (the Voice view edits it again). Message thread. */
    juce::String setCustomGraph (const NodeGraph& g);
    /** Applies a saved graph voice: as setCustomGraph, but the live values of
        the fixed nodes (mixer faders, limiter) are kept, like setVoiceEffects. */
    juce::String setGraphVoice (const NodeGraph& g);
    /** True while the running graph isn't a simple chain (the Voice view then
        shows "custom graph" and editing happens in the Graph workspace). */
    bool isCustomGraph() const noexcept { return editChannel().custom; }
    /** Set at launch when the saved voice couldn't be used and the fail-safe
        graph (mic disconnected) runs instead; "" otherwise. Cleared when the
        user applies a voice. */
    const juce::String& getGraphProblem() const noexcept { return graphProblem; }

    StereoLevelMeter& getInputMeter() noexcept { return inputMeter; }
    StereoLevelMeter& getOutputMeter() noexcept { return outputMeter; }
    /** Pads, decoding and playback (message thread, except its render()). */
    SoundboardEngine& getSoundboard() noexcept { return soundboard; }
    /** My Library: starter presets + the user's saved voices (message thread). */
    VoiceLibrary& getLibrary() noexcept { return library; }
    /** Soundboard bus meter. */
    StereoLevelMeter& getSoundboardMeter() noexcept { return soundboard.getMeter(); }

    /** Optional monitor output (hear yourself on a second device). The
        preference is persisted; what happens to the device never changes it. */
    void setMonitorSettings (const MonitorSettings& s);
    const MonitorSettings& getMonitorSettings() const noexcept { return monitor->getPreference(); }
    MonitorOutput::Status getMonitorStatus() const { return monitor->getStatus(); }
    juce::StringArray getMonitorDevices() { return monitor->getAvailableDevices(); }
    juce::String monitorSummary() const;
    /** Screenshots: show a monitor preference + status without opening or saving anything. */
    /** Screenshots only (no device running): processes one silent block so the
        plan swap completes and per-connection alignment is published. */
    void renderPreviewBlock();
    void setPreviewMonitor (const MonitorSettings& s, std::optional<MonitorOutput::Status> status)
    {
        monitor->setPreference (s);
        monitor->setPreviewStatus (std::move (status));
    }

    //--- Global hotkeys (Settings > Hotkeys, Windows) -------------------------
    /** Test / screenshot hook: replaces the hotkey backend (default: the
        platform's) and re-applies the current hotkeys. Message thread. */
    void setHotkeyBackend (std::unique_ptr<IHotkeyBackend> backend);
    const hotkeys::Settings& getHotkeySettings() const noexcept { return hotkeyManager->getSettings(); }
    /** Applies at once; persisted in settings.json (schema v7) once started. */
    void setHotkeySettings (const hotkeys::Settings& s);
    std::vector<GlobalHotkeys::Status> getHotkeyStatus() const { return hotkeyManager->getStatus(); }
    GlobalHotkeys& getHotkeys() noexcept { return *hotkeyManager; }
    /** While the key-capture field listens: every hotkey is released. */
    void pauseHotkeys (bool pause) { hotkeyManager->setPaused (pause); }
    /** Push-to-talk is set up: the mic is sent only while its key is held. */
    bool isPushToTalk() const { return hotkeyManager->hasTalkKey(); }
    /** The push-to-talk / push-to-mute gate lets the mic through right now. */
    bool isMicGateOpen() const { return micGate.isOpen(); }
    /** Runs a hotkey action as if pressed (message thread); returns a short
        description of what happened ("Voice: Deep Voice"). */
    juce::String runHotkeyAction (const hotkeys::Binding& b);
    /** After a hotkey action ran (message thread): refresh the UI, show `what`. */
    std::function<void (const hotkeys::Binding&, const juce::String& what)> onHotkeyAction;
    /** After graph trigger actions ran (D23, message thread, at most once per
        tick): `what` describes the last one ("Sound: Airhorn", or a Notify
        message). */
    std::function<void (const juce::String& what)> onTriggerAction;
    /** Runs one trigger action now (tick() does this for the graph's queue). */
    juce::String runTriggerAction (const AppAction& a);
    /** Actions the graph sent but the queue couldn't hold (diagnostics). */
    int getDroppedTriggerActions() const noexcept { return actionQueue.getDropped(); }

    /** The live voice differs from the active My Library voice (or isn't saved). */
    bool isVoiceModified() const;
    /** Applies a My Library voice without asking. Unsaved changes to the live
        voice are first kept as a new voice "<name> (unsaved)" (its name in
        `keptAs`), so a hotkey never loses work. Returns "" or an error. */
    juce::String applyLibraryVoice (const std::string& id, juce::String* keptAs = nullptr);

    /** UI preferences live in the same settings.json (schema v2). */
    UiSettings getUiSettings() const { return store.loadUiSettings(); }
    void setUiSettings (const UiSettings& ui) { store.saveUiSettings (ui); }

    /** The live node graph of the channel being edited (message thread). Node
        parameters are atomics and may be changed directly from the UI. */
    GraphRuntime& getGraph() noexcept { return editRt(); }
    /** The main output channel's graph (out_1), whatever is being edited. */
    GraphRuntime& getMainGraph() noexcept { return graph; }

    //--- Channels (D30) --------------------------------------------------------
    /** Every input channel and every output channel has its own graph.
        in_1 = the main input (the microphone chosen in Settings > Audio), its
        graph cleans it up before every output graph hears it; out_1 = the main
        output (the voice). Extra channels (up to kMaxChannels per direction)
        have their own device on its own clock, bridged to the main device with
        drift compensation (like the monitor). An output graph hears in_1
        through its Microphone node; a Microphone node set to another input
        channel hears that one instead. The graph editor, the Voice view and
        My Library work on the channel being edited (setEditChannel). */
    static constexpr int kMaxChannels = InputChannelTable::kMaxChannels;
    struct ChannelInfo
    {
        std::string id;           // "in_1".."in_8", "out_1".."out_8"
        juce::String name;
        bool input = false;
        bool main = false;        // in_1 / out_1: the devices chosen in Settings > Audio
        juce::String device;      // extra channels: their own device ("" = not chosen)
        juce::String status;      // plain-language device state
        bool running = false;     // its device delivers audio
        bool custom = false;      // its graph isn't a plain voice chain
        int latencySamples = 0;   // its graph's latency
        double bridgeMs = 0.0;    // extra channels: the clock bridge's latency
        std::string graphId;      // the My Library graph it runs (D31; "" = an unsaved graph)
        juce::String graphName;   // its name ("" when unsaved or deleted)
        std::vector<std::string> sends;   // input channels: output channels it is mixed into
        bool master = false;      // the Master channel (D35): apps that aren't on another channel
        float gainDb = 0.0f;      // channel volume, after its graph
        bool muted = false;       // in_1: the mic mute (setMuted); others: the channel is silent
    };
    std::vector<ChannelInfo> getChannels() const;
    const std::string& getEditChannel() const noexcept { return editId; }
    juce::String getChannelName (const std::string& id) const;
    /** Switches what getGraph(), the graph calls above and My Library act on. */
    bool setEditChannel (const std::string& id);
    /** Adds a channel (a pass-through input graph, or the default voice for an
        output) and returns its id, or "" (all slots used). */
    std::string addChannel (bool input, const juce::String& name);
    /** in_1 and out_1 can't be removed. */
    bool removeChannel (const std::string& id);
    bool renameChannel (const std::string& id, const juce::String& name);
    bool setChannelDevice (const std::string& id, const juce::String& device);
    juce::StringArray getChannelDevices (bool input);
    /** Changes whenever channels are added, removed, renamed or rewired. */
    std::uint64_t getChannelsChangeCounter() const noexcept { return channelsChange; }

    /** Input channels (D32): mix this input channel's processed audio into an
        output channel, after that output's graph (like SteelSeries Sonar mixes
        its Game / Chat / Media channels into your headphones and stream). The
        main microphone is normally heard through the Microphone node instead. */
    bool setChannelSend (const std::string& inputId, const std::string& outputId, bool on);
    /** Channel volume (-60..+12 dB, after the graph; persisted in channels.json). */
    bool setChannelGain (const std::string& id, float db);
    /** in_1: the mic mute (= setMuted). Other channels: silence the channel. */
    bool setChannelMute (const std::string& id, bool mute);
    /** The channel's level after its volume (audio thread writes, UI reads). */
    StereoLevelMeter* getChannelMeter (const std::string& id);

    //--- Apps on channels and the Master channel (D35) --------------------------
    /** Like SteelSeries Sonar, every app plays through a channel. Sonar does it
        with its own virtual sound cards; without a driver, an app on a channel
        is RECORDED (WASAPI process loopback, Windows 10 2004+) into that
        channel's graph input and muted in Windows, so it is only heard through
        the channel. Apps that aren't on a channel belong to Master: they play
        normally through Windows, unless "Take over all audio"
        is on; then Master records them too and plays them on its
        own device (its graph, volume and meter apply to them).
        An app on a channel can also stay on Master ("also play normally"):
        it then isn't muted (or, with take over, goes to Master too). */
    static constexpr const char* masterId = "master";
    struct AppInfo
    {
        juce::String exe, name;
        std::string channel;      // "" = Master
        bool alsoMaster = false;
        bool playing = false;     // has an audio session right now
        bool captured = false;    // recorded into a channel right now
        juce::String status;      // capture state ("" = fine)
    };
    /** Apps playing now plus every app that is on a channel. */
    std::vector<AppInfo> getApps() const;
    /** Puts an app on a channel ("" or masterId = back to Master). */
    bool assignApp (const juce::String& exe, const std::string& channelId);
    bool setAppAlsoMaster (const juce::String& exe, bool also);
    void setTakeOver (bool on);
    bool isTakeOver() const noexcept { return takeOver; }
    /** Re-reads the playing apps now (the engine does it every 2 s in tick()). */
    void rescanApps();
    std::uint64_t getAppsChangeCounter() const noexcept { return appsChange; }

    //--- Graphs (D31) -----------------------------------------------------------
    /** Graphs are standalone documents in My Library; every channel RUNS one.
        Editing a graph changes it everywhere it runs, and every edit is saved
        into My Library automatically (within a second, and at once before
        switching graph or channel). Starter graphs are read-only templates:
        the first edit saves a copy ("My <name>") and the channel switches to
        it. A graph that runs on no channel is edited offline (not heard). */
    std::string getEditGraph() const { return editChannel().libraryVoice; }
    /** Edits a My Library graph: live on a channel that runs it (the channel
        being edited if it does), else offline. Returns "" or an error. */
    juce::String editGraph (const std::string& graphId);
    /** True while the edited graph runs on no channel (edits aren't heard). */
    bool isEditingOffline() const noexcept { return editId == scratchId; }
    /** The channel whose graph is being edited ("" when offline). */
    std::string getEditChannelOrEmpty() const { return editId == scratchId ? std::string() : editId; }
    std::vector<std::string> getChannelsUsing (const std::string& graphId) const;
    /** Runs a My Library graph on a channel (keeps its mixer / limiter values). */
    juce::String assignGraph (const std::string& channelId, const std::string& graphId);
    /** Saves the edited graph now (autosave does it within a second). Returns
        the id it is stored under (a starter or unsaved graph becomes a new
        user graph), "" if there is nothing to save. */
    std::string saveEditedGraph();
    /** "Save as": a copy of the edited graph under a new name; the editor and
        the channel being edited switch to the copy. Returns its id or "". */
    std::string saveEditedGraphAs (const juce::String& name);
    /** A new user graph (New, Import, templates) that is then edited. */
    std::string createGraph (const juce::String& name, const NodeGraph& g);
    /** The last thing autosave did that the user should know about
        ("Saved your changes as My Deep Voice"), with a counter. */
    const juce::String& getAutosaveNote() const noexcept { return autosaveNote; }
    int getAutosaveNoteCount() const noexcept { return autosaveNotes; }

    const juce::String& getPowerThrottlingStatus() const noexcept { return powerStatus; }
    void setPowerThrottlingStatus (juce::String s) { powerStatus = std::move (s); }

    /** True on first launch when no virtual cable was found and the mic was
        muted to avoid speaker feedback. */
    bool wasAutoMutedForFeedback() const noexcept { return autoMutedForFeedback; }

    /** UI timer duration (ms), for the diagnostics' "UI thread" line. */
    void noteUiFrame (double ms) noexcept;
    /** Duration of the last tick() (the UI frame subtracts it: tick time is reported separately). */
    double getLastTickMs() const noexcept { return lastTickMs; }

private:
    // juce::AudioIODeviceCallback (audio thread)
    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputChannels,
                                           float* const* outputChannelData, int numOutputChannels,
                                           int numSamples,
                                           const juce::AudioIODeviceCallbackContext& context) override;
    void audioDeviceAboutToStart (juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;

    // juce::ChangeListener (message thread)
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    juce::AudioIODeviceType* findType (const juce::String& name);

    struct Choice
    {
        juce::String type, input, output;
        bool inputMissing = false, outputMissing = false;   // saved device not connected: substituted
    };
    /** The saved choice for `typeName`, with missing/unplugged devices replaced
        by sensible defaults (real mic, virtual cable or default output). */
    Choice resolveChoice (const juce::String& typeName);
    /** Probes, plans and opens the preference (see setDeviceType). Never
        modifies `settings`. Returns "" or the error. */
    juce::String openPreference (const juce::String& reason);
    Choice planPreference();   // resolve devices + probe + plan (no open)
    std::vector<std::string> availableTypeNames();
    juce::String deviceListKey();
    /** Closes whatever is open and opens exactly this pair with explicit channel
        masks (never JUCE's remembered state), then verifies it really runs. */
    juce::String openExactly (const juce::String& type, const juce::String& input, const juce::String& output,
                              double rate, int bufferSize, const juce::String& reason);
    juce::String verifyRunning (bool wantInput, bool wantOutput) const;
    bool isDeviceRunning() const;
    /** Rate/buffer change on the running device; restores the previous setup on failure. */
    juce::String changeLiveSetup (double rate, int bufferSize);
    void watchdog (double now);
    void logOpen (const juce::String& what, const juce::String& result, double ms);
    void applySmallestBufferAndStartTuner();
    void restartTuner();
    void savePreference();   // persists `settings` (the preference) only

    /** AudioDeviceManager whose device types can be replaced (tests). */
    class EngineDeviceManager final : public juce::AudioDeviceManager
    {
    public:
        DeviceTypeFactory factory;
        void createAudioDeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>& types) override
        {
            if (factory)
                factory (types);
            else
                juce::AudioDeviceManager::createAudioDeviceTypes (types);
        }
    };

    EngineDeviceManager deviceManager;
    SettingsStore store;
    DeviceSettings settings, savedSettings;   // the PREFERENCE (never what opened)
    ProbeFactory probeFactory;
    ProbeReport lastProbe;
    DevicePreference lastPref;
    OpenPlan lastPlan;
    OpenOutcome lastOutcome;
    LastOpened lastOpenedSaved;
    juce::String openedDeviceListKey;
    std::future<ProbeReport> pendingProbe;    // background re-probe while running in a rate fallback
    double nextReprobeAt = 0.0;
    BufferSizeTuner tuner;
    bool tunerPending = false;
    double tunerStartAt = 0.0;

    void applyMute (bool shouldMute);
    void saveGraphIfChanged (double now);
    void applyBypassToEffects();

    SoundboardEngine soundboard;   // before `graph`: its soundboard node points here
    AppActionQueue actionQueue;    // before `graph`: trigger action nodes push here (audio thread)
    void drainTriggerActions();
    VoiceLibrary library;
    std::uint64_t savedLibraryChange = 0;
    juce::File soundboardFile;
    std::uint64_t savedSoundboardChange = 0;
    void saveSoundboardIfChanged (bool force);
    GraphRuntime graph;
    MonitorBridge monitorBridge;
    std::unique_ptr<MonitorOutput> monitor;
    bool monitorDirty = false;
    double lastMonitorSave = 0.0;
    bool muted = false;
    StereoLevelMeter inputMeter, outputMeter;
    std::atomic<std::uint32_t> callbackCount { 0 };
    std::atomic<int> callbackInputChannels { 0 };
    InputHealth inputHealth;
    juce::String healthKey;
    double lastHealthCheck = 0.0;
    float lastInputPeak = 0.0f;
    void updateInputHealth (double now);
    juce::File graphFile;
    juce::String lastSavedGraph;
    double lastGraphCheck = 0.0;
    std::atomic<bool> bypassed { false };   // not persisted: effects are live on every launch
    juce::String graphProblem;
    OverloadPolicy overload;
    MicGate micGate;                              // push-to-talk, before the graph
    std::unique_ptr<GlobalHotkeys> hotkeyManager; // after micGate: its poll thread writes the gate
    std::uint64_t hotkeyTargetsKey = 0;
    void applyHotkeys();
    void processGated (const float* const* in, int numIn, float* const* out, int numOut, int numSamples) noexcept;

    // Channels (D30)
    struct Channel
    {
        std::string id;
        juce::String name;
        bool input = false;
        int slot = 0;
        bool used = false;                         // message thread: the slot holds a channel
        std::unique_ptr<GraphRuntime> own;         // null for out_1 (uses `graph`)
        GraphRuntime* rt = nullptr;
        bool custom = false;
        std::string libraryVoice;                  // the My Library graph it runs (D31)
        juce::String autosaved;                    // edit target: its graph as last saved (JSON)
        juce::String followed;                     // the library entry (JSON) it last loaded
        bool master = false;                       // the Master channel (out slot kMaxChannels - 1)
        std::atomic<std::uint32_t> sendMask { 0 }; // input channels: out slots it is mixed into
        std::atomic<float> gainDb { 0.0f };        // channel volume (after the graph)
        std::atomic<bool> mute { false };
        float appliedGain = 1.0f;                  // audio thread: ramp state
        StereoLevelMeter meter;                    // after the volume
        juce::String device;                       // extra channels
        std::unique_ptr<MonitorBridge> bridge;     // extra channels: clock bridge to/from the main device
        std::unique_ptr<MonitorOutput> output;     // extra outputs
        std::unique_ptr<ChannelInput> capture;     // extra inputs
        std::vector<float> l, r, rawL, rawR;       // blockCap each
        float* buf[2] {};
        float* raw[2] {};
        std::atomic<bool> active { false };        // the audio thread runs it
        std::atomic<bool> passthrough { true };    // input graph is Microphone -> Output only (skipped)
    };
    std::array<std::unique_ptr<Channel>, kMaxChannels> inSlots, outSlots;
    Channel* findChannel (const std::string& id) const;
    Channel& editChannel() const;
    GraphRuntime& editRt() const { return *editChannel().rt; }
    NodeContext channelContext();
    void processAll (const float* const* in, int numIn, float* const* out, int numOut, int n) noexcept;
    void prepareRuntimes (double rate, int cap);
    void prepareChannel (Channel& c);
    Channel& openSlot (bool input, int k, const juce::String& name);
    void channelGraphChanged (Channel& c);
    void waitForAudioBlock();
    void loadChannels();
    juce::var channelsToVar() const;
    void saveChannelsIfChanged (bool force);
    void tickChannels (double now);
    static NodeGraph defaultChannelGraph (bool input);
    // Graphs (D31)
    static constexpr const char* scratchId = "graph_edit";
    std::unique_ptr<Channel> scratch;             // offline editing (never on the audio thread)
    Channel& ensureScratch();
    juce::String setCustomGraphOn (Channel& ch, const NodeGraph& g);
    juce::String setVoiceEffectsOn (Channel& ch, const std::vector<NodeSpec>& effects);
    juce::String applyPresetOn (Channel& ch, const VoicePreset& p);
    juce::String graphJson (const Channel& ch) const;
    static juce::String entryJson (const VoicePreset& p);
    void baseline (Channel& ch);
    /** Saves the edit target's changes into My Library; returns the id. */
    std::string autosaveEdited();
    void followLibrary();
    void pumpOffline();
    juce::String autosaveNote;
    int autosaveNotes = 0;
    std::uint64_t followedLibraryChange = ~std::uint64_t {};
    double lastAutosave = 0.0;
    DeviceTypeFactory channelDeviceTypes;
    // Per-channel volume (audio thread)
    const float* const* channelGain (Channel& c, const float* const* src, int numSrc, int n, int& numOut) noexcept;
    void gainInPlace (Channel& c, float* const* d, int numD, int n) noexcept;
    // Apps (D35)
    static constexpr int kMaxTaps = 16;
    static constexpr int masterSlot = kMaxChannels - 1;
    struct AppTap
    {
        juce::String exe;
        bool used = false;
        bool muteInWindows = false;
        std::unique_ptr<MonitorBridge> bridge;
        std::unique_ptr<ChannelInput> input;          // "app:<exe>" (process loopback)
        std::atomic<std::uint32_t> inMask { 0 }, outMask { 0 };   // channel slots it feeds
        std::vector<float> l, r;
        float* buf[2] {};
        std::atomic<bool> active { false };
        bool live = false;                            // audio thread: pulled this block
    };
    std::array<std::unique_ptr<AppTap>, kMaxTaps> taps;
    struct AppRoute
    {
        juce::String exe;
        std::string channel;
        bool alsoMaster = false;
    };
    std::vector<AppRoute> appRoutes;
    std::vector<apps::AudioApp> playingApps;
    bool takeOver = false;
    double lastAppScan = -100.0;
    std::uint64_t appsChange = 0;
    juce::File mutedAppsFile;
    juce::StringArray mutedAppsSaved;
    void updateTaps();
    void prepareTap (AppTap& t);
    void releaseTap (AppTap& t);
    AppRoute* findRoute (const juce::String& exe);
    void addTaps (bool input, int slot, float* const* dst, int n) noexcept;
    void restoreMutedApps();
    InputChannelTable inputTable;                  // audio thread
    SoundboardMix sbMix;                           // audio thread
    std::vector<float> sbL, sbR;
    int blockCap = 0;
    double blockRate = 0.0;
    std::atomic<bool> soundboardInGraphs { true };
    std::atomic<std::uint32_t> audioBlocks { 0 };
    std::string editId = "out_1";
    std::uint64_t channelsChange = 0;
    juce::File channelsFile;
    juce::String lastSavedChannels;

    juce::String lastMessage, powerStatus;

    // What is actually open (may differ from `settings` while a saved device is unplugged)
    juce::String activeType, activeInput, activeOutput;
    bool switchBackPending = false;      // a saved device was missing: reopen it when it returns

    // Device watchdog (hot-plug, wireless headset sleep, stalled callbacks)
    double nextRetryAt = 0.0, retryDelay = 2.0, lastWatchdog = 0.0, lastCallbackSeenAt = 0.0;
    std::uint32_t lastSeenCallbacks = 0;
    int automaticReopens = 0;

    struct OpenLogEntry
    {
        juce::String time, what, result;
        double ms = 0.0;
        juce::String breakdown;          // close / driver open / check (openExactly only)
    };
    juce::String lastOpenBreakdown;
    std::vector<OpenLogEntry> openLog;   // newest last, capped
    double slowestOpenMs = 0.0, slowestUiFrameMs = 0.0, slowestTickMs = 0.0;
    double lastTickMs = 0.0, slowestPhaseMs = 0.0;
    const char* slowestPhase = nullptr;  // the part of tick() that took longest (diagnostics)
    int slowUiFrames = 0;                // UI timer callbacks over 50 ms
    bool started = false;
    bool autoMutedForFeedback = false;
    int lastXruns = 0;
    double lastXrunTime = -100.0;
};

} // namespace vc
