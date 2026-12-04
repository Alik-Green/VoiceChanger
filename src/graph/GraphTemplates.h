#pragma once

#include "NodeGraph.h"
#include "NodeRegistry.h"

#include <string>
#include <vector>

namespace vc {

/** A ready-made graph to start from in the Graph editor ("New from template"). */
struct GraphTemplate
{
    std::string id;
    std::string name;
    std::string description;
    NodeGraph graph;
};

/**
    Built-in templates. Each one passes GraphRules without errors and uses the
    standard fixed node ids (mic, mixer, sb, limiter, out) so mixer / limiter
    values carry over. Parameter values are estimates (like the starter voices).

      chain        Simple chain: Mic -> Mixer (+ Soundboard) -> Limiter -> Out
      harmony      Dry voice + a fifth above, blended (dry path auto-aligned)
      monster      Two pitch shifts (-5 and -12 st) summed: thick, low voice
      robot_blend  Robot and a slightly lowered voice, blended
      slapback     Voice + a 90 ms slapback copy (Delay at Mix 100 %)
      reverb_send  Dry voice + 100 % wet reverb, blended
      clap_sound / keyword_sound / high_pitch_robot   trigger examples (D23)
      clean_voice  Hum remover, voice isolation, de-esser, compressor
      left_ear / pitch_direction / circling / fly_by / looper / freeze_drone
                   stereo, HRTF 3D and creative examples (D40)
*/
const std::vector<GraphTemplate>& graphTemplates (const NodeRegistry& registry = builtinNodeRegistry());
/** The Graph editor's "New > Clear" graph: just Microphone -> Output (ids
    mic / out). Passes GraphRules without errors. */
NodeGraph blankGraph();

/** A ready-made subgraph to insert (Add menu > Subgraphs). Its definition id
    is replaced by a fresh one when inserted. */
struct SubgraphTemplate
{
    std::string id;
    std::string name;
    std::string description;
    SubgraphDef def;
};
const std::vector<SubgraphTemplate>& subgraphTemplates();

const GraphTemplate* findGraphTemplate (const std::string& id, const NodeRegistry& registry = builtinNodeRegistry());

} // namespace vc
