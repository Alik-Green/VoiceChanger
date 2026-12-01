#include "SpeechModel.h"

#include "core/SettingsStore.h"
#include "nodes/KeywordTrigger.h"

#if VC_EMBEDDED_SPEECH_MODEL
 #include <BinaryData.h>
#endif


namespace vc::app {

namespace {
constexpr const char* kModelVersion = "pocketsphinx-5.0.4-en-us";
}

juce::File installSpeechModel()
{
#if VC_EMBEDDED_SPEECH_MODEL
    const auto base = SettingsStore::getAppDataDirectory().getChildFile ("speech").getChildFile (kModelVersion);
    const auto modelDir = base.getChildFile ("en-us");
    const auto marker = base.getChildFile ("installed.txt");
    const auto size = juce::String ((int) VcSpeechData::speechenus_zipSize);
    if (! marker.existsAsFile() || marker.loadFileAsString().trim() != size)
    {
        base.deleteRecursively();
        base.createDirectory();
        juce::MemoryInputStream in (VcSpeechData::speechenus_zip, (size_t) VcSpeechData::speechenus_zipSize, false);
        juce::ZipFile zip (in);
        const auto result = zip.uncompressTo (base, true);
        if (result.failed() || ! modelDir.getChildFile ("cmudict-en-us.dict").existsAsFile())
        {
            DBG ("Speech model unpack failed: " + result.getErrorMessage());
            return {};
        }
        marker.replaceWithText (size);
    }
    speech::setModelDirectory (modelDir.getFullPathName().toStdString());
    return modelDir;
#else
    return {};
#endif
}

std::future<juce::File> installSpeechModelAsync()
{
    return std::async (std::launch::async, [] { return installSpeechModel(); });
}

} // namespace vc::app
