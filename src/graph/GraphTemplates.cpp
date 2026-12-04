#include "GraphTemplates.h"

#include "GraphRuntime.h"
#include "VoiceChain.h"

namespace vc {

namespace {

constexpr float colW = 168.0f, rowH = 96.0f;

/** Mic at column 0, the branch in columns 1..3, Mixer / Limiter / Out after it
    and the Soundboard below the mixer. `body` adds nodes between "mic" and the
    returned node id (which feeds the mixer). */
template <typename Body>
NodeGraph build (const NodeRegistry& registry, int bodyColumns, Body body)
{
    NodeGraph g;
    g.addNode (chain::mic, "input", 0.0f, 0.0f);
    const std::string last = body (g);
    const float mx = colW * (float) (bodyColumns + 1);
    g.addNode (chain::mixer, "mixer", mx, 0.0f);
    g.connect (last, 0, chain::mixer, 0);
    (void) registry;   // D41: the soundboard is the main graph's Soundboard input
    g.addNode (chain::limiter, "limiter", mx + colW, 0.0f);
    g.addNode (chain::out, "output", mx + colW * 2.0f, 0.0f);
    g.connect (chain::mixer, 0, chain::limiter, 0);
    g.connect (chain::limiter, 0, chain::out, 0);
    return g;
}

NodeSpec& node (NodeGraph& g, const std::string& id, const std::string& type, float col, float row,
                std::map<std::string, float> params = {})
{
    auto& n = g.addNode (id, type, colW * col, rowH * row);
    n.params = std::move (params);
    return n;
}

std::vector<GraphTemplate> makeTemplates (const NodeRegistry& r)
{
    std::vector<GraphTemplate> t;

    t.push_back ({ "chain", "Simple chain", "Microphone, mixer with the soundboard, limiter, output. Add effects in between.",
                   build (r, 0, [] (NodeGraph&) { return std::string (chain::mic); }) });

    t.push_back ({ "harmony", "Harmony", "Your voice plus a copy a fifth higher. The dry path is delayed automatically to line up with the pitch shift.",
                   build (r, 2, [] (NodeGraph& g)
                   {
                       node (g, "pitch_shift_1", "pitch_shift", 1.0f, 0.9f, { { "semitones", 7.0f }, { "preserve_formants", 1.0f } });
                       node (g, "blend_1", "blend", 2.0f, 0.0f, { { "mix", 40.0f } });
                       g.connect (chain::mic, 0, "blend_1", 0);
                       g.connect (chain::mic, 0, "pitch_shift_1", 0);
                       g.connect ("pitch_shift_1", 0, "blend_1", 1);
                       return std::string ("blend_1");
                   }) });

    t.push_back ({ "monster", "Monster duo", "Two pitch shifts (-5 and -12 semitones) summed for a thick, low voice. No dry voice.",
                   build (r, 3, [] (NodeGraph& g)
                   {
                       node (g, "pitch_shift_1", "pitch_shift", 1.0f, -0.9f, { { "semitones", -5.0f } });
                       node (g, "pitch_shift_2", "pitch_shift", 1.0f, 0.9f, { { "semitones", -12.0f } });
                       node (g, "add_1", "add", 2.0f, 0.0f);
                       node (g, "gain_1", "gain", 3.0f, 0.0f, { { "gain_db", -5.0f } });
                       g.connect (chain::mic, 0, "pitch_shift_1", 0);
                       g.connect (chain::mic, 0, "pitch_shift_2", 0);
                       g.connect ("pitch_shift_1", 0, "add_1", 0);
                       g.connect ("pitch_shift_2", 0, "add_1", 1);
                       g.connect ("add_1", 0, "gain_1", 0);
                       return std::string ("gain_1");
                   }) });

    t.push_back ({ "robot_blend", "Robot blend", "A robot voice blended with your voice lowered by 3 semitones.",
                   build (r, 2, [] (NodeGraph& g)
                   {
                       node (g, "pitch_shift_1", "pitch_shift", 1.0f, -0.9f, { { "semitones", -3.0f } });
                       node (g, "robot_1", "robot", 1.0f, 0.9f);
                       node (g, "blend_1", "blend", 2.0f, 0.0f, { { "mix", 55.0f } });
                       g.connect (chain::mic, 0, "pitch_shift_1", 0);
                       g.connect (chain::mic, 0, "robot_1", 0);
                       g.connect ("pitch_shift_1", 0, "blend_1", 0);
                       g.connect ("robot_1", 0, "blend_1", 1);
                       return std::string ("blend_1");
                   }) });

    t.push_back ({ "slapback", "Slapback double", "Your voice plus a quieter copy 90 ms later, like an old radio studio.",
                   build (r, 3, [] (NodeGraph& g)
                   {
                       node (g, "delay_1", "delay", 1.0f, 0.9f, { { "time_ms", 90.0f }, { "feedback", 0.0f }, { "mix", 100.0f } });
                       node (g, "gain_1", "gain", 2.0f, 0.9f, { { "gain_db", -8.0f } });
                       node (g, "add_1", "add", 3.0f, 0.0f);
                       g.connect (chain::mic, 0, "add_1", 0);
                       g.connect (chain::mic, 0, "delay_1", 0);
                       g.connect ("delay_1", 0, "gain_1", 0);
                       g.connect ("gain_1", 0, "add_1", 1);
                       return std::string ("add_1");
                   }) });

    t.push_back ({ "reverb_send", "Reverb send", "Dry voice blended with a fully wet reverb: more control than the reverb's own mix.",
                   build (r, 2, [] (NodeGraph& g)
                   {
                       node (g, "reverb_1", "reverb", 1.0f, 0.9f, { { "mix", 100.0f }, { "size", 70.0f } });
                       node (g, "blend_1", "blend", 2.0f, 0.0f, { { "mix", 30.0f } });
                       g.connect (chain::mic, 0, "blend_1", 0);
                       g.connect (chain::mic, 0, "reverb_1", 0);
                       g.connect ("reverb_1", 0, "blend_1", 1);
                       return std::string ("blend_1");
                   }) });
    // 0.3.0: triggers ("if this happens, do that") and voice isolation.
    t.push_back ({ "clap_sound", "Clap to play a sound", "Clap or snap your fingers and a soundboard sound plays. Choose the sound in the Play Sound node.",
                   build (r, 1, [] (NodeGraph& g)
                   {
                       node (g, "trig_onset_1", "trig_onset", 1.0f, 0.0f, { { "kind", 1.0f } });
                       node (g, "act_sound_1", "act_sound", 3.0f, 1.2f);   // clear of the Soundboard wire
                       g.connect (chain::mic, 0, "trig_onset_1", 0);
                       g.connect ("trig_onset_1", 1, "act_sound_1", 0);
                       return std::string ("trig_onset_1");
                   }) });
    t.push_back ({ "keyword_sound", "Say a word to play a sound", "Say the keyword (\"banana\" to start with) and a soundboard sound plays. Runs on your PC, nothing is uploaded.",
                   build (r, 1, [] (NodeGraph& g)
                   {
                       node (g, "trig_keyword_1", "trig_keyword", 1.0f, 0.0f).props["keyword"] = "banana";
                       node (g, "act_sound_1", "act_sound", 3.0f, 1.2f);   // clear of the Soundboard wire
                       g.connect (chain::mic, 0, "trig_keyword_1", 0);
                       g.connect ("trig_keyword_1", 1, "act_sound_1", 0);
                       return std::string ("trig_keyword_1");
                   }) });
    t.push_back ({ "high_pitch_robot", "Robot when you squeak", "Your normal voice; go above 400 Hz and it switches to a robot until you come back down.",
                   build (r, 3, [] (NodeGraph& g)
                   {
                       node (g, "trig_pitch_1", "trig_pitch", 1.0f, 0.0f, { { "freq_hz", 400.0f } });
                       node (g, "robot_1", "robot", 2.0f, 0.9f);
                       node (g, "act_switch_1", "act_switch", 3.0f, 0.0f);
                       g.connect (chain::mic, 0, "trig_pitch_1", 0);
                       g.connect ("trig_pitch_1", 0, "act_switch_1", 0);
                       g.connect ("trig_pitch_1", 0, "robot_1", 0);
                       g.connect ("robot_1", 0, "act_switch_1", 1);
                       g.connect ("trig_pitch_1", 1, "act_switch_1", 2);
                       return std::string ("act_switch_1");
                   }) });
    t.push_back ({ "clean_voice", "Studio-clean voice", "Hum remover, neural voice isolation (keyboard, fans, traffic gone), de-esser and compressor.",
                   build (r, 4, [] (NodeGraph& g)
                   {
                       node (g, "hum_remover_1", "hum_remover", 1.0f, 0.0f);
                       node (g, "voice_isolation_1", "voice_isolation", 2.0f, 0.0f);
                       node (g, "de_esser_1", "de_esser", 3.0f, 0.0f);
                       node (g, "compressor_1", "compressor", 4.0f, 0.0f);
                       g.connect (chain::mic, 0, "hum_remover_1", 0);
                       g.connect ("hum_remover_1", 0, "voice_isolation_1", 0);
                       g.connect ("voice_isolation_1", 0, "de_esser_1", 0);
                       g.connect ("de_esser_1", 0, "compressor_1", 0);
                       return std::string ("compressor_1");
                   }) });

    // 0.8.0 (D40): stereo, 3D sound, control values, creative nodes.
    t.push_back ({ "left_ear", "Only in the left ear", "Your voice comes out of the left side only (the Channels node; pick right, swap, mono...).",
                   build (r, 1, [] (NodeGraph& g)
                   {
                       node (g, "channels_1", "channels", 1.0f, 0.0f, { { "mode", 0.0f } });
                       g.connect (chain::mic, 0, "channels_1", 0);
                       return std::string ("channels_1");
                   }) });
    t.push_back ({ "pitch_direction", "Pitch picks the direction", "Low notes come from your left, high notes from your right: Pitch follower -> Map range -> 3D panner (HRTF, best on headphones).",
                   build (r, 3, [] (NodeGraph& g)
                   {
                       node (g, "ctl_pitch_1", "ctl_pitch", 1.0f, 1.0f, { { "idle", 200.0f } });
                       node (g, "ctl_map_1", "ctl_map", 2.0f, 1.0f, { { "in_min", 90.0f }, { "in_max", 350.0f }, { "out_min", -90.0f }, { "out_max", 90.0f }, { "curve", 3.0f } });
                       node (g, "panner_3d_1", "panner_3d", 3.0f, 0.0f, { { "glide", 120.0f } });
                       g.connect (chain::mic, 0, "ctl_pitch_1", 0);
                       g.connect ("ctl_pitch_1", 0, "ctl_map_1", 0);
                       g.connect ("ctl_map_1", 0, "panner_3d_1", 1);
                       g.connect (chain::mic, 0, "panner_3d_1", 0);
                       return std::string ("panner_3d_1");
                   }) });
    t.push_back ({ "circling", "Circling around your head", "Your voice flies around you once every 5 seconds: an LFO turns the 3D panner. Best on headphones.",
                   build (r, 2, [] (NodeGraph& g)
                   {
                       node (g, "ctl_lfo_1", "ctl_lfo", 1.0f, 1.0f, { { "shape", 2.0f }, { "rate", 0.2f }, { "from", -180.0f }, { "to", 180.0f } });
                       node (g, "panner_3d_1", "panner_3d", 2.0f, 0.0f, { { "glide", 0.0f } });
                       g.connect ("ctl_lfo_1", 0, "panner_3d_1", 1);
                       g.connect (chain::mic, 0, "panner_3d_1", 0);
                       return std::string ("panner_3d_1");
                   }) });
    t.push_back ({ "fly_by", "Siren fly-by", "Your voice passes by left to right with a Doppler pitch bend, every 4 seconds.",
                   build (r, 4, [] (NodeGraph& g)
                   {
                       node (g, "ctl_lfo_1", "ctl_lfo", 1.0f, 1.2f, { { "shape", 0.0f }, { "rate", 0.25f }, { "from", -90.0f }, { "to", 90.0f } });
                       node (g, "ctl_math_1", "ctl_math", 2.0f, 1.2f, { { "op", 7.0f } });   // |direction| = distance-ish
                       node (g, "doppler_1", "doppler", 3.0f, 0.0f, { { "max", 100.0f } });
                       node (g, "panner_3d_1", "panner_3d", 4.0f, 0.0f, { { "glide", 0.0f } });
                       g.connect ("ctl_lfo_1", 0, "ctl_math_1", 0);
                       g.connect ("ctl_math_1", 0, "doppler_1", 1);
                       g.connect ("ctl_lfo_1", 0, "panner_3d_1", 1);
                       g.connect (chain::mic, 0, "doppler_1", 0);
                       g.connect ("doppler_1", 0, "panner_3d_1", 0);
                       return std::string ("panner_3d_1");
                   }) });
    t.push_back ({ "looper", "Loop yourself", "Press Record to start a loop, press it again and it repeats under your voice. Press Stop to end it.",
                   build (r, 2, [] (NodeGraph& g)
                   {
                       node (g, "trig_button_1", "trig_button", 0.0f, 1.2f).props["name"] = "Record";
                       node (g, "trig_button_2", "trig_button", 0.0f, 2.2f).props["name"] = "Stop";
                       node (g, "looper_1", "looper", 2.0f, 0.0f, { { "mode", 1.0f } });
                       g.connect (chain::mic, 0, "looper_1", 0);
                       g.connect ("trig_button_1", 0, "looper_1", 1);
                       g.connect ("trig_button_2", 0, "looper_1", 2);
                       return std::string ("looper_1");
                   }) });
    t.push_back ({ "freeze_drone", "Freeze a note", "Press the button and the sound of that moment hangs on as a drone while you keep talking over it. Press again to let go.",
                   build (r, 2, [] (NodeGraph& g)
                   {
                       node (g, "trig_button_1", "trig_button", 0.0f, 1.2f).props["name"] = "Freeze";
                       node (g, "trig_toggle_1", "trig_toggle", 1.0f, 1.2f);
                       node (g, "freeze_1", "freeze", 2.0f, 0.0f, { { "mix", 50.0f } });
                       g.connect (chain::mic, 0, "freeze_1", 0);
                       g.connect ("trig_button_1", 0, "trig_toggle_1", 0);
                       g.connect ("trig_toggle_1", 0, "freeze_1", 1);
                       return std::string ("freeze_1");
                   }) });
    return t;
}

SubgraphDef chainDef (const std::string& id, const std::string& name,
                      std::vector<std::pair<std::string, std::map<std::string, float>>> fx)
{
    SubgraphDef d;
    d.id = id;
    d.name = name;
    d.nodes.push_back ({ "sub_in_1", "sub_in", {}, { { "name", "Voice" } }, 0.0f, 0.0f });
    std::string prev = "sub_in_1";
    for (size_t i = 0; i < fx.size(); ++i)
    {
        const auto nid = fx[i].first + "_1";
        d.nodes.push_back ({ nid, fx[i].first, fx[i].second, {}, colW * (float) (i + 1), 0.0f });
        d.connections.push_back ({ { prev, 0 }, { nid, 0 } });
        prev = nid;
    }
    d.nodes.push_back ({ "sub_out_1", "sub_out", {}, { { "name", "Voice" } }, colW * (float) (fx.size() + 1), 0.0f });
    d.connections.push_back ({ { prev, 0 }, { "sub_out_1", 0 } });
    return d;
}

std::vector<SubgraphTemplate> makeSubgraphTemplates()
{
    std::vector<SubgraphTemplate> t;
    t.push_back ({ "walkie", "Walkie-talkie", "Radio band, a little grit and a squelch gate.",
                   chainDef ("walkie", "Walkie-talkie", { { "radio", { { "preset", 2.0f } } }, { "distortion", { { "drive_db", 8.0f }, { "mix", 40.0f } } }, { "gate", {} } }) });
    t.push_back ({ "giant", "Giant", "Deep pitch, formants down, a big room.",
                   chainDef ("giant", "Giant", { { "pitch_shift", { { "semitones", -7.0f } } }, { "reverb", { { "size", 85.0f }, { "mix", 25.0f } } } }) });
    t.push_back ({ "alien", "Alien", "Ring modulator and a slow phaser.",
                   chainDef ("alien", "Alien", { { "ring_mod", { { "freq_hz", 90.0f } } }, { "phaser", { { "rate_hz", 0.3f } } } }) });
    t.push_back ({ "cleanup", "Clean-up", "Hum remover, voice isolation, de-esser.",
                   chainDef ("cleanup", "Clean-up", { { "hum_remover", {} }, { "voice_isolation", {} }, { "de_esser", {} } }) });
    {
        // A trigger subgraph: audio in, trigger out (loud AND high = a scream).
        SubgraphDef d;
        d.id = "scream";
        d.name = "Scream detector";
        d.nodes.push_back ({ "sub_in_1", "sub_in", {}, { { "name", "Voice" } }, 0.0f, 0.0f });
        d.nodes.push_back ({ "trig_level_1", "trig_level", { { "threshold_db", -12.0f } }, {}, colW, -rowH * 0.6f });
        d.nodes.push_back ({ "trig_pitch_1", "trig_pitch", { { "freq_hz", 450.0f } }, {}, colW, rowH * 0.6f });
        d.nodes.push_back ({ "trig_logic_1", "trig_logic", {}, {}, colW * 2.0f, 0.0f });
        d.nodes.push_back ({ "sub_out_1", "sub_out", { { "signal", 1.0f } }, { { "name", "Scream" } }, colW * 3.0f, 0.0f });
        d.connections = { { { "sub_in_1", 0 }, { "trig_level_1", 0 } }, { { "sub_in_1", 0 }, { "trig_pitch_1", 0 } },
                          { { "trig_level_1", 1 }, { "trig_logic_1", 0 } }, { { "trig_pitch_1", 1 }, { "trig_logic_1", 1 } },
                          { { "trig_logic_1", 0 }, { "sub_out_1", 0 } } };
        t.push_back ({ "scream", "Scream detector", "Fires when you are loud AND high-pitched (Level + Pitch + AND).", d });
    }
    // 0.8.0: put these between an app channel (a game, music) and an output.
    t.push_back ({ "footsteps", "Game footsteps enhancer", "Clearer directions and punchier steps: Direction enhancer, transient shaper, multiband compressor. Put it on a game's channel.",
                   chainDef ("footsteps", "Footsteps enhancer", { { "direction_enhance", { { "amount", 220.0f }, { "keep_bass", 1.0f } } },
                                                                  { "transient", { { "attack", 40.0f } } },
                                                                  { "multiband", { { "threshold", -30.0f }, { "ratio", 3.0f } } } }) });
    t.push_back ({ "left_only", "Left ear only", "Whatever goes in comes out of the left side only.",
                   chainDef ("left_only", "Left ear only", { { "channels", { { "mode", 0.0f } } } }) });
    t.push_back ({ "headphone_room", "Speakers on headphones", "Crossfeed and a little 3D: music sounds less \"inside your head\" on headphones.",
                   chainDef ("headphone_room", "Speakers on headphones", { { "crossfeed", {} } }) });
    {
        // Where is that sound? Direction in, readout + a control value out.
        SubgraphDef d;
        d.id = "where";
        d.name = "Where is it?";
        d.nodes.push_back ({ "sub_in_1", "sub_in", {}, { { "name", "Sound" } }, 0.0f, 0.0f });
        d.nodes.push_back ({ "direction_detect_1", "direction_detect", {}, {}, colW, 0.0f });
        d.nodes.push_back ({ "sub_out_1", "sub_out", {}, { { "name", "Sound" } }, colW * 2.0f, -rowH * 0.6f });
        d.nodes.push_back ({ "sub_out_2", "sub_out", { { "signal", 2.0f } }, { { "name", "Direction" } }, colW * 2.0f, rowH * 0.6f });
        d.connections = { { { "sub_in_1", 0 }, { "direction_detect_1", 0 } }, { { "direction_detect_1", 0 }, { "sub_out_1", 0 } },
                          { { "direction_detect_1", 1 }, { "sub_out_2", 0 } } };
        t.push_back ({ "where", "Where is it? (direction)", "Detects which direction a game sound comes from and outputs it as a control value (-90 left .. 90 right).", d });
    }
    return t;
}

} // namespace

const std::vector<SubgraphTemplate>& subgraphTemplates()
{
    static const auto builtin = makeSubgraphTemplates();
    return builtin;
}

const std::vector<GraphTemplate>& graphTemplates (const NodeRegistry& registry)
{
    if (&registry == &builtinNodeRegistry())
    {
        static const auto builtin = makeTemplates (registry);
        return builtin;
    }
    static thread_local std::vector<GraphTemplate> other;
    other = makeTemplates (registry);
    return other;
}

NodeGraph blankGraph()
{
    NodeGraph g;
    g.addNode (chain::mic, "input", 0.0f, 0.0f);
    g.addNode (chain::out, "output", colW * 3.0f, 0.0f);
    g.connect (chain::mic, 0, chain::out, 0);
    return g;
}

const GraphTemplate* findGraphTemplate (const std::string& id, const NodeRegistry& registry)
{
    for (const auto& t : graphTemplates (registry))
        if (t.id == id)
            return &t;
    return nullptr;
}

} // namespace vc
