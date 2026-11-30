#pragma once

#include <juce_core/juce_core.h>

#include <functional>
#include <string>
#include <vector>

namespace vc {

/**
    Schema-versioned JSON files with forward migrations.

    Every persisted file carries "schemaVersion" (an integer). On load, the
    migrations from the file's version up to `currentVersion` run in order, so
    data written by any older release still loads. Phase 1 files used the key
    "version" instead; it is read as the schema version.

    Rules for adding a version:
      1. Bump currentVersion.
      2. Add a Migration { fromVersion = old, ... } that edits the object in place.
      3. Add a fixture written by the OLD code to tests/fixtures and a test.

    A file from a NEWER release is loaded best-effort (unknown keys ignored),
    flagged `newerThanApp`, and is NOT overwritten until the user changes
    something; before the first overwrite a backup "<name>.v<N>.bak" is kept.
    The same backup is kept before an older file is first upgraded.

    Message thread only (file I/O).
*/
struct Migration
{
    int fromVersion;                                     // migrates fromVersion -> fromVersion + 1
    std::function<void (juce::DynamicObject&)> apply;
};

struct VersionedLoad
{
    juce::var data;              // migrated object (or empty var if missing/invalid)
    int fileVersion = 0;         // version found in the file (0 = no file / invalid)
    bool exists = false;
    bool valid = false;
    bool migrated = false;
    bool newerThanApp = false;
    std::string error;
};

class VersionedJsonFile
{
public:
    VersionedJsonFile (juce::File file, int currentVersion, std::vector<Migration> migrations = {});

    VersionedLoad load() const;

    /** Sets "schemaVersion", writes atomically (temp + replace). Backs up an
        older/newer file once before replacing it. */
    bool save (const juce::var& object) const;

    const juce::File& getFile() const noexcept { return file; }
    int getCurrentVersion() const noexcept { return currentVersion; }

    /** Pure migration step, exposed for tests. Returns false if no path exists. */
    bool migrate (juce::var& object, int fromVersion) const;

    static int readVersion (const juce::var& object) noexcept;

private:
    juce::File file;
    int currentVersion;
    std::vector<Migration> migrations;
};

} // namespace vc
