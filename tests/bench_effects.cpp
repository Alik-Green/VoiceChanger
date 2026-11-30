// CPU benchmark: every voice effect (and each pitch mode) at 48/96 kHz x
// 64/128/256-sample blocks, as % of the block period (real-time budget).
// Informational only - never fails. Only meaningful from a RELEASE build
// (CI: core-tests-linux (linux-release) and windows-build (MSVC Release)).
//
//   vc_bench [--markdown] [--json-out <file>]
//
// Per cell: mean, p50, p99 and max block time as % of the block period.
// Worst-case matters more than the mean for a real-time callback: a block
// over 100 % is a dropout.

#include "graph/NodeRegistry.h"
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

struct Result
{
    double meanPct = 0.0, p50Pct = 0.0, p99Pct = 0.0, maxPct = 0.0;
};

double percentile (std::vector<double> v, double q)
{
    if (v.empty())
        return 0.0;
    const auto k = (size_t) std::min ((double) v.size() - 1.0, std::ceil (q * (double) v.size()) - 1.0);
    std::nth_element (v.begin(), v.begin() + (std::ptrdiff_t) k, v.end());
    return v[k];
}

std::string jsonEscape (const std::string& s)
{
    std::string o;
    for (char c : s)
        o += (c == '"' || c == '\\') ? std::string ("\\") + c : std::string (1, c);
    return o;
}

Result run (IAudioNode& node, double sr, int bs)
{
    node.prepare (sr, bs);
    std::vector<float> l ((size_t) bs), r ((size_t) bs);
    float* ch[2] = { l.data(), r.data() };
    std::vector<AudioView> in { { ch, 2, bs, false } }, out { { ch, 2, bs, false } };
    std::mt19937 rng (1);
    std::normal_distribution<float> nd (0.0f, 0.1f);

    const int warmBlocks = (int) (0.25 * sr / bs), blocks = (int) (2.0 * sr / bs);
    const double periodS = bs / sr;
    std::vector<double> times;
    times.reserve ((size_t) blocks);
    double phase = 0.0;
    for (int b = 0; b < warmBlocks + blocks; ++b)
    {
        for (int i = 0; i < bs; ++i, phase += 2.0 * 3.14159265358979 * 180.0 / sr)
            l[(size_t) i] = r[(size_t) i] = 0.3f * (float) std::sin (phase) + nd (rng);   // voice-ish tone + noise
        const auto t0 = std::chrono::steady_clock::now();
        node.process (in, out, bs);
        const double s = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        if (b >= warmBlocks)
            times.push_back (s);
    }
    double total = 0.0, worst = 0.0;
    for (double t : times)
    {
        total += t;
        worst = std::max (worst, t);
    }
    const double k = 100.0 / periodS;
    return { k * total / (double) times.size(), k * percentile (times, 0.50), k * percentile (times, 0.99), k * worst };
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
                const auto res = run (*node, sr, bs);
                std::printf (md ? " %.2f / %.1f (%.0f) |" : "  %6.2f / %6.1f [%5.0f]", res.meanPct, res.p99Pct, res.maxPct);
                char buf[512];
                std::snprintf (buf, sizeof (buf),
                               "%s\n    { \"effect\": \"%s\", \"type\": \"%s\", \"pitchMode\": %d, \"sampleRate\": %d, "
                               "\"blockSize\": %d, \"meanPct\": %.3f, \"p50Pct\": %.3f, \"p99Pct\": %.3f, \"maxPct\": %.3f }",
                               firstJson ? "" : ",", jsonEscape (item.label).c_str(), jsonEscape (item.type).c_str(), item.pitchMode,
                               (int) sr, bs, res.meanPct, res.p50Pct, res.p99Pct, res.maxPct);
                json += buf;
                firstJson = false;
            }
        std::printf ("\n");
        std::fflush (stdout);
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
