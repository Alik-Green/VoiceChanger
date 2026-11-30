// CPU benchmark: every voice effect (and each pitch mode) at 48/96 kHz x
// 64/128/256-sample blocks, as % of the block period (real-time budget).
// Informational only - never fails. Only meaningful from a RELEASE build
// (CI: core-tests-linux (linux-release) and windows-build (MSVC Release)).
//
//   vc_bench [--markdown]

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
    double meanPct = 0.0, maxPct = 0.0;
};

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
    double total = 0.0, worst = 0.0;
    double phase = 0.0;
    for (int b = 0; b < warmBlocks + blocks; ++b)
    {
        for (int i = 0; i < bs; ++i, phase += 2.0 * 3.14159265358979 * 180.0 / sr)
            l[(size_t) i] = r[(size_t) i] = 0.3f * (float) std::sin (phase) + nd (rng);   // voice-ish tone + noise
        const auto t0 = std::chrono::steady_clock::now();
        node.process (in, out, bs);
        const double s = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        if (b >= warmBlocks)
        {
            total += s;
            worst = std::max (worst, s);
        }
    }
    return { 100.0 * total / (blocks * periodS), 100.0 * worst / periodS };
}

} // namespace

int main (int argc, char** argv)
{
    const bool md = argc > 1 && std::strcmp (argv[1], "--markdown") == 0;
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
        std::printf ("Mean %% of the block period (worst block in brackets), one effect, stereo, single thread.\n\n");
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
        std::printf ("Effect CPU benchmark (%s build): mean %% of block period [worst block]\n", build);
        std::printf ("%-26s", "effect");
        for (double sr : rates)
            for (int bs : sizes)
                std::printf ("  %3dk/%-3d        ", (int) (sr / 1000), bs);
        std::printf ("\n");
    }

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
                std::printf (md ? " %.2f%% (%.0f%%) |" : "  %6.2f%% [%5.0f%%]", res.meanPct, res.maxPct);
            }
        std::printf ("\n");
        std::fflush (stdout);
    }
    return 0;
}
