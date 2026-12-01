#include "VoiceLibrary.h"

#include "GraphPersistence.h"
#include "GraphTemplates.h"

#include "VoiceChain.h"
#include "core/SettingsStore.h"
#include "core/VersionedJson.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace vc {

namespace {

NodeSpec fx (const char* id, const char* type, std::map<std::string, float> params)
{
    NodeSpec n;
    n.id = id;
    n.type = type;
    n.params = std::move (params);
    return n;
}

VoicePreset starter (const char* id, const char* name, const char* description, std::vector<NodeSpec> effects)
{
    VoicePreset p;
    p.id = std::string ("starter:") + id;
    p.name = name;
    p.description = description;
    p.builtin = true;
    p.effects = std::move (effects);
    return p;
}

VoicePreset starterGraph (const char* id, const char* name, const char* description, const char* templateId)
{
    VoicePreset p;
    p.id = std::string ("starter:") + id;
    p.name = name;
    p.description = description;
    p.builtin = true;
    if (const auto* t = findGraphTemplate (templateId))
        p.graph = t->graph;
    return p;
}

juce::var effectsToVar (const std::vector<NodeSpec>& effects)
{
    NodeGraph g;
    g.nodes = effects;
    return g.toVar().getProperty ("nodes", juce::var (juce::Array<juce::var> {}));
}

std::vector<NodeSpec> effectsFromVar (const juce::var& list)
{
    // Entry by entry, so one malformed effect doesn't discard the whole voice.
    std::vector<NodeSpec> out;
    auto* items = list.getArray();
    if (items == nullptr)
        return out;
    for (const auto& item : *items)
    {
        if (! item.isObject())
            continue;
        auto copy = item.clone();
        if (copy.getProperty ("id", "").toString().isEmpty())
            copy.getDynamicObject()->setProperty ("id", "fx");   // sanitise() assigns a real id
        auto* o = new juce::DynamicObject();
        o->setProperty ("schemaVersion", NodeGraph::schemaVersion);
        o->setProperty ("nodes", juce::Array<juce::var> { copy });
        o->setProperty ("connections", juce::var (juce::Array<juce::var> {}));
        if (auto g = NodeGraph::fromVar (juce::var (o)); g.has_value() && g->nodes.size() == 1)
        {
            if (g->nodes[0].id == "fx")
                g->nodes[0].id.clear();
            out.push_back (std::move (g->nodes[0]));
        }
    }
    return out;
}

} // namespace

namespace {
VersionedJsonFile makeLibraryFile (const juce::File& f)
{
    return VersionedJsonFile (f, VoiceLibrary::schemaVersion, { { 1, [] (juce::DynamicObject& o)
                                                                 {
                                                                     juce::var v (&o);
                                                                     resetLegacyDelayRepeats (v);
                                                                 } } });
}
} // namespace

//==============================================================================
const std::vector<VoicePreset>& VoiceLibrary::starterPresets()
{
    // Every pitch preset uses "Lowest latency" (20 ms). Values were chosen by
    // ear on synthetic speech only; they are starting points, not tuned on real voices.
    static const std::vector<VoicePreset> presets {
        starter ("clean", "Clean", "Your own voice, no effects. Zero added latency.", {}),
        starter ("deep_voice", "Deep Voice", "Five semitones lower with a warmer low end. Adds 20 ms.",
                 { fx ("pitch_shift_1", "pitch_shift", { { "semitones", -5.0f }, { "mode", 0.0f }, { "preserve_formants", 0.0f } }),
                   fx ("eq_1", "eq", { { "hpf_on", 1.0f }, { "hpf_freq", 60.0f },
                                       { "ls_on", 1.0f }, { "ls_freq", 160.0f }, { "ls_gain", 3.0f } }),
                   fx ("compressor_1", "compressor", { { "threshold_db", -24.0f }, { "ratio", 3.0f }, { "makeup_db", 4.0f } }) }),
        starter ("chipmunk", "Chipmunk", "Seven semitones higher, cartoon style. Adds 20 ms.",
                 { fx ("pitch_shift_1", "pitch_shift", { { "semitones", 7.0f }, { "mode", 0.0f }, { "preserve_formants", 0.0f } }),
                   fx ("eq_1", "eq", { { "hpf_on", 1.0f }, { "hpf_freq", 120.0f } }) }),
        starter ("subtle_shift", "Subtle Shift", "Two semitones lower with formants kept: still natural, harder to recognise. Adds 20 ms.",
                 { fx ("pitch_shift_1", "pitch_shift", { { "semitones", -2.0f }, { "mode", 0.0f }, { "preserve_formants", 1.0f } }) }),
        starterGraph ("harmony", "Harmony", "Graph voice: your voice plus a copy a fifth higher, dry path aligned automatically. Adds 20 ms.",
                      "harmony"),
        starter ("off_pitch", "Off-pitch", "Slightly sharp and gently wavering, like a detuned recording. Adds 20 ms.",
                 { fx ("pitch_shift_1", "pitch_shift", { { "cents", 45.0f }, { "mode", 0.0f }, { "preserve_formants", 1.0f } }),
                   fx ("chorus_1", "chorus", { { "mode", 0.0f }, { "rate_hz", 0.35f }, { "depth", 30.0f }, { "mix", 30.0f } }) }),
    };
    return presets;
}

//==============================================================================
VoiceLibrary::VoiceLibrary (juce::File f, const NodeRegistry& r) : file (std::move (f)), registry (r) {}

juce::File VoiceLibrary::defaultFile()
{
    return SettingsStore::getAppDataDirectory().getChildFile ("library.json");
}

void VoiceLibrary::load()
{
    const auto l = makeLibraryFile (file).load();
    if (l.valid)
        fromVar (l.data);
}

bool VoiceLibrary::save() const
{
    return makeLibraryFile (file).save (toVar());
}

std::vector<const VoicePreset*> VoiceLibrary::all() const
{
    std::vector<const VoicePreset*> out;
    for (auto& p : starterPresets())
        out.push_back (&p);
    for (auto& p : user)
        out.push_back (&p);
    return out;
}

const VoicePreset* VoiceLibrary::find (const std::string& id) const
{
    for (auto* p : all())
        if (p->id == id)
            return p;
    return nullptr;
}

VoicePreset* VoiceLibrary::findUser (const std::string& id)
{
    for (auto& p : user)
        if (p.id == id)
            return &p;
    return nullptr;
}

std::string VoiceLibrary::nextId()
{
    std::string id;
    do
        id = "user_" + std::to_string (nextNumber++);
    while (find (id) != nullptr);
    return id;
}

std::vector<NodeSpec> VoiceLibrary::sanitise (const std::vector<NodeSpec>& effects) const
{
    std::vector<NodeSpec> out;
    for (const auto& e : effects)
    {
        const auto* info = registry.find (e.type);
        if (info == nullptr || ! voice::isCatalogueType (*info) || ! info->available)
            continue;
        auto copy = e;
        if (copy.id.empty() || std::any_of (out.begin(), out.end(), [&] (const NodeSpec& n) { return n.id == copy.id; }))
            copy.id = voice::newEffectId (out, copy.type);
        // Drop unknown / non-finite parameters; clamp the rest to their range.
        if (auto probe = info->create (NodeContext {}))
        {
            std::map<std::string, float> clean;
            for (const auto& [k, v] : copy.params)
            {
                const int idx = probe->indexOf (k);
                if (idx >= 0 && std::isfinite (v))
                    clean[k] = probe->getParameterDescriptors()[(size_t) idx].clamp (v);
            }
            copy.params = std::move (clean);
        }
        out.push_back (std::move (copy));
        if (out.size() >= 64)
            break;
    }
    return out;
}

juce::String VoiceLibrary::uniqueName (const juce::String& base, const std::string& ignoreId) const
{
    auto clean = base.trim().substring (0, kMaxNameLength);
    if (clean.isEmpty())
        clean = "My voice";
    auto taken = [&] (const juce::String& n)
    {
        for (auto* p : all())
            if (p->id != ignoreId && p->name.equalsIgnoreCase (n))
                return true;
        return false;
    };
    if (! taken (clean))
        return clean;
    for (int i = 2;; ++i)
    {
        const auto candidate = clean + " " + juce::String (i);
        if (! taken (candidate))
            return candidate;
    }
}

std::string VoiceLibrary::addChainVoice (const juce::String& name, const std::vector<NodeSpec>& effects)
{
    if ((int) user.size() >= kMaxUserVoices)
        return {};
    VoicePreset p;
    p.id = nextId();
    p.name = uniqueName (name);
    p.effects = sanitise (effects);
    user.push_back (std::move (p));
    ++changes;
    return user.back().id;
}

std::string VoiceLibrary::addGraphVoice (const juce::String& name, const NodeGraph& graph)
{
    if ((int) user.size() >= kMaxUserVoices || ! graph.validate (registry).empty())
        return {};
    VoicePreset p;
    p.id = nextId();
    p.name = uniqueName (name);
    p.graph = graph;
    user.push_back (std::move (p));
    ++changes;
    return user.back().id;
}

bool VoiceLibrary::updateVoice (const std::string& id, const std::vector<NodeSpec>& effects)
{
    auto* p = findUser (id);
    if (p == nullptr)
        return false;
    p->effects = sanitise (effects);
    p->graph.reset();
    ++changes;
    return true;
}

bool VoiceLibrary::updateGraphVoice (const std::string& id, const NodeGraph& graph)
{
    auto* p = findUser (id);
    if (p == nullptr || ! graph.validate (registry).empty())
        return false;
    p->graph = graph;
    p->effects.clear();
    ++changes;
    return true;
}

bool VoiceLibrary::rename (const std::string& id, const juce::String& newName)
{
    auto* p = findUser (id);
    if (p == nullptr)
        return false;
    p->name = uniqueName (newName, id);
    ++changes;
    return true;
}

bool VoiceLibrary::remove (const std::string& id)
{
    const auto before = user.size();
    user.erase (std::remove_if (user.begin(), user.end(), [&] (const VoicePreset& p) { return p.id == id; }), user.end());
    if (user.size() == before)
        return false;
    if (active == id)
        active.clear();
    ++changes;
    return true;
}

std::string VoiceLibrary::duplicate (const std::string& id)
{
    const auto* src = find (id);
    if (src == nullptr)
        return {};
    const auto copy = *src;   // `src` may dangle once `user` grows
    return copy.graph.has_value() ? addGraphVoice (copy.name, *copy.graph) : addChainVoice (copy.name, copy.effects);
}

void VoiceLibrary::setActiveId (const std::string& id)
{
    if (active != id)
    {
        active = id;
        ++changes;
    }
}

bool VoiceLibrary::sameEffects (const std::vector<NodeSpec>& a, const std::vector<NodeSpec>& b) const
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
    {
        if (a[i].type != b[i].type || a[i].bypassed != b[i].bypassed)
            return false;
        const auto* info = registry.find (a[i].type);
        auto probe = info != nullptr ? info->create (NodeContext {}) : nullptr;
        if (probe == nullptr)
            return false;
        for (const auto& d : probe->getParameterDescriptors())
        {
            auto value = [&] (const NodeSpec& n)
            {
                auto it = n.params.find (d.id);
                return it != n.params.end() ? d.clamp (it->second) : d.defaultValue;
            };
            if (std::abs (value (a[i]) - value (b[i])) > 1e-4f)
                return false;
        }
    }
    return true;
}

bool VoiceLibrary::sameGraph (const NodeGraph& a, const NodeGraph& b) const
{
    if (! NodeGraph::sameStructure (a, b))
        return false;
    for (const auto& n : a.nodes)
    {
        const auto* m = b.findNode (n.id);
        if (m == nullptr)
            return false;
        if (n.type == "input" || n.type == "output" || n.type == "mixer" || n.type == "soundboard_source" || n.type == "limiter")
            continue;
        if (! sameEffects ({ n }, { *m }))
            return false;
    }
    return true;
}

//==============================================================================
juce::var VoiceLibrary::toVar() const
{
    juce::Array<juce::var> list;
    for (const auto& p : user)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("id", juce::String (p.id));
        o->setProperty ("name", p.name);
        o->setProperty ("description", p.description);
        o->setProperty ("effects", effectsToVar (p.effects));
        if (p.graph.has_value())
            o->setProperty ("graph", p.graph->toVar());
        list.add (juce::var (o));
    }
    auto* root = new juce::DynamicObject();
    root->setProperty ("active", juce::String (active));
    root->setProperty ("voices", list);
    return juce::var (root);
}

void VoiceLibrary::fromVar (const juce::var& v)
{
    user.clear();
    nextNumber = 1;
    if (auto* list = v.getProperty ("voices", {}).getArray())
    {
        for (const auto& item : *list)
        {
            if (! item.isObject() || (int) user.size() >= kMaxUserVoices)
                continue;
            VoicePreset p;
            p.id = item.getProperty ("id", "").toString().substring (0, 64).toStdString();
            if (p.id.rfind ("user_", 0) != 0 || find (p.id) != nullptr)
                p.id.clear();
            else
                nextNumber = std::max (nextNumber, juce::String (p.id.substr (5)).getIntValue() + 1);
            p.description = item.getProperty ("description", "").toString().substring (0, 500);
            p.effects = sanitise (effectsFromVar (item.getProperty ("effects", {})));
            const auto g = item.getProperty ("graph", {});
            if (g.isObject())
                if (auto graph = NodeGraph::fromVar (g); graph.has_value() && graph->validate (registry).empty())
                {
                    p.graph = std::move (*graph);
                    p.effects.clear();
                }
            p.name = item.getProperty ("name", "").toString();
            user.push_back (std::move (p));
            auto& added = user.back();
            added.name = uniqueName (added.name, added.id);
        }
        // Assign ids to entries that had none / a duplicate, after all real ids are known.
        for (auto& p : user)
            if (p.id.empty())
                p.id = nextId();
    }
    active = v.getProperty ("active", "").toString().substring (0, 64).toStdString();
    if (find (active) == nullptr)
        active.clear();
    ++changes;
}

} // namespace vc
