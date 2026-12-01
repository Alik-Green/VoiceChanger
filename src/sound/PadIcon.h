#pragma once

#include <juce_core/juce_core.h>

#include <string>

namespace vc {

/**
    The default icon of a soundboard pad (PadSettings::icon == ""): picked from
    words in its name ("Air horn" -> megaphone, "Applause" -> hand, "Ta-da" ->
    party popper), else a generic sound icon. Ids are the embedded Lucide icons
    (ui/components/PadIconData.h). Pure; unit-tested.
*/
inline std::string autoPadIcon (const juce::String& padName)
{
    struct Rule { const char* words; const char* icon; };
    static constexpr Rule rules[] = {
        { "horn|airhorn|megaphone|announce", "megaphone" },
        { "laugh|lol|haha|giggle|chuckle", "laugh" },
        { "applause|clap|cheer|bravo", "hand" },
        { "ta-da|tada|party|celebrat|confetti|surprise", "party-popper" },
        { "boo|sad|cry|fail|womp|trombone|wah", "frown" },
        { "angry|rage|scream|yell|shout", "angry" },
        { "rimshot|drum|snare|cymbal|ba dum|badum", "drum" },
        { "guitar|riff", "guitar" },
        { "piano|keys", "piano" },
        { "music|song|tune|jingle|theme|beat", "music" },
        { "bell|ding|chime|ring", "bell-ring" },
        { "siren|alarm|alert|police|warning", "siren" },
        { "clock|tick|timer|countdown", "timer" },
        { "boom|bomb|explo|blast|nuke", "bomb" },
        { "fire|flame|burn", "flame" },
        { "zap|laser|electric|shock|pew", "zap" },
        { "thunder|storm|lightning", "cloud-lightning" },
        { "wind|whoosh|swoosh|woosh", "wind" },
        { "water|splash|rain|drip|flush", "droplets" },
        { "rocket|launch|space", "rocket" },
        { "car|horn honk|engine|vroom|race", "car" },
        { "train|choo", "train-front" },
        { "game|level|coin|mario|8-bit|8bit|retro", "gamepad-2" },
        { "sword|fight|battle|punch|hit|slap", "swords" },
        { "win|victory|champion|trophy", "trophy" },
        { "skull|death|dead|died|scary|horror|spooky", "skull" },
        { "ghost|boo!", "ghost" },
        { "love|heart|kiss|aww", "heart" },
        { "magic|sparkle|wow|shine", "sparkles" },
        { "cat|meow|purr", "cat" },
        { "dog|bark|woof", "dog" },
        { "bird|tweet|chirp|quack|duck", "bird" },
        { "baby", "baby" },
        { "movie|film|cinema|action|dramatic|drama", "clapperboard" },
        { "coffee|sip", "coffee" },
        { "beer|cheers|drink", "beer" },
        { "door|knock|creak", "door-open" },
        { "phone|call|ringtone", "phone" },
        { "correct|yes|right|success", "check" },
        { "wrong|no|buzzer|error|nope", "x" },
        { "what|huh|question", "circle-help" },
        { "voice|speech|talk|say", "mic" },
        { "radio|static", "radio" },
    };
    // Whole words or word starts, so "notification" doesn't match "no".
    juce::StringArray words;
    words.addTokens (padName.toLowerCase().replaceCharacters ("_.()[]", "      "), " ", "\"");
    const auto lower = " " + words.joinIntoString (" ") + " ";
    for (const auto& r : rules)
    {
        juce::StringArray keys;
        keys.addTokens (r.words, "|", "");
        for (const auto& k : keys)
            if (lower.contains (" " + k + " ") || (k.length() >= 4 && lower.contains (" " + k)))
                return r.icon;
    }
    return "audio-lines";
}

} // namespace vc
