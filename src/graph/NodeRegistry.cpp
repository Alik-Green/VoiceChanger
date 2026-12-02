#include "NodeRegistry.h"

#include "nodes/ActionNodes.h"
#include "nodes/BasicNodes.h"
#include "nodes/ControlNodes.h"
#include "nodes/CreativeNodes.h"
#include "nodes/SpatialNodes.h"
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
             [] (const NodeContext& ctx) -> std::unique_ptr<IAudioNode> { return std::make_unique<InputNode> (ctx.inputChannels, ctx.soundboardMix, ctx.soundboard); } });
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
    // D41: the soundboard is a fixed input of the main graph (a Channel node set to
    // "soundboard"); this node type only keeps older graphs loading ("Internal": not in menus).
    r.add ({ "soundboard_source", "Soundboard", "Internal", "The soundboard's sounds (older graphs; now the main graph's Soundboard input). Zero latency.", false, true,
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
          "Plays or stops a soundboard sound when triggered. Wire its Sound output anywhere; unwired, the sound plays through the Soundboard input.",
          [] (const NodeContext& ctx) -> std::unique_ptr<IAudioNode> { return std::make_unique<PlaySoundActionNode> (ctx.actions, ctx.soundboard); });
    node ("act_app", "App Action", "Action", "Mutes the mic, bypasses effects or changes voice when triggered.",
          [] (const NodeContext& ctx) -> std::unique_ptr<IAudioNode> { return std::make_unique<AppActionNode> (ctx.actions); });
    node ("act_notify", "Show Message", "Action", "Shows a message in the app when triggered.",
          [] (const NodeContext& ctx) -> std::unique_ptr<IAudioNode> { return std::make_unique<NotifyActionNode> (ctx.actions); });
    plain ("act_gate", "Trigger Gate", "Action", "Lets audio through (or mutes / ducks it) while triggered. Zero latency.",
           [] { return std::make_unique<TriggerGateNode>(); });
    plain ("act_switch", "Switch", "Action", "Plays input A, or B while triggered. Zero latency.",
           [] { return std::make_unique<TriggerSwitchNode>(); });

    // Stereo and 3D sound (D40).
    plain ("pan", "Pan", "Stereo", "Moves a sound left or right (or balances a stereo one). Full left = only the left ear. A control value (-100..100) can move it. Zero latency.",
           [] { return std::make_unique<PanNode>(); });
    fx ("channels", "Left / Right", "Stereo", "Only the left (or right) ear, swap sides, mono, flip phase. Zero latency.",
        [] { return std::make_unique<ChannelRouterEffect>(); });
    plain ("stereo_split", "Stereo Split", "Stereo", "Splits stereo into left and right (or mid and side) signals to process separately. Zero latency.",
           [] { return std::make_unique<StereoSplitNode>(); });
    plain ("stereo_join", "Stereo Join", "Stereo", "Joins two signals into left and right (or mid and side). Zero latency.",
           [] { return std::make_unique<StereoJoinNode>(); });
    fx ("crossfeed", "Headphone Crossfeed", "Stereo", "Blends a little of each side into the other ear, like speakers: hard-panned sound is less tiring. Zero latency.",
        [] { return std::make_unique<CrossfeedEffect>(); });
    plain ("panner_3d", "3D Panner", "Spatial",
           "Puts a sound anywhere around your head on headphones (HRTF, MIT KEMAR): direction, height, distance. Control inputs can move it (LFO = circling, Pitch Follower = direction from pitch).",
           [] { return std::make_unique<Panner3DNode>(); });
    plain ("direction_detect", "Direction Detector", "Spatial",
           "Works out which direction a stereo or binaural sound comes from; outputs the direction (degrees) and a confidence as control values.",
           [] { return std::make_unique<DirectionDetectorNode>(); });
    fx ("direction_enhance", "Direction Enhancer", "Spatial", "Exaggerates left/right differences so directions (footsteps...) are easier to hear. Zero latency.",
        [] { return std::make_unique<DirectionEnhancerEffect>(); });
    plain ("ducker", "Ducker", "Dynamics", "Turns the audio down while the sidechain (e.g. your voice) is active. Zero latency.",
           [] { return std::make_unique<DuckerNode>(); });
    fx ("auto_level", "Auto Level", "Dynamics", "Keeps a source at an even loudness: quiet videos up, loud ones down. Zero latency.",
        [] { return std::make_unique<AutoLevelEffect>(); });

    // More effects (D40).
    plain ("crossover", "Crossover", "Mix", "Splits a signal into bass, mids and highs to treat each on its own (they add back up exactly). Zero latency.",
           [] { return std::make_unique<CrossoverNode>(); });
    fx ("transient", "Transient Shaper", "Dynamics", "Punchier or softer attacks, longer or shorter tails. Zero latency.",
        [] { return std::make_unique<TransientShaperEffect>(); });
    fx ("exciter", "Exciter", "Character", "Adds bright harmonics: presence and air. Zero latency.", [] { return std::make_unique<ExciterEffect>(); });
    fx ("expander", "Expander", "Dynamics", "Makes quiet sound (room, breathing) quieter, gentler than a gate. Zero latency.",
        [] { return std::make_unique<ExpanderEffect>(); });
    fx ("multiband", "Multiband Compressor", "Dynamics", "Compresses bass, mids and highs separately: even and loud without pumping. Zero latency.",
        [] { return std::make_unique<MultibandCompressorEffect>(); });
    fx ("octaver", "Octaver", "Pitch", "Adds a voice one or two octaves below (or one above), like an octave pedal. Zero latency.",
        [] { return std::make_unique<OctaverEffect>(); });
    fx ("reverse", "Reverse", "Character", "Plays your voice backwards in short slices. The delay is the slice length.",
        [] { return std::make_unique<ReverseEffect>(); });
    fx ("granular", "Granular", "Character", "A cloud of tiny re-pitched pieces of the last second: shimmer, texture, chaos.",
        [] { return std::make_unique<GranularEffect>(); });
    plain ("looper", "Looper", "Action", "Records a loop while triggered and plays it back over and over (layering too).",
           [] { return std::make_unique<LooperNode>(); });
    plain ("doppler", "Doppler", "Spatial", "Pitch shifts as a sound moves towards or away from you (siren fly-by). Distance can come from a control value.",
           [] { return std::make_unique<DopplerNode>(); });
    plain ("freeze", "Spectral Freeze", "Character", "Holds one moment of the sound as an endless drone while triggered.",
           [] { return std::make_unique<SpectralFreezeNode>(); });

    // Control values (D40): numbers that change over time, on square ports.
    plain ("ctl_value", "Value", "Control", "A fixed number (with glide) to drive control inputs.", [] { return std::make_unique<ValueNode>(); });
    plain ("ctl_lfo", "LFO", "Control", "A value that swings between two numbers: sine, triangle, saw, square, random.",
           [] { return std::make_unique<LfoNode>(); });
    plain ("ctl_envelope", "Envelope Follower", "Control", "How loud the audio is, as a value (0..1 or dB).",
           [] { return std::make_unique<EnvelopeFollowerNode>(); });
    plain ("ctl_pitch", "Pitch Follower", "Control", "The pitch of a voice or instrument as a value (Hz or note), plus Voiced 0/1.",
           [] { return std::make_unique<PitchFollowerNode>(); });
    plain ("ctl_map", "Map Range", "Control", "Turns one range into another, e.g. pitch 80-400 Hz into a direction -90..90 degrees.",
           [] { return std::make_unique<MapRangeNode>(); });
    plain ("ctl_math", "Math", "Control", "Adds, subtracts, multiplies, min / max... two values.", [] { return std::make_unique<ControlMathNode>(); });
    plain ("ctl_smooth", "Smooth", "Control", "Glides or speed-limits a value (angles take the short way round).",
           [] { return std::make_unique<SmoothNode>(); });
    plain ("ctl_from_trigger", "Trigger to Value", "Control", "One value while a trigger is on, another while it's off, with ramps.",
           [] { return std::make_unique<TriggerToValueNode>(); });
    plain ("ctl_hold", "Sample & Hold", "Control", "Holds its input's value each time a trigger arrives.",
           [] { return std::make_unique<SampleHoldNode>(); });
    plain ("ctl_random", "Random Value", "Control", "A new random value on each trigger or every few seconds.",
           [] { return std::make_unique<RandomValueNode>(); });
    plain ("trig_value", "Value Trigger", "Trigger", "On while a control value is above (or below) a threshold.",
           [] { return std::make_unique<ValueTriggerNode>(); });
    plain ("ctl_gain", "Controlled Volume", "Control", "Audio volume set by a control value (multiplier or dB). Zero latency.",
           [] { return std::make_unique<ControlGainNode>(); });
    plain ("ctl_filter", "Sweep Filter", "Control", "A resonant filter whose cutoff a control value can sweep. Zero latency.",
           [] { return std::make_unique<SweepFilterNode>(); });
    plain ("tone", "Tone Generator", "Source", "Test tones and noise; the pitch can come from a control value.",
           [] { return std::make_unique<ToneGeneratorNode>(); });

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
