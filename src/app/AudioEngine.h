#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

#include "core/InputHealth.h"
#include "core/BufferSizeTuner.h"
#include "core/LatencyBreakdown.h"
#include "core/LevelMeter.h"
#include "core/OverloadPolicy.h"
#include "graph/GraphRuntime.h"
#include "graph/GraphMain.h"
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
#include <map>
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

    /** The main graph with live values (D38). Message thread. */
    NodeGraph getGraphSnapshot() const { return graph.snapshotGraph(); }
    /** Runs a new main graph (the Graph editor, Import). Nodes with the same id
        and type keep their instance and state; the swap is faded. A graph the
        rules reject leaves the running one unchanged and returns the reason.
        Saved to graph.json within a second. Message thread. */
    juce::String setCustomGraph (const NodeGraph& g);
    /** Set at launch when the saved graph couldn't be used and the fail-safe
        graph (mic disconnected) runs instead; "" otherwise. Cleared when the
        user changes the graph. */
    const juce::String& getGraphProblem() const noexcept { return graphProblem; }
    /** Writes graph.json, channels.json and My Library now (Ctrl+S; tick() does it within a second anyway). */
    void saveNow();
    /** Every adjustable node of the main graph, subgraphs included (flat ids
        such as "voice/pitch_shift_1"), in signal order with live values. For
        read-only listings and the EQ chip; GraphRuntime::getNode takes these ids. */
    std::vector<NodeSpec> getAdjustableNodes() const;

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

    /** UI preferences live in the same settings.json (schema v2). */
    UiSettings getUiSettings() const { return store.loadUiSettings(); }
    void setUiSettings (const UiSettings& ui) { store.saveUiSettings (ui); }

    /** The main graph's runtime (message thread). Node parameters are atomics
        and may be changed directly from the UI. */
    GraphRuntime& getGraph() noexcept { return graph; }

    //--- Channels and outputs (D38) ---------------------------------------------
    /** The Mixer's rows. SOURCES feed the main graph: the microphone ("in_1",
        the input chosen in Settings > Audio), other input devices ("in_2"..),
        Master ("master": every app that isn't on another app channel) and app
        channels ("app_2".., e.g. "Media"). OUTPUTS are where the main graph
        plays: "out_1" = the main output (Settings > Audio, normally the virtual
        mic) and other devices ("out_2".., e.g. headphones), each on its own
        clock, bridged to the main device. Every channel has a volume, a mute
        and a meter; effects live only in the main graph. */
    enum class ChannelKind { input, apps, output };
    static constexpr int kMaxInputs = InputChannelTable::kMaxInputs;
    static constexpr int kMaxAppChannels = InputChannelTable::kMaxAppChannels;
    static constexpr int kMaxSources = InputChannelTable::kMaxChannels;
    static constexpr int kMaxOutputs = OutputTable::kMaxOutputs;
    static constexpr const char* masterId = "master";
    struct ChannelInfo
    {
        std::string id;           // "in_1", "master", "app_2", "out_1"...
        juce::String name;
        ChannelKind kind = ChannelKind::input;
        bool main = false;        // in_1 / out_1: the devices chosen in Settings > Audio
        bool master = false;
        juce::String device;      // devices: what it uses ("" = not chosen)
        juce::String status;      // plain-language device state
        bool running = false;     // its device delivers / takes audio
        double bridgeMs = 0.0;    // extra devices: the clock bridge's latency
        float gainDb = 0.0f;      // channel volume
        bool muted = false;       // in_1: the mic mute (setMuted)
        std::vector<maingraph::Route> routes;   // sources: the outputs it is heard on
    };
    /** Sources first (mic, inputs, Master, app channels), then outputs. */
    std::vector<ChannelInfo> getChannels() const;
    juce::String getChannelName (const std::string& id) const;
    /** Adds a channel and its node in the main graph; an app channel is wired
        to the outputs Master plays on, so its apps stay audible. Returns its
        id, or "" when all slots are used. */
    std::string addChannel (ChannelKind kind, const juce::String& name);
    /** in_1, out_1 and Master can't be removed. The channel's nodes leave the
        main graph; its apps go back to Master. */
    bool removeChannel (const std::string& id);
    bool renameChannel (const std::string& id, const juce::String& name);
    bool setChannelDevice (const std::string& id, const juce::String& device);
    juce::StringArray getChannelDevices (bool input);
    /** Changes whenever channels are added, removed, renamed, rewired or the graph changes. */
    std::uint64_t getChannelsChangeCounter() const noexcept { return channelsChange; }
    /** A direct wire from a source to an output in the main graph (the Mixer's
        output toggles). Routes through effects are changed in the Graph view. */
    bool setRoute (const std::string& sourceId, const std::string& outputId, bool on);
    /** Channel volume (-60..+12 dB; persisted in channels.json). */
    bool setChannelGain (const std::string& id, float db);
    /** in_1: the mic mute (= setMuted). Others: silence the channel. */
    bool setChannelMute (const std::string& id, bool mute);
    /** The channel's level after its volume (audio thread writes, UI reads). */
    StereoLevelMeter* getChannelMeter (const std::string& id);

    //--- Apps (D38) -------------------------------------------------------------
    /** Like SteelSeries Sonar, every app plays through VoiceChanger: each
        playing app is RECORDED (WASAPI process loopback, Windows 10 2004+)
        into its app channel (Master unless moved) and muted in Windows, so it
        is heard only through the main graph's outputs. An app whose channel
        reaches no output isn't touched (it plays normally). Quitting gives
        every app back to Windows; after a crash the next start does. */
    struct AppInfo
    {
        juce::String exe, name;
        std::string channel;      // "" = Master
        bool playing = false;     // has an audio session right now
        bool captured = false;    // recorded right now
        bool sounding = false;    // its sound is reaching VoiceChanger right now (last ~1.5 s)
        juce::String status;      // capture state ("" = fine)
    };
    /** Apps playing now plus every app that is on an app channel. */
    std::vector<AppInfo> getApps() const;
    /** Puts an app on an app channel ("" or masterId = back to Master). */
    bool assignApp (const juce::String& exe, const std::string& channelId);
    /** Settings > General "Run apps through VoiceChanger" (default on). Off:
        apps play normally through Windows and app channels are silent. */
    /** D41: THE VoiceChanger switch (Mixer top bar, toolbar, tray). On: every
        app is recorded and heard only through the main graph (a channel wired
        to no output is silent). Off: apps play normally through Windows and
        nothing is sent to the headphones / other outputs; the main output
        (virtual mic) keeps working. Saved in channels.json ("runApps"). */
    void setRunApps (bool on);
    bool isRunApps() const noexcept { return runApps; }
    /** False when Windows can't record single apps (before Windows 10 2004). */
    bool canRecordApps() const;
    /** Re-reads the playing apps now (the engine does it every 2 s in tick()). */
    void rescanApps();
    std::uint64_t getAppsChangeCounter() const noexcept { return appsChange; }

    //--- My Library and the Voice (D38) -------------------------------------------
    /** Voice hotkeys and triggers switch the "Voice" subgraph (Mic -> Voice ->
        Virtual mic) to a My Library graph. Returns "" or an error. */
    juce::String applyLibraryVoice (const std::string& id);
    /** The Voice subgraph's name ("" if the main graph has none). */
    juce::String getVoiceName() const;
    /** Saves a subgraph definition of the main graph into My Library as a new
        graph. Returns its id, "" if the library is full. */
    std::string saveSubgraphToLibrary (const std::string& defId, const juce::String& name);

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

    // Channels and outputs (D38)
    struct Channel
    {
        std::string id;
        juce::String name;
        ChannelKind kind = ChannelKind::input;
        int slot = 0;                              // sources: table slot; outputs: output slot
        bool used = false;                         // message thread: the slot holds a channel
        std::atomic<float> gainDb { 0.0f };
        std::atomic<bool> mute { false };
        float appliedGain = 1.0f;                  // audio thread: ramp state
        StereoLevelMeter meter;                    // after the volume
        juce::String device;                       // extra devices
        std::unique_ptr<MonitorBridge> bridge;     // extra devices: clock bridge to/from the main device
        std::unique_ptr<MonitorOutput> output;     // extra outputs
        std::unique_ptr<ChannelInput> capture;     // extra inputs
        std::vector<float> l, r;                   // blockCap each
        float* buf[2] {};
        std::atomic<bool> active { false };        // the audio thread runs it
    };
    std::array<std::unique_ptr<Channel>, kMaxSources> sources;
    std::array<std::unique_ptr<Channel>, kMaxOutputs> outputs;
    DeviceTypeFactory channelDeviceTypes;          // extra inputs / outputs open their devices with these
    std::vector<Channel*> allSlots() const;       // every source slot, then every output slot (message thread)
    Channel* findChannel (const std::string& id) const;
    NodeContext channelContext();
    void processAll (const float* const* in, int numIn, float* const* out, int numOut, int n) noexcept;
    void prepareRuntimes (double rate, int cap);
    void prepareChannel (Channel& c);
    Channel& openSource (int slot, ChannelKind kind, const juce::String& name);
    Channel& openOutput (int slot, const juce::String& name);
    void closeChannel (Channel& c);
    void graphChanged();
    void waitForAudioBlock();
    void loadChannels (bool& legacyGraph);
    void migrateLegacy (const juce::var& channelsV1, const NodeGraph& voice);
    juce::String defaultAppsDevice();
    juce::var channelsToVar() const;
    void saveChannelsIfChanged (bool force);
    void tickChannels (double now);
    /** Applies a main graph that the engine itself changed (routes, channels). */
    bool applyGraphEdit (const NodeGraph& g);
    // Per-channel volume (audio thread)
    const float* const* channelGain (Channel& c, const float* const* src, int numSrc, int n, int& numOut) noexcept;
    void gainInPlace (Channel& c, float* const* d, int numD, int n) noexcept;
    // Apps (D38)
    static constexpr int kMaxTaps = 16;
    struct AppTap
    {
        juce::String exe;
        bool used = false;
        bool muteInWindows = false;                   // turned down in Windows while recorded (D39)
        std::unique_ptr<MonitorBridge> bridge;
        std::atomic<float> peak { 0.0f };             // audio thread: max since the message thread last read it
        double lastSoundAt = -100.0;                  // message thread
        bool sounding = false;
        std::unique_ptr<ChannelInput> input;          // "app:<exe>" (process loopback)
        std::atomic<int> source { -1 };               // the app channel's table slot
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
    };
    std::vector<AppRoute> appRoutes;
    std::vector<apps::AudioApp> playingApps;
    std::map<juce::String, juce::String> appNames;   // exe (lower case) -> the program's own name, as last seen
    bool runApps = true;
    std::atomic<bool> outputsLive { true };        // audio thread copy of runApps
    bool pendingAppsOutput = false;               // Master has no output yet: pick one when devices are known
    double lastAppScan = -100.0;
    std::uint64_t appsChange = 0;
    juce::File mutedAppsFile;
    juce::StringArray mutedAppsSaved;
    void updateTaps();
    void prepareTap (AppTap& t);
    void releaseTap (AppTap& t);
    AppRoute* findRoute (const juce::String& exe);
    void restoreMutedApps();
    InputChannelTable inputTable;                  // audio thread
    OutputTable outputTable;                       // audio thread
    SoundboardMix sbMix;                           // audio thread
    std::vector<float> sbL, sbR;
    int blockCap = 0;
    double blockRate = 0.0;
    std::atomic<bool> soundboardInGraphs { true };
    std::atomic<std::uint32_t> audioBlocks { 0 };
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
