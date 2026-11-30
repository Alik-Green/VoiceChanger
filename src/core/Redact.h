#pragma once

#include <cstring>
#include <string>
#include <vector>

namespace vc {

/**
    Removes personal details from text that will be pasted into a bug report:
    the user's home folder (also with forward slashes and in lower case), the
    Windows account name and the computer name. Device names are kept: they are
    needed to diagnose audio problems and come from the hardware vendor.
*/
struct PersonalInfo
{
    std::string homePath;      // e.g. C:\Users\alikg
    std::string userName;      // e.g. alikg
    std::string computerName;  // e.g. DESKTOP-1234
    std::string fullName;      // e.g. Alex Smith
};

/** "Alex's AirPods" -> "<name>'s AirPods" (ASCII or typographic apostrophe). */
inline std::string redactPossessives (std::string text)
{
    auto isLetter = [] (unsigned char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c >= 0x80; };
    for (const std::string mark : { std::string ("'s "), std::string ("\xE2\x80\x99s ") })
    {
        size_t pos = 0;
        while ((pos = text.find (mark, pos)) != std::string::npos)
        {
            size_t start = pos;
            while (start > 0 && isLetter ((unsigned char) text[start - 1]))
                --start;
            // Only capitalised words, and not English contractions ("It's", "There's").
            const auto word = text.substr (start, pos - start);
            static const char* const contractions[] = { "It", "That", "There", "Here", "What", "Let", "Who",
                                                        "He", "She", "Where", "This", "Everything", "Nothing" };
            bool skip = word.empty() || ! (word[0] >= 'A' && word[0] <= 'Z');
            for (auto* c : contractions)
                skip = skip || word == c;
            if (! skip)
            {
                text.replace (start, pos - start, "<name>");
                pos = start + 6 + mark.size();
            }
            else
            {
                pos += mark.size();
            }
        }
    }
    return text;
}

inline std::string replaceAllCaseInsensitive (std::string text, const std::string& what, const std::string& with)
{
    if (what.size() < 2)   // never redact 1-letter tokens (would mangle normal text)
        return text;
    auto lower = [] (std::string s)
    {
        for (auto& c : s)
            if (c >= 'A' && c <= 'Z')
                c = (char) (c - 'A' + 'a');
        return s;
    };
    const auto needle = lower (what);
    std::string hay = lower (text);
    size_t pos = 0;
    while ((pos = hay.find (needle, pos)) != std::string::npos)
    {
        text.replace (pos, what.size(), with);
        hay.replace (pos, what.size(), with);
        pos += with.size();
    }
    return text;
}

inline std::string redactPersonal (std::string text, const PersonalInfo& p)
{
    if (! p.homePath.empty())
    {
        auto forward = p.homePath;
        for (auto& c : forward)
            if (c == '\\')
                c = '/';
        text = replaceAllCaseInsensitive (text, p.homePath, "%USERPROFILE%");
        text = replaceAllCaseInsensitive (text, forward, "%USERPROFILE%");
    }
    if (p.fullName.size() >= 3)
        text = replaceAllCaseInsensitive (text, p.fullName, "<name>");
    if (p.userName.size() >= 3)
        text = replaceAllCaseInsensitive (text, p.userName, "<user>");
    if (p.computerName.size() >= 3)
        text = replaceAllCaseInsensitive (text, p.computerName, "<computer>");
    return redactPossessives (text);
}

} // namespace vc
