// CPU benchmark: every voice effect (and each pitch mode) at 48/96 kHz x
// 64/128/256-sample blocks, as % of the block period (real-time budget).
// Informational only - never fails. Only meaningful from a RELEASE build
// (CI: core-tests-linux (linux-release) and windows-build (MSVC Release)).
//
//   vc_bench [--markdown] [--json-out <file>]
//   vc_bench --latency      (latency table for docs/LATENCY.md; no timing)
//
// Per cell: mean, p50, p99 and max block time as % of the block period.
// Worst-case matters more than the mean for a real-time callback: a block
// over 100 % is a dropout.

#include "graph/NodeRegistry.h"
#include "graph/NodeBenchmark.h"
#include "nodes/PitchBufferAdvice.h"
#include "nodes/PitchShiftNode.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace vc;

namespace {

std::string jsonEscape (const std::string& s)
{
    std::string o;
    for (char c : s)
        o += (c == '"' || c == '\\') ? std::string ("\\") + c : std::string (1, c);
    return o;
}

/** Markdown table: reported latency (and creative delay) of every voice
    effect - each pitch mode separately - at every supported rate. The tests
    check that the measured delay equals the reported one at each rate. */
int printLatencyTable()
{
    const double rates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
    std::printf ("| Effect |");
    for (double r : rates)
        std::printf (" %g kHz |", r / 1000.0);
    std::printf ("\n|---|");
    for (size_t i = 0; i < std::size (rates); ++i)
        std::printf ("---:|");
    std::printf ("\n");
    auto row = [&] (const std::string& label, const std::string& type, int pitchMode)
    {
        std::printf ("| %s |", label.c_str());
        for (double r : rates)
        {
            auto node = builtinNodeRegistry().create (type, {});
            if (pitchMode >= 0)
                node->setParameter ("mode", (float) pitchMode);
            node->prepare (r, 256);
            const int lat = node->getLatencySamples(), creative = node->getCreativeDelaySamples();
            if (lat == 0 && creative == 0)
                std::printf (" 0 |");
            else if (lat > 0)
                std::printf (" %.1f ms (%d) |", 1000.0 * lat / r, lat);
            else
                std::printf (" 0 (creative %.1f ms) |", 1000.0 * creative / r);
        }
        std::printf ("\n");
    };
    for (const auto* info : builtinNodeRegistry().list())
        if (info->isUserEffect && info->available)
        {
            if (info->typeId == "pitch_shift")
                for (int m = 0; m < PitchShiftNode::numModes; ++m)
                    row (std::string ("Pitch Shift: ") + PitchShiftNode::modeName (m), info->typeId, m);
            else
                row (info->displayName, info->typeId, -1);
        }
    return 0;
}

} // namespace

int main (int argc, char** argv)
{
    bool md = false;
    const char* jsonPath = nullptr;
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp (argv[i], "--markdown") == 0)
            md = true;
        else if (std::strcmp (argv[i], "--json-out") == 0 && i + 1 < argc)
            jsonPath = argv[++i];
        else if (std::strcmp (argv[i], "--latency") == 0)
            return printLatencyTable();
    }
#if defined(NDEBUG)
    const char* build = "release";
#else
    const char* build = "DEBUG (numbers are misleading; use a release build)";
#endif

    struct Item { std::string label, type; int pitchMode; };
    std::vector<Item> items;
    for (const auto* info : builtinNodeRegistry().list())
        if (info->isUserEffect && info->available)
        {
            if (info->typeId == "pitch_shift")
                for (int m = 0; m < PitchShiftNode::numModes; ++m)
                    items.push_back ({ std::string ("pitch: ") + PitchShiftNode::modeName (m), info->typeId, m });
            else
                items.push_back ({ info->typeId, info->typeId, -1 });
        }

    const double rates[] = { 48000.0, 96000.0 };
    const int sizes[] = { 64, 128, 256 };

    if (md)
    {
        std::printf ("### Effect CPU benchmark (%s build, measured on the machine that ran it)\n\n", build);
        std::printf ("Block time as %% of the block period: mean / p99 (max), one effect, stereo, single thread. "
                     "Over 100%% = that block would drop out.\n\n");
        std::printf ("| Effect |");
        for (double sr : rates)
            for (int bs : sizes)
                std::printf (" %d k / %d |", (int) (sr / 1000), bs);
        std::printf ("\n|---|");
        for (int i = 0; i < 6; ++i)
            std::printf ("---:|");
        std::printf ("\n");
    }
    else
    {
        std::printf ("Effect CPU benchmark (%s build): %% of block period, mean / p99 [max]\n", build);
        std::printf ("%-26s", "effect");
        for (double sr : rates)
            for (int bs : sizes)
                std::printf ("  %3dk/%-3d               ", (int) (sr / 1000), bs);
        std::printf ("\n");
    }

    std::string json = std::string ("{\n  \"schemaVersion\": 1,\n  \"build\": \"") + build
                       + "\",\n  \"unit\": \"percent of block period\",\n  \"results\": [";
    bool firstJson = true;
    for (const auto& item : items)
    {
        std::printf (md ? "| %s |" : "%-26s", item.label.c_str());
        for (double sr : rates)
            for (int bs : sizes)
            {
                auto node = builtinNodeRegistry().create (item.type, {});
                if (item.pitchMode >= 0)
                    node->setParameter ("mode", (float) item.pitchMode);
                if (item.pitchMode >= 0)
                    node->setParameter ("semitones", 4.0f);
                const auto res = benchmarkNode (*node, sr, bs, 2.0);
                std::printf (md ? " %.2f / %.1f (%.0f) |" : "  %6.2f / %6.1f [%5.0f]", res.meanPct, res.p99Pct, res.maxPct);
                char buf[512];
                std::snprintf (buf, sizeof (buf),
                               "%s\n    { \"effect\": \"%s\", \"type\": \"%s\", \"pitchMode\": %d, \"sampleRate\": %d, "
                               "\"blockSize\": %d, \"meanPct\": %.3f, \"p50Pct\": %.3f, \"p99Pct\": %.3f, \"p999Pct\": %.3f, \"maxPct\": %.3f }",
                               firstJson ? "" : ",", jsonEscape (item.label).c_str(), jsonEscape (item.type).c_str(), item.pitchMode,
                               (int) sr, bs, res.meanPct, res.p50Pct, res.p99Pct, res.p999Pct, res.maxPct);
                json += buf;
                firstJson = false;
            }
        std::printf ("\n");
        std::fflush (stdout);
    }
    json += "\n  ],\n  \"pitchMinBuffer\": [";

    // Minimum recommended buffer per pitch mode (the same measurement the app
    // runs on the user's PC): smallest size with p99 <= budget and p99.9 < 100 %.
    if (md)
    {
        std::printf ("\n### Pitch: minimum recommended buffer (p99 <= %.0f %% of the period, p99.9 < 100 %%)\n\n",
                     pitchAdviceP99BudgetPct);
        std::printf ("| Mode | Latency | 48 kHz | 96 kHz |\n|---|---:|---:|---:|\n");
    }
    else
    {
        std::printf ("\nPitch: minimum recommended buffer (p99 <= %.0f%%, p99.9 < 100%%)\n", pitchAdviceP99BudgetPct);
    }
    const auto a48 = measurePitchAdvice (48000.0, 2.0), a96 = measurePitchAdvice (96000.0, 2.0);
    bool firstAdvice = true;
    for (size_t m = 0; m < a48.size() && m < a96.size(); ++m)
    {
        auto cell = [] (const PitchModeAdvice& a)
        {
            return a.minBlockSize > 0 ? std::to_string (a.minBlockSize) + " samples" : std::string ("> 1024");
        };
        std::printf (md ? "| %s | %.1f ms | %s | %s |\n" : "  %-24s %6.1f ms   48k: %-14s 96k: %s\n",
                     PitchShiftNode::modeName ((int) m), 1000.0 * a48[m].latencySamples / 48000.0, cell (a48[m]).c_str(),
                     cell (a96[m]).c_str());
        for (const auto* a : { &a48[m], &a96[m] })
        {
            char buf[256];
            std::snprintf (buf, sizeof (buf), "%s\n    { \"mode\": \"%s\", \"sampleRate\": %d, \"minBlockSize\": %d }",
                           firstAdvice ? "" : ",", PitchShiftNode::modeName ((int) m), a == &a48[m] ? 48000 : 96000, a->minBlockSize);
            json += buf;
            firstAdvice = false;
        }
    }
    json += "\n  ]\n}\n";
    if (jsonPath != nullptr)
    {
        if (auto* f = std::fopen (jsonPath, "wb"))
        {
            std::fwrite (json.data(), 1, json.size(), f);
            std::fclose (f);
        }
        else
        {
            std::fprintf (stderr, "cannot write %s\n", jsonPath);
            return 1;
        }
    }
    return 0;
}
