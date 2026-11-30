#pragma once

#include "graph/IAudioNode.h"
#include "SoundboardEngine.h"

namespace vc {

/**
    Graph source node: the soundboard mix (no inputs, one stereo output).
    Zero latency. When nothing is playing the output is marked silent, so the
    mixer skips it and the voice path stays bit-exact. A graph may contain at
    most one of these (NodeGraph::validate), because each render() advances
    the soundboard's voices.
*/
class SoundboardSourceNode final : public IAudioNode
{
public:
    explicit SoundboardSourceNode (SoundboardEngine* engine) : sb (engine) {}

    const char* getTypeId() const noexcept override { return "soundboard_source"; }
    int getNumInputPorts() const noexcept override { return 0; }
    int getNumOutputPorts() const noexcept override { return 1; }
    bool supportsInPlace() const noexcept override { return false; }
    void prepare (double, int) override {}

    void process (const std::vector<AudioView>&, std::vector<AudioView>& outputs, int n) noexcept override
    {
        // REAL-TIME CRITICAL
        auto& out = outputs[0];
        if (sb == nullptr || out.numChannels < 2)
        {
            out.clear (n);
            return;
        }
        out.silent = ! sb->render (out.channels[0], out.channels[1], n);
    }

private:
    SoundboardEngine* sb;
};

} // namespace vc
