#pragma once

namespace vc {

/** Implemented by nodes that read the audio device input. The plan hands
    them the device pointers at the start of every block (REAL-TIME SAFE). */
class IDeviceInputNode
{
public:
    virtual ~IDeviceInputNode() = default;
    virtual void setDeviceInput (const float* const* channels, int numChannels) noexcept = 0;
};

/** Implemented by nodes that write the audio device output. */
class IDeviceOutputNode
{
public:
    virtual ~IDeviceOutputNode() = default;
    virtual void setDeviceOutput (float* const* channels, int numChannels) noexcept = 0;
};

} // namespace vc
