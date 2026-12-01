#pragma once

#include <juce_core/juce_core.h>

#include <future>

namespace vc::app {

/**
    The Keyword trigger's speech model (PocketSphinx US English, ~10 MB) is
    embedded in the exe as a zip. On start-up a background thread unpacks it
    once to %APPDATA%/VoiceChanger/speech/<version>/ and points the keyword
    nodes at it (speech::setModelDirectory); later starts only check the
    marker file. Nodes created before it finishes reload automatically.
*/
/** Keep the future until shutdown (its destructor waits for the unpack). */
std::future<juce::File> installSpeechModelAsync();

/** Same, synchronously (screenshots, self-test). Returns the folder, or an
    empty File when the model isn't embedded in this build. */
juce::File installSpeechModel();

} // namespace vc::app
