#include "PadIcons.h"

#include "PadIconData.h"
#include "sound/PadIcon.h"

#include <map>
#include <memory>

namespace vc::ui {

const std::vector<PadIconInfo>& padIcons()
{
    static const std::vector<PadIconInfo> list = []
    {
        std::vector<PadIconInfo> v;
        for (const auto& i : padicons::all)
            v.push_back ({ i.id, i.label });
        return v;
    }();
    return list;
}

bool isPadIcon (const std::string& id)
{
    for (const auto& i : padicons::all)
        if (id == i.id)
            return true;
    return false;
}

std::string effectivePadIcon (const std::string& icon, const juce::String& padName)
{
    return isPadIcon (icon) ? icon : autoPadIcon (padName);
}

namespace {
/** Parsed icons, freed with the other GUI singletons (before JUCE's leak check). */
struct IconCache final : private juce::DeletedAtShutdown
{
    ~IconCache() override { clearSingletonInstance(); }
    std::map<std::string, std::unique_ptr<juce::Drawable>> drawables;
    JUCE_DECLARE_SINGLETON_SINGLETHREADED_MINIMAL_INLINE (IconCache)
};
} // namespace

void drawPadIcon (juce::Graphics& g, const std::string& id, juce::Rectangle<float> area, juce::Colour colour)
{
    // Parsed once per icon (message thread only), recoloured per draw.
    auto& cache = IconCache::getInstance()->drawables;
    const std::string key = isPadIcon (id) ? id : std::string ("audio-lines");
    auto it = cache.find (key);
    if (it == cache.end())
    {
        std::unique_ptr<juce::Drawable> d;
        for (const auto& i : padicons::all)
            if (key == i.id)
                if (auto xml = juce::parseXML (juce::String::fromUTF8 (i.svg)))
                    d = juce::Drawable::createFromSVG (*xml);
        it = cache.emplace (key, std::move (d)).first;
    }
    if (it->second == nullptr)
        return;
    auto copy = it->second->createCopy();
    copy->replaceColour (juce::Colours::white, colour);
    // The 24x24 view box (not the strokes' bounds), so every icon has the same weight.
    const float side = juce::jmin (area.getWidth(), area.getHeight());
    const auto box = area.withSizeKeepingCentre (side, side);
    copy->draw (g, 1.0f, juce::AffineTransform::scale (side / 24.0f).translated (box.getX(), box.getY()));
}

} // namespace vc::ui
