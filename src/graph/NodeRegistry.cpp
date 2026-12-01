#include "NodeRegistry.h"

#include "nodes/BasicNodes.h"
#include "nodes/Effects.h"
#include "nodes/NoiseReduction.h"
#include "nodes/ParametricEqNode.h"
#include "nodes/PitchShiftNode.h"
#include "sound/SoundboardSourceNode.h"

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
    r.add ({ "blend", "Blend", "Mix", "Crossfades input A into input B (wet/dry). Zero latency.", false, true,
             simple ([] { return std::make_unique<BlendNode>(); }) });
    r.add ({ "offset", "Time offset", "Mix", "Plain delay, up to 2 s, no feedback (doubling, slapback). Intentional, not latency.", false, true,
             simple ([] { return std::make_unique<OffsetNode>(); }) });
    r.add ({ "soundboard_source", "Soundboard", "Source", "The soundboard's sounds (one per graph). Zero latency.", false, true,
             [] (const NodeContext& ctx) -> std::unique_ptr<IAudioNode> { return std::make_unique<SoundboardSourceNode> (ctx.soundboard); } });
    r.add ({ "limiter", "Limiter", "Dynamics", "Peak limiter without lookahead. Zero latency.", false, true,
             simple ([] { return std::make_unique<LimiterNode>(); }) });

    // Voice effects (catalogue). All zero latency except Pitch Shift and Noise Reduction.
    auto fx = [&] (const char* id, const char* name, const char* cat, const char* desc, auto factory)
    { r.add ({ id, name, cat, desc, true, true, simple (factory) }); };
    fx ("pitch_shift", "Pitch Shift", "Pitch", "Higher or deeper voice, formants. Adds latency (shown per mode).",
        [] { return std::make_unique<PitchShiftNode>(); });
    fx ("gain", "Gain", "Utility", "Volume up or down. Zero latency.", [] { return std::make_unique<GainEffect>(); });
    fx ("gate", "Noise Gate", "Dynamics", "Silences background noise between words. Zero latency.",
        [] { return std::make_unique<GateEffect>(); });
    fx ("noise_reduction", "Noise Reduction", "Cleanup",
        "Removes steady background noise (fans, hiss, hum) and keeps your voice. Adds ~11 ms latency.",
        [] { return std::make_unique<NoiseReductionNode>(); });
    fx ("compressor", "Compressor", "Dynamics", "Evens out loud and quiet speech. Zero latency.",
        [] { return std::make_unique<CompressorEffect>(); });
    fx ("delay", "Delay", "Space", "Echo with feedback and ping-pong. Zero latency (the echo is the effect).",
        [] { return std::make_unique<DelayEffect>(); });
    fx ("reverb", "Reverb", "Space", "Room, hall or cave ambience. Zero latency.", [] { return std::make_unique<ReverbEffect>(); });
    fx ("chorus", "Chorus / Flanger", "Modulation", "Thickening or jet-plane sweep. Zero latency.",
        [] { return std::make_unique<ChorusEffect>(); });
    fx ("distortion", "Distortion", "Character", "Grit, overdrive, fuzz. Zero latency.",
        [] { return std::make_unique<DistortionEffect>(); });
    fx ("bitcrusher", "Bitcrusher", "Character", "Lo-fi, retro game sound. Zero latency.",
        [] { return std::make_unique<BitcrusherEffect>(); });
    fx ("robot", "Robot", "Character", "Metallic monotone robot voice. Zero latency.", [] { return std::make_unique<RobotEffect>(); });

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
