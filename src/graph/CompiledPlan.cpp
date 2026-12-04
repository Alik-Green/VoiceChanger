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
    std::vector<std::vector<std::vector<std::pair<int, int>>>> incoming (n); // [node][port] -> (srcNode, srcPort), audio
    std::vector<std::vector<std::vector<std::pair<int, int>>>> evIncoming (n); // same, trigger wires
    std::vector<std::vector<int>> lastReaderStep (n);                        // [node][outPort]
    std::vector<std::vector<char>> controlPort (n);                          // [node][port] fed by a control wire
    for (size_t i = 0; i < n; ++i)
    {
        controlPort[i].assign ((size_t) instance[i]->getNumInputPorts(), 0);
        incoming[i].resize ((size_t) instance[i]->getNumInputPorts());
        evIncoming[i].resize ((size_t) instance[i]->getNumInputPorts());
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
        const auto kindFrom = instance[(size_t) a]->getOutputPortKind (c.from.port);
        const auto kindTo = instance[(size_t) b]->getInputPortKind (c.to.port);
        if (kindFrom != kindTo)
            return fail (std::string ("a ") + portKindName (kindFrom) + " wire can only join " + portKindName (kindFrom)
                         + " ports (" + NodeGraph::formatPort (c.from, true) + ")");
        if (kindFrom == PortKind::event)
        {
            evIncoming[(size_t) b][(size_t) c.to.port].push_back ({ a, c.from.port });
            continue;
        }
        incoming[(size_t) b][(size_t) c.to.port].push_back ({ a, c.from.port });
        if (kindFrom == PortKind::control)
            controlPort[(size_t) b][(size_t) c.to.port] = 1;
        auto& lr = lastReaderStep[(size_t) a][(size_t) c.from.port];
        lr = std::max (lr, stepOfNode[(size_t) b]);
    }

    // Sources each node's signal derives from (nodes without incoming
    // connections). Paths are only aligned against paths sharing a source.
    std::vector<std::vector<char>> roots (n, std::vector<char> (n, 0));
    for (int ni : *topo)
    {
        bool any = false;
        for (size_t p = 0; p < incoming[(size_t) ni].size(); ++p)
            for (auto& [sn, sp] : incoming[(size_t) ni][p])
            {
                if (controlPort[(size_t) ni][p])
                    continue;   // control values never align audio (D40)
                any = true;
                for (size_t r = 0; r < n; ++r)
                    roots[(size_t) ni][r] |= roots[(size_t) sn][r];
            }
        if (! any)
            roots[(size_t) ni][(size_t) ni] = 1;
    }
    auto shareRoot = [&] (int a, int b)
    {
        for (size_t r = 0; r < n; ++r)
            if (roots[(size_t) a][r] && roots[(size_t) b][r])
                return true;
        return false;
    };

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

    // Trigger ports get a shared placeholder audio buffer (never freed, never
    // read: nodes take their events from EventIo) and pool event buffers.
    int dummyBuffer = -1;
    auto dummy = [&]
    {
        if (dummyBuffer < 0)
            dummyBuffer = bufferCount++;
        return dummyBuffer;
    };
    int eventCount = 0;
    std::vector<std::vector<int>> evOutOf (n);   // [node][outPort] -> pool index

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

        // Incoming connections that meet another path from the same source
        // get an alignment slot (delay line + own buffer).
        std::vector<std::pair<int, int>> allIncoming;   // (srcNode, srcPort) over every port
        for (int p = 0; p < numIn; ++p)
            if (! controlPort[(size_t) ni][(size_t) p])
                for (auto& src : incoming[(size_t) ni][(size_t) p])
                    allIncoming.push_back (src);
        auto needsSlot = [&] (int srcNode, int srcPort)
        {
            int peers = 0;
            for (auto& [on, op] : allIncoming)
                if (shareRoot (on, srcNode))
                    ++peers;   // counts itself once
            (void) srcPort;
            return peers >= 2;
        };
        const size_t firstSlot = plan->slots.size();
        auto makeSlot = [&] (int p, int srcNode, int srcPort, int srcBuffer)
        {
            auto slot = std::make_unique<AlignSlot>();
            slot->connection = { { graph.nodes[(size_t) srcNode].id, srcPort }, { graph.nodes[(size_t) ni].id, p } };
            slot->step = (int) s;
            slot->srcStep = stepOfNode[(size_t) srcNode];
            slot->srcBuffer = srcBuffer;
            slot->dstBuffer = allocate();
            slot->line.assign ((size_t) C * AlignSlot::capacity, 0.0f);
            const int dst = slot->dstBuffer;
            plan->slots.push_back (std::move (slot));
            return dst;
        };
        std::vector<int> slotSrcNode;   // parallel to the slots created for this step

        step.evInSources.resize ((size_t) numIn);
        step.evInMerge.assign ((size_t) numIn, -1);
        step.evOut.assign ((size_t) numOut, -1);

        for (int p = 0; p < numIn; ++p)
        {
            if (node->getInputPortKind (p) == PortKind::event)
            {
                step.hasEvents = true;
                step.inputBuffer[(size_t) p] = dummy();
                for (auto& [sn, sp] : evIncoming[(size_t) ni][(size_t) p])
                    step.evInSources[(size_t) p].push_back (evOutOf[(size_t) sn][(size_t) sp]);
                if (step.evInSources[(size_t) p].size() > 1)
                    step.evInMerge[(size_t) p] = eventCount++;
                continue;
            }
            const auto& srcs = incoming[(size_t) ni][(size_t) p];
            const bool control = controlPort[(size_t) ni][(size_t) p] != 0;
            if (! control)
                for (auto& [sn, sp] : srcs)
                    step.sourceSteps.push_back (stepOfNode[(size_t) sn]);

            if (srcs.size() == 1)
            {
                const auto [sn, sp] = srcs[0];
                const int b = outBuf[(size_t) sn][(size_t) sp];
                step.inputBuffer[(size_t) p] = b;
                if (lastReaderStep[(size_t) sn][(size_t) sp] == (int) s)
                    toFree.push_back (b);
                if (! control && needsSlot (sn, sp))
                {
                    const int d = makeSlot (p, sn, sp, b);
                    slotSrcNode.push_back (sn);
                    step.inputBuffer[(size_t) p] = d;
                    toFree.push_back (d);
                }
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
                        if (lastReaderStep[(size_t) sn][(size_t) sp] == (int) s)
                            toFree.push_back (sb);
                        if (! control && needsSlot (sn, sp))
                        {
                            const int d = makeSlot (p, sn, sp, sb);
                            slotSrcNode.push_back (sn);
                            step.sumSources[(size_t) p].push_back (d);
                            toFree.push_back (d);
                        }
                        else
                        {
                            step.sumSources[(size_t) p].push_back (sb);
                        }
                    }
                }
            }
        }

        // Peers: slots of this step whose sources share a root.
        plan->slotsOfStep.resize (s + 1);
        for (size_t a = firstSlot; a < plan->slots.size(); ++a)
        {
            plan->slotsOfStep[s].push_back ((int) a);
            for (size_t b = firstSlot; b < plan->slots.size(); ++b)
                if (a != b && shareRoot (slotSrcNode[a - firstSlot], slotSrcNode[b - firstSlot]))
                    plan->slots[a]->peers.push_back ((int) b);
        }

        // Deduplicate (a source can feed two input ports of the same node).
        std::sort (toFree.begin(), toFree.end());
        toFree.erase (std::unique (toFree.begin(), toFree.end()), toFree.end());

        step.outputBuffer.assign ((size_t) numOut, -1);
        evOutOf[(size_t) ni].assign ((size_t) numOut, -1);
        for (int q = 0; q < numOut; ++q)
        {
            if (node->getOutputPortKind (q) == PortKind::event)
            {
                step.hasEvents = true;
                step.outputBuffer[(size_t) q] = dummy();
                step.evOut[(size_t) q] = evOutOf[(size_t) ni][(size_t) q] = eventCount++;
                continue;
            }
            if (q == 0 && numIn > 0 && node->supportsInPlace() && node->getInputPortKind (0) != PortKind::event)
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
            if (lastReaderStep[(size_t) ni][(size_t) q] < 0 && node->getOutputPortKind (q) != PortKind::event)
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
    plan->slotsOfStep.resize (plan->steps.size());
    plan->latScratch.assign (plan->steps.size(), 0);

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
            for (const auto& slot : plan->slots)   // alignment reads its source buffer later
                if (slot->step > outputStep && (slot->srcBuffer == b || slot->dstBuffer == b))
                    touchedLater = true;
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
    plan->eventPool.assign ((size_t) eventCount, EventBuffer {});
    plan->bindViews();
    plan->bindEvents();
    return plan;
}

void CompiledPlan::bindEvents()
{
    for (auto& s : steps)
    {
        if (! s.hasEvents)
            continue;
        s.evInPtrs.assign (s.evInSources.size(), nullptr);
        for (size_t p = 0; p < s.evInSources.size(); ++p)
        {
            if (s.evInMerge[p] >= 0)
                s.evInPtrs[p] = &eventPool[(size_t) s.evInMerge[p]];
            else if (s.evInSources[p].size() == 1)
                s.evInPtrs[p] = &eventPool[(size_t) s.evInSources[p][0]];
        }
        s.evOutPtrs.assign (s.evOut.size(), nullptr);
        for (size_t q = 0; q < s.evOut.size(); ++q)
            if (s.evOut[q] >= 0)
                s.evOutPtrs[q] = &eventPool[(size_t) s.evOut[q]];
        s.eventIo.inputs = s.evInPtrs.data();
        s.eventIo.numInputs = (int) s.evInPtrs.size();
        s.eventIo.outputs = s.evOutPtrs.data();
        s.eventIo.numOutputs = (int) s.evOutPtrs.size();
    }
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
        for (int p : s.clearInputs)
            s.inputs[(size_t) p].connected = false;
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

    if (! slots.empty())
    {
        // Current path latencies (bypass / mode changes apply immediately).
        for (size_t s = 0; s < steps.size(); ++s)
        {
            int in = 0;
            for (int src : steps[s].sourceSteps)
                in = std::max (in, latScratch[(size_t) src]);
            const auto* node = steps[s].node;
            latScratch[s] = in + (node->canSkip() ? 0 : node->getLatencySamples());
        }
    }

    for (size_t si = 0; si < steps.size(); ++si)
    {
        auto& s = steps[si];
        if (! slotsOfStep[si].empty())
            runAlignment (si, numSamples);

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

        if (s.hasEvents)
        {
            for (size_t p = 0; p < s.evInMerge.size(); ++p)
                if (s.evInMerge[p] >= 0)
                {
                    auto& m = eventPool[(size_t) s.evInMerge[p]];
                    m.clear();
                    for (int src : s.evInSources[p])
                        m.merge (eventPool[(size_t) src]);
                }
            for (auto* o : s.evOutPtrs)
                if (o != nullptr)
                    o->clear();
            s.node->setEventIo (&s.eventIo);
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

void CompiledPlan::runAlignment (size_t stepIndex, int numSamples) noexcept
{
    // REAL-TIME CRITICAL
    constexpr int mask = AlignSlot::capacity - 1;
    for (int idx : slotsOfStep[stepIndex])
    {
        auto& slot = *slots[(size_t) idx];
        const int srcLat = latScratch[(size_t) slot.srcStep];
        int target = srcLat;
        for (int p : slot.peers)
            target = std::max (target, latScratch[(size_t) slots[(size_t) p]->srcStep]);
        const int want = std::clamp (target - srcLat, 0, std::min (kMaxAlignmentSamples, AlignSlot::capacity - numSamples - 1));
        if (! slot.primed)
        {
            slot.primed = true;
            slot.delay = slot.prevDelay = want;
        }
        else if (want != slot.delay)
        {
            slot.prevDelay = slot.delay;   // mid-fade changes restart from the current delay
            slot.delay = want;
            slot.fadePos = 0;
        }

        const bool srcSilent = bufferSilent[(size_t) slot.srcBuffer] != 0;
        slot.silentAge = srcSilent ? slot.silentAge + numSamples : 0;
        const bool fading = slot.fadePos < kAlignmentFadeSamples;

        for (int c = 0; c < C; ++c)
        {
            const float* src = livePtrs[(size_t) (slot.srcBuffer * C + c)];
            float* dst = livePtrs[(size_t) (slot.dstBuffer * C + c)];
            float* line = slot.line.data() + (size_t) c * AlignSlot::capacity;
            for (int i = 0; i < numSamples; ++i)
                line[(slot.writePos + i) & mask] = src[i];
            for (int i = 0; i < numSamples; ++i)
            {
                float v = line[(slot.writePos + i - slot.delay) & mask];
                if (fading && slot.fadePos + i < kAlignmentFadeSamples)
                {
                    const float a = (float) (slot.fadePos + i + 1) / (float) kAlignmentFadeSamples;
                    v = a * v + (1.0f - a) * line[(slot.writePos + i - slot.prevDelay) & mask];
                }
                dst[i] = v;
            }
        }
        slot.writePos = (slot.writePos + numSamples) & mask;
        if (fading)
            slot.fadePos = std::min (kAlignmentFadeSamples, slot.fadePos + numSamples);
        const long long reach = (long long) std::max (slot.delay, slot.prevDelay) + numSamples;
        bufferSilent[(size_t) slot.dstBuffer] = srcSilent && slot.silentAge >= reach ? 1 : 0;
        slot.applied.store (slot.delay, std::memory_order_relaxed);
    }
}

std::vector<CompiledPlan::EdgeDelay> CompiledPlan::getAppliedAlignment() const
{
    std::vector<EdgeDelay> r;
    for (const auto& s : slots)
        r.push_back ({ s->connection, s->applied.load (std::memory_order_relaxed) });
    return r;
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
