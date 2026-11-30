#pragma once

#include "DeviceOpenPlanner.h"
#include "SettingsStore.h"

namespace vc {

/** Persisted preference -> planner input. `input`/`output` are the resolved
    names (a missing saved device may have been substituted for this session). */
inline DevicePreference toPreference (const DeviceSettings& s, const juce::String& input, const juce::String& output)
{
    DevicePreference p;
    p.mode = s.isAutoMode() ? std::string ("auto") : s.mode.toStdString();
    p.input = input.toStdString();
    p.output = output.toStdString();
    p.sampleRate = s.sampleRate;
    p.maxAutoRate = s.maxAutoRate;
    p.bufferSize = s.bufferSize;   // 0 = device default (the tuner then searches)
    return p;
}

/** Outcome -> the informational "lastOpened" record. The preference itself is
    never derived from an outcome (no sticky fallbacks). */
inline LastOpened toLastOpened (const OpenOutcome& o, int actualBufferSize)
{
    LastOpened l;
    if (! o.opened)
    {
        l.reason = o.summary;
        return l;
    }
    l.mode = o.openedAttempt.type;
    l.inputDevice = o.openedAttempt.input;
    l.outputDevice = o.openedAttempt.output;
    l.sampleRate = o.openedAttempt.rate;
    l.bufferSize = actualBufferSize;
    l.fallback = o.fallback;
    l.reason = o.fallback ? juce::String (o.summary) : juce::String();
    l.time = juce::Time::getCurrentTime().toISO8601 (true);
    return l;
}

} // namespace vc
