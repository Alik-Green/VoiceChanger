#pragma once

#include <deque>
#include <string>
#include <vector>

namespace vc {

/**
    Small ring buffer of recent warnings and errors (device fallbacks, failed
    opens, dropouts, UI errors) for the "Copy feedback report" block.
    Message thread only. Consecutive duplicates are counted, not repeated.
*/
class EventLog
{
public:
    enum class Level { info, warning, error };

    struct Entry
    {
        std::string time;   // caller-supplied wall-clock string
        Level level = Level::info;
        std::string text;
        int repeats = 1;
    };

    explicit EventLog (size_t capacity = 30) : cap (capacity) {}

    void add (Level level, std::string text, std::string time)
    {
        if (text.empty())
            return;
        if (! entries.empty() && entries.back().text == text && entries.back().level == level)
        {
            ++entries.back().repeats;
            entries.back().time = std::move (time);
            return;
        }
        entries.push_back ({ std::move (time), level, std::move (text), 1 });
        while (entries.size() > cap)
            entries.pop_front();
    }

    /** Newest last; `minLevel` filters out less severe entries. */
    std::vector<Entry> recent (Level minLevel = Level::warning) const
    {
        std::vector<Entry> out;
        for (const auto& e : entries)
            if ((int) e.level >= (int) minLevel)
                out.push_back (e);
        return out;
    }

    static const char* levelName (Level l) noexcept
    {
        return l == Level::error ? "ERROR" : l == Level::warning ? "WARN" : "info";
    }

private:
    size_t cap;
    std::deque<Entry> entries;
};

} // namespace vc
