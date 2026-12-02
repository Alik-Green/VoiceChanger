#pragma once

#include "IAudioNode.h"
#include "NodeGraph.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace vc {

class IDeviceInputNode;
class IDeviceOutputNode;

/**
    A NodeGraph compiled into a flat execution plan for the audio thread.

    - Steps run in topological order. Every buffer is allocated at compile time;
      process() never allocates, locks or does I/O.
    - Single-input nodes process IN PLACE when their input buffer has no later
      readers, so a linear chain runs in one buffer with no copies.
    - The final buffer aliases the device output when possible, so Tier A costs
      one copy (device in -> device out), the same as a plain passthrough.
    - A node whose canSkip() is true is skipped entirely: no processing, no
      latency. (An in-place skipped node costs nothing at all.)
    - Several connections into one input port are summed into a scratch buffer.
    - Latency is the CRITICAL (longest) path from inputs to outputs, not a sum.
    - Control wires (PortKind::control, D40) use audio buffers but, like
      trigger wires, only order execution: no latency, no alignment. An
      unwired input has AudioView::connected == false.
    - Trigger wires (PortKind::event) carry EventBuffers, not audio: they
      order execution (a detector runs before the action it drives, so an
      event acts in the same block) but never count for latency or alignment.
    - Latency ALIGNMENT: where paths that share a source (e.g. the mic split into
      a dry and a pitched branch) meet again, the faster ones are delayed by the
      difference, so they line up sample-exactly (no comb filtering / flam).
      The amount follows the nodes' CURRENT latency every block (a bypassed
      pitch shifter needs no compensation), with a short crossfade when it
      changes. Unrelated sources (mic vs soundboard) are never delayed for
      each other. Creative delay (echo time) is never compensated.

    A plan holds shared_ptrs to its nodes, so nodes outlive any plan that may
    still be running. Plans are created and destroyed on the message thread
    (see GraphEngine).
*/
class CompiledPlan
{
public:
    using NodeMap = std::map<std::string, std::shared_ptr<IAudioNode>>;

    /** Nodes must already be prepared for (sampleRate, >= maxBlockSize). */
    static std::unique_ptr<CompiledPlan> compile (const NodeGraph& graph, const NodeMap& nodes,
                                                  int maxBlockSize, std::string* error = nullptr);

    /** REAL-TIME CRITICAL. Runs the plan for one device block (numSamples <= maxBlockSize).
        `in` / `out` are the device channel arrays (may be null / differ in channel count). */
    void process (const float* const* in, int numIn, float* const* out, int numOut, int numSamples) noexcept;

    /** Critical-path latency with the nodes' CURRENT state (skipped nodes count 0). Any thread. */
    int computeLatencySamples() const noexcept;

    /** For each node with several incoming paths, the latency mismatch between
        its fastest and slowest path (before alignment). Message thread. */
    struct CompensationInfo { std::string nodeId; int mismatchSamples = 0; };
    std::vector<CompensationInfo> computeCompensationReport() const;

    /** Alignment delays the audio thread applied in its last block, one per
        compensated connection. Any thread (atomics). */
    struct EdgeDelay { Connection connection; int samples = 0; };
    std::vector<EdgeDelay> getAppliedAlignment() const;
    int getNumAlignedConnections() const noexcept { return (int) slots.size(); }

    /** Longest alignment delay a connection can get (samples). */
    static constexpr int kMaxAlignmentSamples = 65536 - 8192 - 1;
    /** Crossfade length when an alignment delay changes (samples). */
    static constexpr int kAlignmentFadeSamples = 128;

    int getMaxBlockSize() const noexcept { return maxBlock; }
    int getNumBuffers() const noexcept { return numBuffers; }
    int getNumSteps() const noexcept { return (int) steps.size(); }
    bool aliasesDeviceOutput() const noexcept { return aliasBuffer >= 0; }
    /** Ids of nodes in execution order (diagnostics/tests). */
    const std::vector<std::string>& getExecutionOrder() const noexcept { return order; }
    /** Whether step i writes its output 0 into its input 0 buffer. */
    bool isStepInPlace (int i) const noexcept { return steps[(size_t) i].inPlace; }

private:
    CompiledPlan() = default;

    struct Step
    {
        IAudioNode* node = nullptr;
        std::vector<AudioView> inputs, outputs;
        std::vector<int> inputBuffer, outputBuffer;
        std::vector<std::vector<int>> sumSources;   // per input port; non-empty => summed
        std::vector<int> clearInputs;               // unconnected input ports
        std::vector<int> sourceSteps;               // for latency (incoming AUDIO steps)
        bool isOutput = false;
        bool inPlace = false;

        // Trigger events (D23). Per port; -1 / empty for audio ports.
        bool hasEvents = false;
        std::vector<int> evOut;                      // [out port] -> eventPool index
        std::vector<std::vector<int>> evInSources;   // [in port] -> source eventPool indices
        std::vector<int> evInMerge;                  // [in port] -> merge buffer (several sources) or -1
        std::vector<const EventBuffer*> evInPtrs;
        std::vector<EventBuffer*> evOutPtrs;
        EventIo eventIo;
    };

    void bindViews();
    void runAlignment (size_t stepIndex, int numSamples) noexcept;

    /** One compensated connection: its source buffer is written into a delay
        line and read back `delay` samples later into its own buffer. */
    struct AlignSlot
    {
        static constexpr int capacity = 65536;   // power of two
        Connection connection;
        int step = 0;                 // owning (destination) step
        int srcStep = 0, srcBuffer = 0, dstBuffer = 0;
        std::vector<int> peers;       // slots at the same step sharing a source
        std::vector<float> line;      // kGraphChannels * capacity
        int writePos = 0;
        int delay = 0, prevDelay = 0, fadePos = kAlignmentFadeSamples;
        long long silentAge = 1LL << 40;
        bool primed = false;          // first block of a fresh plan: no fade
        std::atomic<int> applied { 0 };
    };
    std::vector<std::unique_ptr<AlignSlot>> slots;
    std::vector<std::vector<int>> slotsOfStep;   // [step] -> slot indices
    std::vector<int> latScratch;                 // per step, audio thread

    std::vector<std::shared_ptr<IAudioNode>> keepAlive;
    std::vector<Step> steps;
    std::vector<std::string> order;
    std::vector<IDeviceInputNode*> deviceInputs;
    std::vector<IDeviceOutputNode*> deviceOutputs;

    int maxBlock = 0;
    int numBuffers = 0;
    int aliasBuffer = -1;
    std::vector<float> pool;          // numBuffers * channels * maxBlock
    std::vector<float*> ownedPtrs;    // [buffer * channels + c] -> pool
    std::vector<float*> livePtrs;     // what views see (aliased buffer -> device out)
    std::vector<char> bufferSilent;
    std::vector<EventBuffer> eventPool;   // allocated at compile time, never resized
    void bindEvents();
};

} // namespace vc
