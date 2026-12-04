#pragma once

#include "NodeGraph.h"

#include <string>
#include <vector>

namespace vc::maingraph {

/**
    The main graph (D38): ONE graph runs everything. Channel nodes ("input",
    "channel" property = a source id: "in_1" the microphone, "master",
    "app_2"...) sit on the left, Output nodes ("output", "output" property =
    "out_1" the main output / virtual mic, "out_2" headphones...) on the right,
    and everything in between is effects and subgraphs. Graphs from My
    Library become subgraph definitions in it ("Deep Voice" is a subgraph).

    Pure data helpers, message thread.
*/

/** Id of the subgraph instance voice hotkeys and triggers switch (Mic -> Voice -> Virtual mic). */
inline constexpr const char* voiceNodeId = "voice";

/** The source a Channel node reads ("in_1" when unset) / the output an Output node writes ("out_1"). */
std::string sourceOf (const NodeSpec& n);
std::string outputOf (const NodeSpec& n);

/** The voice of a fresh install, as a subgraph definition: In -> Mixer (+ Soundboard) -> Limiter -> Out. */
NodeGraph defaultVoiceGraph();

/** Fresh install: Microphone -> Voice -> out_1; Master -> `appsOutput` (none if empty). */
NodeGraph buildDefault (const std::string& appsOutput);

/** Adds a standalone graph (a My Library graph, an old channel graph) to `main` as a
    subgraph definition named `name` (nested definitions are copied under fresh ids).
    Its microphone node becomes the definition's input, its Output its output.
    Returns the new definition id. */
std::string addAsDefinition (NodeGraph& main, const NodeGraph& standalone, const std::string& name);

/** The same as a paste-able clip: one "subgraph" node using the definition plus the definitions. */
NodeGraph asSubgraphClip (const NodeGraph& standalone, const std::string& name);

/** A definition of `main` as a standalone graph (Microphone -> ... -> Output), for My Library. */
NodeGraph definitionAsGraph (const NodeGraph& main, const std::string& defId);

/** Points instance `nodeId` at a new definition made from `standalone`; the old definition is
    removed if nothing else uses it. False if `nodeId` isn't a subgraph instance. */
bool replaceDefinition (NodeGraph& main, const std::string& nodeId, const NodeGraph& standalone, const std::string& name);

/** Makes `standalone` the voice: replaces the Voice subgraph's definition, or (when the user
    removed it) adds a Voice subgraph between the microphone and the main output. Either way the
    microphone feeds it afterwards (this also undoes the fail-safe). False if the "voice" node
    exists but isn't a subgraph. */
bool setVoice (NodeGraph& main, const NodeGraph& standalone, const std::string& name);

/** Where a source is heard: every output its nodes reach (top level, through any nodes). */
struct Route
{
    std::string output;
    bool direct = false;   // a wire straight from the channel node to the Output node
};
std::vector<Route> routesFrom (const NodeGraph& main, const std::string& sourceId);
bool reachesAnOutput (const NodeGraph& main, const std::string& sourceId);

/** D41: makes sure the main graph has its ONE Soundboard input (a Channel node,
    "channel" = "soundboard") and that every soundboard sound goes through it.
    Older graphs are migrated: Soundboard nodes at the top level are merged
    into it (their wires move over); Soundboard nodes inside subgraphs are
    removed and the Soundboard input is wired to each output those subgraphs
    reach. Returns true if `main` changed. */
bool ensureSoundboardInput (NodeGraph& main);

/** Channel / Output nodes of a channel at the top level. */
std::vector<std::string> nodesOf (const NodeGraph& main, const std::string& channelId);
/** Adds a node for a channel (sources on the left, outputs on the right). Returns its id. */
std::string addChannelNode (NodeGraph& main, const std::string& channelId);
/** Removes the channel's nodes (and their wires) everywhere. */
void removeChannelNodes (NodeGraph& main, const std::string& channelId);

/** A direct wire source -> output (adding the nodes if missing), or removes the direct wires.
    Returns false when nothing could change. */
bool setDirectRoute (NodeGraph& main, const std::string& sourceId, const std::string& outputId, bool on);

/** Top-level node id for a new node of `type`, unique in `main` ("in_1", "out_2" for channels). */
std::string freeNodeId (const NodeGraph& main, const std::string& preferred);

} // namespace vc::maingraph
