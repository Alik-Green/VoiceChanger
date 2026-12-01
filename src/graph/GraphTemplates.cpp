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
    if (registry.find ("soundboard_source") != nullptr)
    {
        g.addNode (chain::soundboard, "soundboard_source", mx - colW, rowH * 2.0f);
        g.connect (chain::soundboard, 0, chain::mixer, 1);
    }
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
                       node (g, "offset_1", "offset", 1.0f, 0.9f, { { "time_ms", 90.0f } });
                       node (g, "gain_1", "gain", 2.0f, 0.9f, { { "gain_db", -8.0f } });
                       node (g, "add_1", "add", 3.0f, 0.0f);
                       g.connect (chain::mic, 0, "add_1", 0);
                       g.connect (chain::mic, 0, "offset_1", 0);
                       g.connect ("offset_1", 0, "gain_1", 0);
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
    return t;
}

} // namespace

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
