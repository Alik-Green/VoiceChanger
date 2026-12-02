#pragma once

#include "IAudioNode.h"
#include "SharedBlock.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace vc {

class SoundboardEngine;

/** Shared services a node factory may need. Extend (don't break) in later stages. */
struct NodeContext
{
    SoundboardEngine* soundboard = nullptr;
    /** Where trigger action nodes send app actions (play a pad, mute...).
        Null in tests and probes: the actions are then counted but not sent. */
    AppActionQueue* actions = nullptr;
    /** Engine-owned per-block shared audio (D30); null without an engine. */
    const SoundboardMix* soundboardMix = nullptr;
    const InputChannelTable* inputChannels = nullptr;
    /** Engine-owned output buffers (D38); null: Output nodes write the device. */
    OutputTable* outputs = nullptr;
};

/** Registration record for a node type. */
struct NodeTypeInfo
{
    std::string typeId;            // stable string id used in JSON
    std::string displayName;
    std::string category;          // "IO", "EQ", "Effect", "Mix", "Dynamics", "Source", "Trigger", "Action", "Subgraph", "Internal"
    std::string description;
    bool isUserEffect = false;     // shows in the effect catalogue
    bool available = true;         // false = visible but disabled (e.g. "coming soon")
    std::function<std::unique_ptr<IAudioNode> (const NodeContext&)> create;
};

/**
    Node types register here by string id. The engine never names concrete
    node classes: adding a type (add, delay, robot, neural_voice, ...) means
    writing the node and one add() call in registerBuiltinNodes().

    Registration is explicit (registerBuiltinNodes) rather than via static
    initialisers, because static self-registration objects in a static
    library are silently dropped by the linker.
*/
class NodeRegistry
{
public:
    void add (NodeTypeInfo info) { types[info.typeId] = std::move (info); }

    const NodeTypeInfo* find (const std::string& typeId) const
    {
        auto it = types.find (typeId);
        return it == types.end() ? nullptr : &it->second;
    }

    std::unique_ptr<IAudioNode> create (const std::string& typeId, const NodeContext& ctx) const
    {
        const auto* info = find (typeId);
        return info != nullptr && info->available && info->create ? info->create (ctx) : nullptr;
    }

    std::vector<const NodeTypeInfo*> list() const
    {
        std::vector<const NodeTypeInfo*> out;
        for (auto& [id, info] : types)
            out.push_back (&info);
        return out;
    }

private:
    std::map<std::string, NodeTypeInfo> types;
};

/** Registers input, output, eq, effect_slot, pitch_shift, soundboard_source, mixer, limiter. */
void registerBuiltinNodes (NodeRegistry& registry);

/** Process-wide registry with the built-in nodes already registered. */
NodeRegistry& builtinNodeRegistry();

} // namespace vc
