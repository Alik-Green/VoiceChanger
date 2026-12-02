#pragma once

#include "graph/IAudioNode.h"
#include "SoundboardEngine.h"
#include "graph/SharedBlock.h"

#include <algorithm>

namespace vc {

/**
    Graph source node: the soundboard mix (no inputs, one stereo output).
    Zero latency. When nothing is playing the output is marked silent, so the
    mixer skips it and the voice path stays bit-exact. In the engine every
    Soundboard node reads the shared once-per-block mix (SoundboardMix), so the
    main graph may have several (D38: e.g. one into the voice, one into the
    headphones). Without the shared block each node renders the soundboard
    itself, which advances its voices: use one per graph there.
*/
class SoundboardSourceNode final : public IAudioNode
{
public:
    explicit SoundboardSourceNode (SoundboardEngine* engine, const SoundboardMix* shared = nullptr)
        : sb (engine), mix (shared) {}

    const char* getTypeId() const noexcept override { return "soundboard_source"; }
    int getNumInputPorts() const noexcept override { return 0; }
    int getNumOutputPorts() const noexcept override { return 1; }
    bool supportsInPlace() const noexcept override { return false; }
    void prepare (double, int) override {}

    void process (const std::vector<AudioView>&, std::vector<AudioView>& outputs, int n) noexcept override
    {
        // REAL-TIME CRITICAL
        auto& out = outputs[0];
        if (mix != nullptr && mix->valid && mix->numSamples == n && out.numChannels >= 2)
        {
            if (mix->silent)
            {
                out.clear (n);
                return;
            }
            std::copy (mix->left, mix->left + n, out.channels[0]);
            std::copy (mix->right, mix->right + n, out.channels[1]);
            out.silent = false;
            return;
        }
        if (sb == nullptr || out.numChannels < 2)
        {
            out.clear (n);
            return;
        }
        out.silent = ! sb->render (out.channels[0], out.channels[1], n);
    }

private:
    SoundboardEngine* sb;
    const SoundboardMix* mix;
};

} // namespace vc
