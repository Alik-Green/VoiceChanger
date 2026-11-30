#include "CompiledPlan.h"

#include "DeviceIONodes.h"

#include <algorithm>
#include <cstring>

namespace vc {

namespace {
constexpr int C = kGraphChannels;
}

std::unique_ptr<CompiledPlan> CompiledPlan::compile (const NodeGraph& graph, const NodeMap& nodes,
                                                     int maxBlockSize, std::string* error)
{
    auto fail = [error] (std::string msg) -> std::unique_ptr<CompiledPlan>
    {
        if (error != nullptr)
            *error = std::move (msg);
        return nullptr;
    };

    const auto topo = graph.topologicalOrder();
    if (! topo)
        return fail ("graph contains a cycle");

    std::unique_ptr<CompiledPlan> plan (new CompiledPlan());
    plan->maxBlock = std::max (1, maxBlockSize);

    const size_t n = graph.nodes.size();
    std::vector<int> stepOfNode (n, -1);
    for (size_t s = 0; s < topo->size(); ++s)
        stepOfNode[(size_t) (*topo)[s]] = (int) s;

    // Resolve node instances.
    std::vector<IAudioNode*> instance (n, nullptr);
    for (size_t i = 0; i < n; ++i)
    {
        auto it = nodes.find (graph.nodes[i].id);
        if (it == nodes.end() || it->second == nullptr)
            return fail ("no instance for node '" + graph.nodes[i].id + "'");
        instance[i] = it->second.get();
        plan->keepAlive.push_back (it->second);
    }

    // Validate ports and gather incoming connections per (node, input port).
    std::vector<std::vector<std::vector<std::pair<int, int>>>> incoming (n); // [node][port] -> (srcNode, srcPort)
    std::vector<std::vector<int>> lastReaderStep (n);                        // [node][outPort]
    for (size_t i = 0; i < n; ++i)
    {
        incoming[i].resize ((size_t) instance[i]->getNumInputPorts());
        lastReaderStep[i].assign ((size_t) instance[i]->getNumOutputPorts(), -1);
    }

    for (const auto& c : graph.connections)
    {
        const int a = graph.indexOf (c.from.node), b = graph.indexOf (c.to.node);
        if (a < 0 || b < 0)
            return fail ("connection references a missing node");
        if (c.from.port < 0 || c.from.port >= instance[(size_t) a]->getNumOutputPorts())
            return fail ("bad output port " + NodeGraph::formatPort (c.from, true));
        if (c.to.port < 0 || c.to.port >= instance[(size_t) b]->getNumInputPorts())
            return fail ("bad input port " + NodeGraph::formatPort (c.to, false));
        incoming[(size_t) b][(size_t) c.to.port].push_back ({ a, c.from.port });
        auto& lr = lastReaderStep[(size_t) a][(size_t) c.from.port];
        lr = std::max (lr, stepOfNode[(size_t) b]);
    }

    // Assign buffers in execution order, recycling freed ones.
    std::vector<std::vector<int>> outBuf (n);
    std::vector<int> freeList;
    int bufferCount = 0;
    auto allocate = [&]
    {
        if (! freeList.empty())
        {
            const int b = freeList.back();
            freeList.pop_back();
            return b;
        }
        return bufferCount++;
    };

    int outputNodeCount = 0;
    int outputStep = -1;

    for (size_t s = 0; s < topo->size(); ++s)
    {
        const int ni = (*topo)[s];
        IAudioNode* node = instance[(size_t) ni];
        Step step;
        step.node = node;
        const int numIn = node->getNumInputPorts();
        const int numOut = node->getNumOutputPorts();
        step.inputBuffer.assign ((size_t) numIn, -1);
        step.sumSources.resize ((size_t) numIn);

        std::vector<int> toFree;

        for (int p = 0; p < numIn; ++p)
        {
            const auto& srcs = incoming[(size_t) ni][(size_t) p];
            for (auto& [sn, sp] : srcs)
                step.sourceSteps.push_back (stepOfNode[(size_t) sn]);

            if (srcs.size() == 1)
            {
                const auto [sn, sp] = srcs[0];
                const int b = outBuf[(size_t) sn][(size_t) sp];
                step.inputBuffer[(size_t) p] = b;
                if (lastReaderStep[(size_t) sn][(size_t) sp] == (int) s)
                    toFree.push_back (b);
            }
            else
            {
                const int b = allocate();
                step.inputBuffer[(size_t) p] = b;
                toFree.push_back (b);
                if (srcs.empty())
                {
                    step.clearInputs.push_back (p);
                }
                else
                {
                    for (auto& [sn, sp] : srcs)
                    {
                        const int sb = outBuf[(size_t) sn][(size_t) sp];
                        step.sumSources[(size_t) p].push_back (sb);
                        if (lastReaderStep[(size_t) sn][(size_t) sp] == (int) s)
                            toFree.push_back (sb);
                    }
                }
            }
        }

        // Deduplicate (a source can feed two input ports of the same node).
        std::sort (toFree.begin(), toFree.end());
        toFree.erase (std::unique (toFree.begin(), toFree.end()), toFree.end());

        step.outputBuffer.assign ((size_t) numOut, -1);
        for (int q = 0; q < numOut; ++q)
        {
            if (q == 0 && numIn > 0 && node->supportsInPlace())
            {
                const int b0 = step.inputBuffer[0];
                const bool freeable = std::find (toFree.begin(), toFree.end(), b0) != toFree.end();
                const bool usedByOtherPort = std::count (step.inputBuffer.begin(), step.inputBuffer.end(), b0) > 1;
                if (freeable && ! usedByOtherPort)
                {
                    step.outputBuffer[0] = b0;
                    step.inPlace = true;
                    toFree.erase (std::find (toFree.begin(), toFree.end(), b0));
                    continue;
                }
            }
            step.outputBuffer[(size_t) q] = allocate();
        }

        for (int b : toFree)
            freeList.push_back (b);

        // Outputs nobody reads are free again after this step.
        for (int q = 0; q < numOut; ++q)
            if (lastReaderStep[(size_t) ni][(size_t) q] < 0)
                freeList.push_back (step.outputBuffer[(size_t) q]);

        outBuf[(size_t) ni] = step.outputBuffer;

        if (auto* di = dynamic_cast<IDeviceInputNode*> (node))
            plan->deviceInputs.push_back (di);
        if (auto* d = dynamic_cast<IDeviceOutputNode*> (node))
        {
            plan->deviceOutputs.push_back (d);
            step.isOutput = true;
            ++outputNodeCount;
            outputStep = (int) s;
        }

        plan->order.push_back (graph.nodes[(size_t) ni].id);
        plan->steps.push_back (std::move (step));
    }

    plan->numBuffers = std::max (1, bufferCount);

    // Alias the final buffer to the device output: allowed when there is one
    // output node with one input buffer that no later step reads or writes.
    if (outputNodeCount == 1)
    {
        const auto& os = plan->steps[(size_t) outputStep];
        if (os.inputBuffer.size() == 1)
        {
            const int b = os.inputBuffer[0];
            bool touchedLater = false;
            for (size_t s = (size_t) outputStep + 1; s < plan->steps.size(); ++s)
            {
                const auto& st = plan->steps[s];
                auto has = [b] (const std::vector<int>& v) { return std::find (v.begin(), v.end(), b) != v.end(); };
                if (has (st.inputBuffer) || has (st.outputBuffer))
                    touchedLater = true;
                for (auto& srcs : st.sumSources)
                    if (has (srcs))
                        touchedLater = true;
            }
            if (! touchedLater)
                plan->aliasBuffer = b;
        }
    }

    // Allocate storage.
    plan->pool.assign ((size_t) plan->numBuffers * C * (size_t) plan->maxBlock, 0.0f);
    plan->ownedPtrs.resize ((size_t) plan->numBuffers * C);
    for (int b = 0; b < plan->numBuffers; ++b)
        for (int c = 0; c < C; ++c)
            plan->ownedPtrs[(size_t) (b * C + c)] = plan->pool.data() + ((size_t) (b * C + c)) * (size_t) plan->maxBlock;
    plan->livePtrs = plan->ownedPtrs;
    plan->bufferSilent.assign ((size_t) plan->numBuffers, 1);
    plan->bindViews();
    return plan;
}

void CompiledPlan::bindViews()
{
    auto viewFor = [this] (int b)
    {
        AudioView v;
        v.channels = livePtrs.data() + (size_t) b * C;
        v.numChannels = C;
        return v;
    };

    for (auto& s : steps)
    {
        s.inputs.clear();
        s.outputs.clear();
        for (int b : s.inputBuffer)
            s.inputs.push_back (viewFor (b));
        for (int b : s.outputBuffer)
            s.outputs.push_back (viewFor (b));
    }
}

void CompiledPlan::process (const float* const* in, int numIn, float* const* out, int numOut, int numSamples) noexcept
{
    // REAL-TIME CRITICAL
    if (numSamples <= 0)
        return;
    numSamples = std::min (numSamples, maxBlock);

    for (auto* d : deviceInputs)
        d->setDeviceInput (in, in != nullptr ? numIn : 0);
    for (auto* d : deviceOutputs)
        d->setDeviceOutput (out, out != nullptr ? numOut : 0);

    if (aliasBuffer >= 0)
    {
        bool canAlias = out != nullptr && numOut == C;
        for (int c = 0; canAlias && c < C; ++c)
        {
            if (out[c] == nullptr)
                canAlias = false;
            // Never alias if the driver shares input and output memory.
            for (int i = 0; canAlias && in != nullptr && i < numIn; ++i)
                if (in[i] == out[c])
                    canAlias = false;
        }
        for (int c = 0; c < C; ++c)
            livePtrs[(size_t) (aliasBuffer * C + c)] = canAlias ? out[c] : ownedPtrs[(size_t) (aliasBuffer * C + c)];
    }

    for (auto& s : steps)
    {
        // Prepare inputs: sums and unconnected ports.
        for (size_t p = 0; p < s.inputs.size(); ++p)
        {
            auto& view = s.inputs[p];
            view.numSamples = numSamples;
            const int b = s.inputBuffer[p];
            const auto& srcs = s.sumSources[p];
            if (! srcs.empty())
            {
                bool allSilent = true;
                bool first = true;
                for (int sb : srcs)
                {
                    if (bufferSilent[(size_t) sb])
                        continue;
                    allSilent = false;
                    for (int c = 0; c < C; ++c)
                    {
                        float* dst = livePtrs[(size_t) (b * C + c)];
                        const float* src = livePtrs[(size_t) (sb * C + c)];
                        if (first)
                            std::memcpy (dst, src, sizeof (float) * (size_t) numSamples);
                        else
                            for (int i = 0; i < numSamples; ++i)
                                dst[i] += src[i];
                    }
                    first = false;
                }
                if (allSilent)
                    for (int c = 0; c < C; ++c)
                        std::memset (livePtrs[(size_t) (b * C + c)], 0, sizeof (float) * (size_t) numSamples);
                bufferSilent[(size_t) b] = allSilent ? 1 : 0;
            }
            view.silent = bufferSilent[(size_t) b] != 0;
        }
        for (int p : s.clearInputs)
        {
            s.inputs[(size_t) p].clear (numSamples);
            bufferSilent[(size_t) s.inputBuffer[(size_t) p]] = 1;
        }

        for (auto& o : s.outputs)
        {
            o.numSamples = numSamples;
            o.silent = false;
        }

        if (s.node->canSkip())
        {
            // Skipped entirely. In place: nothing to do at all.
            for (size_t q = 0; q < s.outputs.size(); ++q)
            {
                if (q == 0 && ! s.inputs.empty())
                    s.outputs[0].copyFrom (s.inputs[0], numSamples); // no-op when in place
                else
                    s.outputs[q].clear (numSamples);
            }
        }
        else
        {
            s.node->process (s.inputs, s.outputs, numSamples);
        }

        for (size_t q = 0; q < s.outputs.size(); ++q)
            bufferSilent[(size_t) s.outputBuffer[q]] = s.outputs[q].silent ? 1 : 0;
    }
}

int CompiledPlan::computeLatencySamples() const noexcept
{
    // Stack-friendly: steps are few; this runs on the message thread.
    std::vector<int> lat (steps.size(), 0);
    int result = 0;
    for (size_t s = 0; s < steps.size(); ++s)
    {
        int in = 0;
        for (int src : steps[s].sourceSteps)
            in = std::max (in, lat[(size_t) src]);
        const auto* node = steps[s].node;
        lat[s] = in + (node->canSkip() ? 0 : node->getLatencySamples());
        if (steps[s].isOutput)
            result = std::max (result, lat[s]);
    }
    return result;
}

std::vector<CompiledPlan::CompensationInfo> CompiledPlan::computeCompensationReport() const
{
    std::vector<int> lat (steps.size(), 0);
    std::vector<CompensationInfo> report;
    for (size_t s = 0; s < steps.size(); ++s)
    {
        int lo = 1 << 30, hi = 0;
        for (int src : steps[s].sourceSteps)
        {
            lo = std::min (lo, lat[(size_t) src]);
            hi = std::max (hi, lat[(size_t) src]);
        }
        if (steps[s].sourceSteps.empty())
            lo = hi = 0;
        const auto* node = steps[s].node;
        lat[s] = hi + (node->canSkip() ? 0 : node->getLatencySamples());
        if (steps[s].sourceSteps.size() > 1 && hi > lo)
            report.push_back ({ order[s], hi - lo });
    }
    return report;
}

} // namespace vc
