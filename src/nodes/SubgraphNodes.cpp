#include "SubgraphNodes.h"

namespace vc {

SubgraphPortNode::SubgraphPortNode (bool isInput) : input (isInput)
{
    addParameter (ParamDescriptor::choice ("signal", "Signal", { "Audio", "Trigger", "Control" }, 0));
}

void SubgraphPortNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int numSamples) noexcept
{
    // REAL-TIME CRITICAL
    if (kind() != PortKind::event)
    {
        outputs[0].copyFrom (inputs[0], numSamples);   // no-op in place
        return;
    }
    if (auto* out = eventOutput (0))
        if (const auto* in = eventInput (0))
            out->merge (*in);
}

std::string SubgraphPortNode::getInputPortName (int) const
{
    std::lock_guard<std::mutex> l (nameLock);
    return name;
}

std::string SubgraphPortNode::getOutputPortName (int) const
{
    std::lock_guard<std::mutex> l (nameLock);
    return name;
}

void SubgraphPortNode::setTextProperty (const std::string& id, const std::string& value)
{
    if (id != "name")
        return;
    std::lock_guard<std::mutex> l (nameLock);
    name = value.substr (0, 40);
}

std::string SubgraphPortNode::getTextProperty (const std::string& id) const
{
    if (id != "name")
        return {};
    std::lock_guard<std::mutex> l (nameLock);
    return name;
}

void SubgraphInstanceNode::setTextProperty (const std::string& id, const std::string& value)
{
    if (id != "def")
        return;
    std::lock_guard<std::mutex> l (lock);
    def = value;
}

std::string SubgraphInstanceNode::getTextProperty (const std::string& id) const
{
    if (id != "def")
        return {};
    std::lock_guard<std::mutex> l (lock);
    return def;
}

} // namespace vc
