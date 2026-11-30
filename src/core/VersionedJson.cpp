#include "VersionedJson.h"

namespace vc {

VersionedJsonFile::VersionedJsonFile (juce::File f, int current, std::vector<Migration> m)
    : file (std::move (f)), currentVersion (current), migrations (std::move (m))
{
}

int VersionedJsonFile::readVersion (const juce::var& object) noexcept
{
    if (! object.isObject())
        return 0;
    if (object.hasProperty ("schemaVersion"))
        return (int) object.getProperty ("schemaVersion", 0);
    if (object.hasProperty ("version"))           // Phase 1 files
        return (int) object.getProperty ("version", 0);
    return 1;                                     // unversioned: treat as v1
}

bool VersionedJsonFile::migrate (juce::var& object, int fromVersion) const
{
    auto* obj = object.getDynamicObject();
    if (obj == nullptr)
        return false;

    for (int v = fromVersion; v < currentVersion; ++v)
    {
        const Migration* step = nullptr;
        for (const auto& m : migrations)
            if (m.fromVersion == v)
                step = &m;
        if (step == nullptr)
            return false;
        step->apply (*obj);
        obj->setProperty ("schemaVersion", v + 1);
    }
    return true;
}

VersionedLoad VersionedJsonFile::load() const
{
    VersionedLoad r;
    if (! file.existsAsFile())
        return r;
    r.exists = true;

    juce::var parsed;
    if (const auto res = juce::JSON::parse (file.loadFileAsString(), parsed); res.failed() || ! parsed.isObject())
    {
        r.error = "invalid JSON";
        return r;
    }

    r.fileVersion = readVersion (parsed);
    if (r.fileVersion > currentVersion)
    {
        r.newerThanApp = true;
        r.valid = true;
        r.data = parsed;
        return r;
    }

    if (r.fileVersion < currentVersion)
    {
        if (! migrate (parsed, r.fileVersion))
        {
            r.error = "no migration from version " + std::to_string (r.fileVersion);
            return r;
        }
        r.migrated = true;
    }

    if (auto* obj = parsed.getDynamicObject())
        obj->removeProperty ("version");    // legacy key
    r.valid = true;
    r.data = parsed;
    return r;
}

bool VersionedJsonFile::save (const juce::var& object) const
{
    auto* obj = object.getDynamicObject();
    if (obj == nullptr || ! file.getParentDirectory().createDirectory())
        return false;

    obj->setProperty ("schemaVersion", currentVersion);

    if (file.existsAsFile())
    {
        juce::var existing;
        if (juce::JSON::parse (file.loadFileAsString(), existing).wasOk())
        {
            const int v = readVersion (existing);
            if (v != currentVersion)
            {
                auto backup = file.getSiblingFile (file.getFileName() + ".v" + juce::String (v) + ".bak");
                if (! backup.existsAsFile())
                    file.copyFileTo (backup);
            }
        }
    }

    juce::TemporaryFile temp (file);
    if (! temp.getFile().replaceWithText (juce::JSON::toString (object)))
        return false;
    return temp.overwriteTargetFileWithTemporary();
}

} // namespace vc
