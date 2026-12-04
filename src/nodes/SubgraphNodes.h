#pragma once

#include "graph/IAudioNode.h"

#include <mutex>
#include <string>

namespace vc {

/**
    Subgraph Input / Output (D24): the ports of a subgraph definition.

    Inside a definition, each Subgraph Input node is one input of every
    instance (ordered top to bottom), each Subgraph Output node one output.
    At run time the instance is flattened away and these stay in as
    pass-through nodes: audio and control values are copied (in place, so
    free), trigger events are forwarded. "Signal" picks Audio, Trigger or Control; the "name" text property
    labels the instance's port.
*/
class SubgraphPortNode final : public IAudioNode
{
public:
    explicit SubgraphPortNode (bool isInput);

    const char* getTypeId() const noexcept override { return input ? "sub_in" : "sub_out"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 1; }
    void prepare (double, int) override {}
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int numSamples) noexcept override;

    PortKind getInputPortKind (int) const noexcept override { return kind(); }
    PortKind getOutputPortKind (int) const noexcept override { return kind(); }
    std::string getInputPortName (int) const override;
    std::string getOutputPortName (int) const override;

    std::vector<std::string> getTextPropertyIds() const override { return { "name" }; }
    void setTextProperty (const std::string& id, const std::string& value) override;
    std::string getTextProperty (const std::string& id) const override;

    enum Param { signal };

private:
    PortKind kind() const noexcept
    {
        const float v = param (signal);
        return v >= 1.5f ? PortKind::control : v >= 0.5f ? PortKind::event : PortKind::audio;
    }
    const bool input;
    mutable std::mutex nameLock;   // message thread only (never the audio thread)
    std::string name;
};

/** Placeholder for a subgraph instance. Never processed: GraphRuntime
    flattens instances before compiling. Its ports come from the definition
    (PortLayout), so a probe reports none. */
class SubgraphInstanceNode final : public IAudioNode
{
public:
    const char* getTypeId() const noexcept override { return "subgraph"; }
    int getNumInputPorts() const noexcept override { return 0; }
    int getNumOutputPorts() const noexcept override { return 0; }
    void prepare (double, int) override {}
    void process (const std::vector<AudioView>&, std::vector<AudioView>&, int) noexcept override {}

    std::vector<std::string> getTextPropertyIds() const override { return { "def" }; }
    void setTextProperty (const std::string& id, const std::string& value) override;
    std::string getTextProperty (const std::string& id) const override;

private:
    mutable std::mutex lock;
    std::string def;
};

} // namespace vc
