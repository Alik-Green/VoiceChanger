#pragma once

namespace vc {

/**
    Mic-to-output latency breakdown shown in the UI.

    - inputSamples / outputSamples: REPORTED BY THE DRIVER via JUCE
      (AudioIODevice::getInputLatencyInSamples / getOutputLatencyInSamples).
      For WASAPI, JUCE reports stream latency + one buffer per direction.
      Driver values can be inexact.
    - appSamples: algorithmic latency of the app's processing (critical path
      of the active graph). Tier A (bypass / EQ-only) is always 0.

    NOT included (invisible to this app): virtual-cable buffering (e.g. VB-Cable),
    the receiving app (Discord, OBS), and any drift-correction buffering inside
    the driver when input and output are separate devices on different clocks.
*/
struct LatencyBreakdown
{
    double sampleRate = 48000.0;
    int inputSamples = 0;
    int appSamples = 0;
    int outputSamples = 0;

    int totalSamples() const noexcept { return inputSamples + appSamples + outputSamples; }

    static double samplesToMs (int samples, double rate) noexcept
    {
        return rate > 0.0 ? 1000.0 * (double) samples / rate : 0.0;
    }

    double inputMs() const noexcept  { return samplesToMs (inputSamples, sampleRate); }
    double appMs() const noexcept    { return samplesToMs (appSamples, sampleRate); }
    double outputMs() const noexcept { return samplesToMs (outputSamples, sampleRate); }
    double totalMs() const noexcept  { return samplesToMs (totalSamples(), sampleRate); }

    /** True when the app adds no algorithmic latency (Tier A). */
    bool isZeroAppLatency() const noexcept { return appSamples == 0; }
};

} // namespace vc
