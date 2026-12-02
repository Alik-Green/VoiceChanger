#include "NodeRegistry.h"

#include "nodes/ActionNodes.h"
#include "nodes/BasicNodes.h"
#include "nodes/Effects.h"
#include "nodes/KeywordTrigger.h"
#include "nodes/MoreEffects.h"
#include "nodes/NoiseReduction.h"
#include "nodes/SoundMatch.h"
#include "nodes/SubgraphNodes.h"
#include "nodes/TriggerNodes.h"
#include "nodes/VoiceIsolation.h"
#include "nodes/ParametricEqNode.h"
#include "nodes/PitchShiftNode.h"
#include "sound/SoundboardSourceNode.h"

namespace vc {

void registerBuiltinNodes (NodeRegistry& r)
{
    auto simple = [] (auto factory) { return [factory] (const NodeContext&) -> std::unique_ptr<IAudioNode> { return factory(); }; };

    r.add ({ "input", "Microphone", "IO", "A channel from the Mixer: your microphone, Master (apps), an app channel or another input. Pick which in the inspector.", false, true,
             [] (const NodeContext& ctx) -> std::unique_ptr<IAudioNode> { return std::make_unique<InputNode> (ctx.inputChannels); } });
    r.add ({ "output", "Output", "IO", "An output from the Mixer: the virtual mic, your headphones... Pick which in the inspector. Several wires into one Output are added together.", false, true,
             [] (const NodeContext& ctx) -> std::unique_ptr<IAudioNode> { return std::make_unique<OutputNode> (ctx.outputs); } });
    r.add ({ "eq", "Equalizer", "EQ", "High-pass, low shelf, 3 peaks, high shelf. Zero latency.", true, true,
             simple ([] { return std::make_unique<ParametricEqNode>(); }) });
    r.add ({ "mixer", "Mixer", "Mix", "Mic + soundboard with level faders. Zero latency.", false, true,
             simple ([] { return std::make_unique<MixerNode>(); }) });
    r.add ({ "add", "Add", "Mix", "Sums two signals. Zero latency.", false, true,
             simple ([] { return std::make_unique<AddNode>(); }) });
    r.add ({ "subtract", "Subtract", "Mix", "A minus B: e.g. effects on A, the dry voice on B, to hear only what the effects changed. Zero latency.", false, true,
             simple ([] { return std::make_unique<SubtractNode>(); }) });
    r.add ({ "blend", "Blend", "Mix", "Crossfades input A into input B (wet/dry). Zero latency.", false, true,
             simple ([] { return std::make_unique<BlendNode>(); }) });
    r.add ({ "soundboard_source", "Soundboard", "Source", "The soundboard's sounds. Zero latency.", false, true,
             [] (const NodeContext& ctx) -> std::unique_ptr<IAudioNode> { return std::make_unique<SoundboardSourceNode> (ctx.soundboard, ctx.soundboardMix); } });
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
        "Removes background noise and keeps your voice: steady noise (spectral, ~11 ms) or anything that isn't voice (neural, +20 ms).",
        [] { return std::make_unique<NoiseReductionNode>(); });
    fx ("compressor", "Compressor", "Dynamics", "Evens out loud and quiet speech. Zero latency.",
        [] { return std::make_unique<CompressorEffect>(); });
    fx ("delay", "Delay", "Space", "One echo after Time (Repeats adds more, fading). Mix 100 % = only the delayed copy (slapback, doubling). Zero latency (the echo is the effect).",
        [] { return std::make_unique<DelayEffect>(); });
    fx ("reverb", "Reverb", "Space", "Room, hall or cave ambience. Zero latency.", [] { return std::make_unique<ReverbEffect>(); });
    fx ("chorus", "Chorus / Flanger", "Modulation", "Thickening or jet-plane sweep. Zero latency.",
        [] { return std::make_unique<ChorusEffect>(); });
    fx ("distortion", "Distortion", "Character", "Grit, overdrive, fuzz. Zero latency (Anti-alias: 0.7 ms).",
        [] { return std::make_unique<DistortionEffect>(); });
    fx ("bitcrusher", "Bitcrusher", "Character", "Lo-fi, retro game sound. Zero latency (Anti-alias: 0.7 ms).",
        [] { return std::make_unique<BitcrusherEffect>(); });
    fx ("robot", "Robot", "Character", "Metallic monotone robot voice. Zero latency.", [] { return std::make_unique<RobotEffect>(); });

    // 0.3.0 effects (all zero latency except Voice Isolation).
    fx ("voice_isolation", "Voice Isolation", "Cleanup",
        "Neural network keeps only speech: removes keyboard, clicks, traffic, music, fans. Adds 20 ms.",
        [] { return std::make_unique<VoiceIsolationNode>(); });
    fx ("de_esser", "De-esser", "Cleanup", "Tames sharp S and SH sounds. Zero latency.", [] { return std::make_unique<DeEsserEffect>(); });
    fx ("hum_remover", "Hum Remover", "Cleanup", "Removes 50/60 Hz mains hum and its harmonics, and rumble. Zero latency.",
        [] { return std::make_unique<HumRemoverEffect>(); });
    fx ("filter", "Filter", "EQ", "Low-pass, high-pass, band-pass or notch with resonance. Zero latency.",
        [] { return std::make_unique<FilterEffect>(); });
    fx ("tremolo", "Tremolo / Auto-pan", "Modulation", "Pulsing volume, or sound moving left and right. Zero latency.",
        [] { return std::make_unique<TremoloEffect>(); });
    fx ("vibrato", "Vibrato", "Modulation", "Wobbling pitch. Zero latency.", [] { return std::make_unique<VibratoEffect>(); });
    fx ("phaser", "Phaser", "Modulation", "Sweeping, swirling sound. Zero latency.", [] { return std::make_unique<PhaserEffect>(); });
    fx ("auto_wah", "Auto-wah", "Modulation", "A filter that opens as you get louder (wah-wah). Zero latency.",
        [] { return std::make_unique<AutoWahEffect>(); });
    fx ("ring_mod", "Ring Modulator", "Character", "Dalek, alien and bell-like metallic voices. Zero latency.",
        [] { return std::make_unique<RingModEffect>(); });
    fx ("freq_shift", "Frequency Shifter", "Character", "Shifts every frequency by the same Hz: eerie, inharmonic. Zero latency.",
        [] { return std::make_unique<FrequencyShifterEffect>(); });
    fx ("vocoder", "Vocoder", "Character", "Your words on a synth: classic robot choir. Zero latency.",
        [] { return std::make_unique<VocoderEffect>(); });
    fx ("whisper", "Whisper", "Character", "Turns your voice into a breathy whisper. Zero latency.",
        [] { return std::make_unique<WhisperEffect>(); });
    fx ("radio", "Radio / Telephone", "Character", "Telephone, AM radio, walkie-talkie, megaphone, old record. Zero latency.",
        [] { return std::make_unique<RadioEffect>(); });
    fx ("stutter", "Stutter", "Character", "Glitchy repeats of short slices; a trigger can fire it. Zero latency.",
        [] { return std::make_unique<StutterEffect>(); });
    fx ("stereo", "Stereo Width", "Space", "Wider or narrower, pan, Haas widening. Zero latency.",
        [] { return std::make_unique<StereoEffect>(); });

    // Triggers (D23): graph editor only (they have trigger ports), so not
    // in the effect catalogue.
    auto node = [&] (const char* id, const char* name, const char* cat, const char* desc, auto make)
    { r.add ({ id, name, cat, desc, false, true, make }); };
    auto plain = [&] (const char* id, const char* name, const char* cat, const char* desc, auto factory)
    { node (id, name, cat, desc, simple (factory)); };
    plain ("trig_level", "Level Trigger", "Trigger", "On while the sound is louder (or quieter) than a level.",
           [] { return std::make_unique<LevelTriggerNode>(); });
    plain ("trig_pitch", "Pitch Trigger", "Trigger", "On while your voice is above, below or between pitches.",
           [] { return std::make_unique<PitchTriggerNode>(); });
    plain ("trig_voice", "Voice Activity", "Trigger", "On while someone is speaking (neural detector: noise doesn't count).",
           [] { return std::make_unique<VoiceTriggerNode>(); });
    plain ("trig_onset", "Clap / Hit", "Trigger", "Fires on claps, snaps, knocks and other sudden sounds.",
           [] { return std::make_unique<OnsetTriggerNode>(); });
    plain ("trig_match", "Sound Match", "Trigger", "Fires when the input sounds like a reference you record or choose.",
           [] { return std::make_unique<SoundMatchNode>(); });
    plain ("trig_keyword", "Keyword", "Trigger", "Fires when you say a word or phrase (offline speech recognition, English).",
           [] { return std::make_unique<KeywordTriggerNode>(); });
    plain ("trig_button", "Button", "Trigger", "Fires when you click it (testing, manual cues).",
           [] { return std::make_unique<ButtonTriggerNode>(); });
    plain ("trig_timer", "Timer", "Trigger", "Fires every few seconds.", [] { return std::make_unique<TimerTriggerNode>(); });
    plain ("trig_delay", "Trigger Delay", "Trigger", "Passes each trigger on later.", [] { return std::make_unique<TriggerDelayNode>(); });
    plain ("trig_hold", "Hold", "Trigger", "Stays on for a set time after each trigger.", [] { return std::make_unique<HoldTriggerNode>(); });
    plain ("trig_toggle", "Toggle", "Trigger", "Each trigger switches between on and off.", [] { return std::make_unique<ToggleTriggerNode>(); });
    plain ("trig_counter", "Every Nth", "Trigger", "Lets one trigger in N through.", [] { return std::make_unique<CounterTriggerNode>(); });
    plain ("trig_chance", "Chance", "Trigger", "Lets each trigger through with a probability.", [] { return std::make_unique<ChanceTriggerNode>(); });
    plain ("trig_cooldown", "Cooldown", "Trigger", "Ignores triggers that come too soon after the last one.",
           [] { return std::make_unique<CooldownTriggerNode>(); });
    plain ("trig_logic", "Logic", "Trigger", "Combines two triggers: both, either, only one, A but not B, not A.",
           [] { return std::make_unique<LogicTriggerNode>(); });

    // Actions: what a trigger does.
    node ("act_sound", "Play Sound", "Action",
          "Plays or stops a soundboard sound when triggered. Wire its Sound output anywhere; unwired, the sound goes straight to the output.",
          [] (const NodeContext& ctx) -> std::unique_ptr<IAudioNode> { return std::make_unique<PlaySoundActionNode> (ctx.actions, ctx.soundboard); });
    node ("act_app", "App Action", "Action", "Mutes the mic, bypasses effects or changes voice when triggered.",
          [] (const NodeContext& ctx) -> std::unique_ptr<IAudioNode> { return std::make_unique<AppActionNode> (ctx.actions); });
    node ("act_notify", "Show Message", "Action", "Shows a message in the app when triggered.",
          [] (const NodeContext& ctx) -> std::unique_ptr<IAudioNode> { return std::make_unique<NotifyActionNode> (ctx.actions); });
    plain ("act_gate", "Trigger Gate", "Action", "Lets audio through (or mutes / ducks it) while triggered. Zero latency.",
           [] { return std::make_unique<TriggerGateNode>(); });
    plain ("act_switch", "Switch", "Action", "Plays input A, or B while triggered. Zero latency.",
           [] { return std::make_unique<TriggerSwitchNode>(); });

    // Subgraphs (D24).
    plain ("subgraph", "Subgraph", "Subgraph", "A reusable group of nodes with its own inputs and outputs.",
           [] { return std::make_unique<SubgraphInstanceNode>(); });
    plain ("sub_in", "Subgraph Input", "Subgraph", "An input of this subgraph (audio or trigger).",
           [] { return std::make_unique<SubgraphPortNode> (true); });
    plain ("sub_out", "Subgraph Output", "Subgraph", "An output of this subgraph (audio or trigger).",
           [] { return std::make_unique<SubgraphPortNode> (false); });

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
