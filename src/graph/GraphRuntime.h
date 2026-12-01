#pragma once

#include "GraphEngine.h"
#include "NodeGraph.h"
#include "NodeRegistry.h"

#include <map>
#include <memory>
#include <string>

namespace vc {

/**
    Message-thread owner of the live graph: the NodeGraph data model, the node
    instances, and the GraphEngine the audio callback runs.

    setGraph() keeps existing node instances whose id and type are unchanged
    (so their parameters and filter state survive edits), creates and prepares
    new ones, compiles a plan and hands it to the engine with an atomic swap.
*/
class GraphRuntime
{
public:
    explicit GraphRuntime (const NodeRegistry& registry = builtinNodeRegistry(), NodeContext context = {});

    /** Message thread, device stopped (or before start). Re-prepares every node. */
    void prepare (double sampleRate, int maxBlockSize);

    /** Message thread. Returns an error string, empty on success (old plan keeps running on error). */
    std::string setGraph (const NodeGraph& graph);

    /** REAL-TIME CRITICAL: forward from the audio callback. */
    void process (const float* const* in, int numIn, float* const* out, int numOut, int numSamples) noexcept
    {
        engine.process (in, numIn, out, numOut, numSamples);
    }

    /** Message thread: free retired plans. Call from a UI timer. */
    void collectGarbage() { engine.collectGarbage(); }

    const NodeGraph& getGraph() const noexcept { return graph; }
    /** What actually runs: the graph with subgraph instances expanded
        (GraphFlatten). Node ids inside instances are "<instance>/<inner>". */
    const NodeGraph& getFlatGraph() const noexcept { return flat; }
    /** "<instance>/" (nested: "a/b/") of the first instance of definition
        `defId`, "" if it isn't used. Live values of a definition's nodes are
        read from (and edited on) that instance. */
    std::string firstInstancePrefix (const std::string& defId) const;
    /** Message thread (UI timer): copies the values of each definition's
        first instance to its other instances, so edits made on the live
        nodes of one instance reach them all. */
    void syncSubgraphInstances();
    /** The graph with every node's CURRENT parameter values and bypass state (for saving). */
    NodeGraph snapshotGraph() const;
    std::shared_ptr<IAudioNode> getNode (const std::string& id) const;
    template <typename T> std::shared_ptr<T> getNodeAs (const std::string& id) const
    {
        return std::dynamic_pointer_cast<T> (getNode (id));
    }

    /** Critical-path algorithmic latency of the current plan, in samples. */
    int getLatencySamples() const noexcept;
    const CompiledPlan* getPlan() const noexcept { return engine.getLatestPlan(); }
    const GraphEngine& getEngine() const noexcept { return engine; }
    bool isPrepared() const noexcept { return prepared; }

    /** Same node ids/types and the same connections (values and positions ignored). */
    static bool sameStructure (const NodeGraph& a, const NodeGraph& b);
    double getSampleRate() const noexcept { return sampleRate; }

private:
    const NodeRegistry& registry;
    NodeContext context;
    GraphEngine engine;
    NodeGraph graph;
    NodeGraph flat;
    std::map<std::string, std::vector<std::string>> subgraphInstances;
    std::map<std::string, std::shared_ptr<IAudioNode>> instances;
    double sampleRate = 48000.0;
    int maxBlock = 512;
    bool prepared = false;
};

/** Fixed node ids of the voice graph (see VoiceChain.h). Effects in between
    have ids like "eq_1". */
namespace chain {
inline constexpr const char* mic = "mic";
inline constexpr const char* mixer = "mixer";
inline constexpr const char* soundboard = "sb";
inline constexpr const char* limiter = "limiter";
inline constexpr const char* out = "out";
} // namespace chain

/** The default voice: Mic -> Mixer(+Soundboard) -> Limiter -> Out with no
    effects (bit-exact, zero latency). Same as voice::buildGraph ({}). */
NodeGraph buildStageOneGraph (const NodeRegistry& registry = builtinNodeRegistry());

} // namespace vc
