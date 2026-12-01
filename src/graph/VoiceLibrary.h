#pragma once

#include "NodeGraph.h"
#include "NodeRegistry.h"

#include <juce_core/juce_core.h>

#include <optional>
#include <string>
#include <vector>

namespace vc {

/**
    A saved voice: either an effect chain (the Voice view) or a full custom
    graph (the Graph editor, "Graph Voice").
*/
struct VoicePreset
{
    std::string id;                    // "starter:<name>" or "user_<n>"
    juce::String name;
    juce::String description;
    bool builtin = false;              // starter presets: read-only (duplicate to edit)
    std::vector<NodeSpec> effects;     // chain voice
    std::optional<NodeGraph> graph;    // graph voice (effects is then empty)

    bool isGraphVoice() const noexcept { return graph.has_value(); }
};

/**
    "My Library": the starter presets plus the user's own voices.

    library.json (schemaVersion 2; v1 -> v2 resets the Delay's old default
    repeats, see resetLegacyDelayRepeats):
      {"schemaVersion":2, "active":"starter:deep_voice",
       "voices":[{"id":"user_1","name":"Radio host","description":"",
                  "effects":[{"id":"eq_1","type":"eq","params":{...},"bypassed":false}],
                  "graph":{...NodeGraph JSON, graph voices only...}}]}

    Untrusted input: unknown effect types are dropped, parameter values are
    clamped by the nodes, names are capped, ids made unique, and a graph that
    fails validation is dropped (the voice is kept without it).

    Message thread only (file I/O).
*/
class VoiceLibrary
{
public:
    static constexpr int schemaVersion = 2;
    static constexpr int kMaxUserVoices = 500;
    static constexpr int kMaxNameLength = 60;

    /** Clean (no effects), Deep Voice, Chipmunk, Subtle Shift, Off-pitch, and the
        graph voice "Harmony" (the Graph editor template). */
    static const std::vector<VoicePreset>& starterPresets();

    explicit VoiceLibrary (juce::File file = defaultFile(), const NodeRegistry& registry = builtinNodeRegistry());

    static juce::File defaultFile();
    void load();
    bool save() const;

    const std::vector<VoicePreset>& getUserVoices() const noexcept { return user; }
    /** Starter presets first, then the user's voices. */
    std::vector<const VoicePreset*> all() const;
    const VoicePreset* find (const std::string& id) const;

    /** Adds a user voice; the name is made unique ("Name 2"). Returns its id, "" if full. */
    std::string addChainVoice (const juce::String& name, const std::vector<NodeSpec>& effects);
    std::string addGraphVoice (const juce::String& name, const NodeGraph& graph);
    /** Overwrites a USER voice's content (Save). False for starter presets. */
    bool updateVoice (const std::string& id, const std::vector<NodeSpec>& effects);
    bool updateGraphVoice (const std::string& id, const NodeGraph& graph);
    bool rename (const std::string& id, const juce::String& newName);
    bool remove (const std::string& id);
    /** Copies any voice (starter or user) into a new user voice. Returns the new id. */
    std::string duplicate (const std::string& id);

    /** The voice the user last applied ("" = none / unsaved). Persisted. */
    const std::string& getActiveId() const noexcept { return active; }
    void setActiveId (const std::string& id);

    /** True if two chains are the same voice (types, order, bypass, params
        within 1e-4, missing params = defaults). Effect ids are ignored. */
    bool sameEffects (const std::vector<NodeSpec>& a, const std::vector<NodeSpec>& b) const;
    /** True if two graphs are the same voice: same nodes and wires, and per node
        the same bypass and parameters (as sameEffects). Positions are ignored,
        and so are the values of the fixed nodes (mic, mixer faders, soundboard,
        limiter, output) - like chain voices, a voice doesn't own the faders. */
    bool sameGraph (const NodeGraph& a, const NodeGraph& b) const;

    juce::String uniqueName (const juce::String& base, const std::string& ignoreId = {}) const;

    juce::var toVar() const;
    void fromVar (const juce::var& v);
    std::uint64_t getChangeCounter() const noexcept { return changes; }

private:
    VoicePreset* findUser (const std::string& id);
    std::vector<NodeSpec> sanitise (const std::vector<NodeSpec>& effects) const;
    std::string nextId();

    juce::File file;
    const NodeRegistry& registry;
    std::vector<VoicePreset> user;
    std::string active;
    int nextNumber = 1;
    std::uint64_t changes = 0;
};

} // namespace vc
