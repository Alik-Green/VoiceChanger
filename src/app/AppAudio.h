#pragma once

#include <juce_core/juce_core.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace vc::apps {

/**
    Apps -> channels (D32), the way SteelSeries Sonar does it, without a
    driver of our own:

      - Sonar's channels are virtual playback devices; it moves each app to
        one with Windows' per-app output device setting (the hidden
        IAudioPolicyConfig API that Settings > Sound > Volume mixer and
        EarTrumpet use). setAppOutputDevice() is that API.
      - We can't create devices, so the app's sound is CAPTURED instead:
        WASAPI process loopback (Windows 10 2004+) records one app and its
        child processes, whatever device it plays on. ProcessCapture feeds an
        input channel, whose graph processes it like a microphone; the
        channel's sends mix it into output channels.
      - So it isn't heard twice, the app is turned DOWN in the Windows volume
        mixer (setAppTurnedDown) and its recording boosted back (AppBoost,
        D39). Process loopback records AFTER the app's Windows volume: a
        muted app records silence, which is why it isn't muted.

    Windows only; elsewhere every function reports "not supported" and
    list() is empty. Message thread, except ProcessCapture's own thread.
*/
struct AudioApp
{
    juce::String exe;        // "Spotify.exe" (what is remembered)
    juce::String name;       // display name: the program's own description ("Helium", "Spotify")
    std::uint32_t pid = 0;   // a process playing audio
    bool playing = false;    // a session is active right now
};

/** Process loopback is available (Windows 10 version 2004 or later). */
bool isCaptureSupported();
/** Apps with an audio session on any playback device, one per executable,
    without this app and the system sounds. */
std::vector<AudioApp> list();
/** Turns every audio session of `exe` down to AppBoost::kTurnDown in the
    Windows volume mixer (remembering its volume), or gives the volume back
    (and unmutes it: versions before 0.7.1 muted apps). Returns "" or what went
    wrong. */
juce::String setAppTurnedDown (const juce::String& exe, bool down);
/** Windows' per-app output device (as Sonar sets it): the app plays on
    `outputDevice` ("" = back to the Windows default). Windows remembers it
    for the executable. Returns "" or what went wrong. */
juce::String setAppOutputDevice (const juce::String& exe, const juce::String& outputDevice);
/** "Spotify.exe" -> "Spotify" (without asking the program; list() has the real name). */
juce::String displayName (const juce::String& exe);
/** Screenshots / self-tests: list() returns these instead of asking Windows,
    and setAppTurnedDown() does nothing (nullopt = back to Windows). */
void setPreviewApps (std::optional<std::vector<AudioApp>> apps);
/** "vc-test-tone.exe" is a built-in fake app on every platform: capturing it
    gives a 440 Hz tone (self-tests of the app routing). */
inline bool isTestApp (const juce::String& exe) { return exe.startsWithIgnoreCase ("vc-test-tone"); }

/**
    Records one app (with its child processes) as float stereo at a fixed
    rate on its own thread and hands each packet to the sink.
*/
class ProcessCapture
{
public:
    using Sink = std::function<void (const float* const* channels, int numChannels, int numSamples)>;

    ProcessCapture();
    ~ProcessCapture();

    /** Starts (or restarts) capturing `exe`. Returns "" or why it can't. */
    juce::String start (const juce::String& exe, double sampleRate, Sink sink);
    /** The app is turned down in Windows: boost its recording (AppBoost). */
    void setBoost (bool on) noexcept;
    /** True once after the capture saw a stream that isn't turned down yet
        (the caller turns the app down again right away). */
    bool takeLoud() noexcept;
    void stop();
    bool isRunning() const noexcept;
    /** Packets received so far (stall detection). */
    std::uint32_t getPackets() const noexcept;
    /** Set by the capture thread when it fails after starting. */
    juce::String getError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    struct Tone;
    std::unique_ptr<Tone> tone;
    juce::String startTone (double sampleRate, Sink sink);
    void stopTone();
    bool toneRunning() const noexcept;
    std::uint32_t tonePackets() const noexcept;
};

} // namespace vc::apps
