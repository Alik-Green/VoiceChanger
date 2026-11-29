#include "NodeRegistry.h"

#include "nodes/BasicNodes.h"
#include "nodes/ParametricEqNode.h"

namespace vc {

void registerBuiltinNodes (NodeRegistry& r)
{
    auto simple = [] (auto factory) { return [factory] (const NodeContext&) -> std::unique_ptr<IAudioNode> { return factory(); }; };

    r.add ({ "input", "Microphone", "IO", "Audio from the selected input device.", false, true,
             simple ([] { return std::make_unique<InputNode>(); }) });
    r.add ({ "output", "Output", "IO", "Audio to the selected output device.", false, true,
             simple ([] { return std::make_unique<OutputNode>(); }) });
    r.add ({ "eq", "Equalizer", "EQ", "High-pass, low shelf, 3 peaks, high shelf. Zero latency.", true, true,
             simple ([] { return std::make_unique<ParametricEqNode>(); }) });
    r.add ({ "mixer", "Mixer", "Mix", "Mic + soundboard with level faders. Zero latency.", false, true,
             simple ([] { return std::make_unique<MixerNode>(); }) });
    r.add ({ "add", "Add", "Mix", "Sums two signals. Zero latency.", false, true,
             simple ([] { return std::make_unique<AddNode>(); }) });
    r.add ({ "limiter", "Limiter", "Dynamics", "Peak limiter without lookahead. Zero latency.", false, true,
             simple ([] { return std::make_unique<LimiterNode>(); }) });

    // Visible in the Stage 2 node palette, intentionally disabled.
    r.add ({ "neural_voice", "Neural Voice (coming soon)", "Effect", "Not available yet.", true, false, {} });
}

NodeRegistry& builtinNodeRegistry()
{
    static NodeRegistry registry = []
    {
        NodeRegistry r;
        registerBuiltinNodes (r);
        return r;
    }();
    return registry;
}

} // namespace vc
