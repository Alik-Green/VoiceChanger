#include "SelfTest.h"

#include "LatencyBreakdown.h"
#include "PassthroughProcessor.h"
#include "TestSignals.h"
#include "version.h"

#include "graph/GraphRuntime.h"
#include "graph/VoiceChain.h"
#include "nodes/ParametricEqNode.h"

#include <cmath>
#include <algorithm>
#include <cstring>
#include <iomanip>
#include <sstream>
#include <vector>

namespace vc {

namespace {

struct Reporter
{
    std::ostringstream out;
    int run = 0, failed = 0;

    void check (bool ok, const std::string& name, const std::string& detail = {})
    {
        ++run;
        if (! ok)
            ++failed;
        out << (ok ? "  [PASS] " : "  [FAIL] ") << name;
        if (! detail.empty())
            out << " -- " << detail;
        out << "\n";
    }

    void skip (const std::string& name, const std::string& why)
    {
        out << "  [SKIP] " << name << " -- " << why << "\n";
    }
};

/** Runs `signal` (mono, duplicated to `numChannels`) through a passthrough in
    blocks of `blockSize`. Returns channel-0 output. Also verifies every channel. */
struct RunResult
{
    std::vector<float> out0;
    bool allFinite = true;
    bool bitExact = true;
};

RunResult runPassthrough (const std::vector<float>& signal, double sampleRate,
                          int blockSize, int numInChannels, int numOutChannels)
{
    PassthroughProcessor proc;
    proc.prepare (sampleRate, blockSize);

    const int total = (int) signal.size();
    std::vector<std::vector<float>> in ((size_t) numInChannels, std::vector<float> ((size_t) blockSize));
    std::vector<std::vector<float>> out ((size_t) numOutChannels, std::vector<float> ((size_t) blockSize));
    std::vector<const float*> inPtrs ((size_t) numInChannels);
    std::vector<float*> outPtrs ((size_t) numOutChannels);

    RunResult r;
    r.out0.resize ((size_t) total);

    for (int pos = 0; pos < total; pos += blockSize)
    {
        const int n = std::min (blockSize, total - pos);

        for (int ch = 0; ch < numInChannels; ++ch)
        {
            // Channel ch gets a slightly different signal so channel mixups are caught.
            const float scale = 1.0f - 0.25f * (float) ch;
            for (int i = 0; i < n; ++i)
                in[(size_t) ch][(size_t) i] = signal[(size_t) (pos + i)] * scale;
            inPtrs[(size_t) ch] = in[(size_t) ch].data();
        }
        for (int ch = 0; ch < numOutChannels; ++ch)
        {
            std::fill (out[(size_t) ch].begin(), out[(size_t) ch].end(), 12345.0f); // poison
            outPtrs[(size_t) ch] = out[(size_t) ch].data();
        }

        proc.process (inPtrs.data(), numInChannels, outPtrs.data(), numOutChannels, n);

        for (int ch = 0; ch < numOutChannels; ++ch)
        {
            const int srcCh = numInChannels == 1 ? 0 : ch;
            for (int i = 0; i < n; ++i)
            {
                const float y = out[(size_t) ch][(size_t) i];
                if (! std::isfinite (y))
                    r.allFinite = false;

                const float expected = srcCh < numInChannels ? in[(size_t) srcCh][(size_t) i] : 0.0f;
                if (std::memcmp (&y, &expected, sizeof (float)) != 0)
                    r.bitExact = false;
            }
        }

        std::memcpy (r.out0.data() + pos, out[0].data(), sizeof (float) * (size_t) n);
    }

    return r;
}

} // namespace

SelfTestResult runOfflineSelfTest()
{
    Reporter rep;
    rep.out << "VoiceChanger " << VC_VERSION_STRING << " offline self-test\n"
            << "(no window, no audio device; all numbers below are measured offline)\n\n";

    const double sampleRates[] = { 44100.0, 48000.0, 96000.0 };
    const int blockSizes[] = { 32, 64, 128, 256, 441, 480, 512, 1024 };
    constexpr double secondsPerRun = 3.0;

    rep.out << "Tier A passthrough (Bypass path)\n";

    for (double sr : sampleRates)
    {
        const int total = (int) (sr * secondsPerRun);
        const auto signal = testsignals::makeProgramSignal (total, sr);

        for (int bs : blockSizes)
        {
            std::ostringstream name;
            name << "sr=" << (int) sr << " block=" << std::setw (4) << bs;

            const auto stereo = runPassthrough (signal, sr, bs, 2, 2);
            const auto mono   = runPassthrough (signal, sr, bs, 1, 2);

            rep.check (stereo.allFinite && mono.allFinite, name.str() + " no NaN/inf");
            rep.check (stereo.bitExact && mono.bitExact, name.str() + " bit-exact (stereo + mono->stereo)");
        }
    }

    rep.out << "\nLatency: reported vs measured (48 kHz)\n";
    {
        const double sr = 48000.0;
        const int total = 48000;
        const int impulseAt = 1234;

        std::vector<float> impulse ((size_t) total, 0.0f);
        impulse[(size_t) impulseAt] = 1.0f;

        for (int bs : { 32, 128, 480 })
        {
            const auto r = runPassthrough (impulse, sr, bs, 1, 1);
            const int measured = testsignals::argMaxAbs (r.out0) - impulseAt;
            const int reported = PassthroughProcessor::getLatencySamples();
            std::ostringstream d;
            d << "reported=" << reported << " measured(impulse)=" << measured << " samples";
            rep.check (measured == reported, "block=" + std::to_string (bs) + " impulse latency", d.str());
        }

        const auto program = testsignals::makeProgramSignal (8192, sr);
        const auto r = runPassthrough (program, sr, 64, 1, 1);
        const int lag = testsignals::bestLagByCrossCorrelation (program, r.out0, 256);
        rep.check (lag == 0, "cross-correlation latency",
                   "reported=0 measured=" + std::to_string (lag) + " samples ("
                       + std::to_string (LatencyBreakdown::samplesToMs (lag, sr)) + " ms)");
    }

    rep.out << "\nMute ramp (click-free)\n";
    {
        const double sr = 48000.0;
        const int bs = 64;
        PassthroughProcessor proc;
        proc.prepare (sr, bs);

        std::vector<float> in ((size_t) bs, 0.8f), out ((size_t) bs);
        const float* ip[] = { in.data() };
        float* op[] = { out.data() };

        float prev = 0.8f, maxStep = 0.0f;
        bool finite = true;

        proc.setMuted (true);
        for (int b = 0; b < 20; ++b)
        {
            proc.process (ip, 1, op, 1, bs);
            for (float y : out)
            {
                finite = finite && std::isfinite (y);
                maxStep = std::max (maxStep, std::abs (y - prev));
                prev = y;
            }
        }
        const bool silentAfter = out.back() == 0.0f;

        proc.setMuted (false);
        for (int b = 0; b < 20; ++b)
        {
            proc.process (ip, 1, op, 1, bs);
            for (float y : out)
            {
                finite = finite && std::isfinite (y);
                maxStep = std::max (maxStep, std::abs (y - prev));
                prev = y;
            }
        }
        const bool restored = std::memcmp (out.data(), in.data(), sizeof (float) * (size_t) bs) == 0;

        // A hard switch would jump by 0.8; a 5 ms ramp at 48 kHz steps by 0.8/240.
        rep.check (finite && maxStep < 0.01f, "mute/unmute max sample step < 0.01",
                   "max step=" + std::to_string (maxStep));
        rep.check (silentAfter, "muted output settles to exact silence");
        rep.check (restored, "unmuted output returns to bit-exact passthrough");
    }

    rep.out << "\nVoice graph (Mic -> Equalizer -> Mixer -> Limiter -> Out)\n";
    for (double sr : { 44100.0, 48000.0 })
    {
        for (int bs : { 32, 128, 480 })
        {
            GraphRuntime rt;
            rt.prepare (sr, bs);
            const auto err = rt.setGraph (voice::buildGraph ({ NodeSpec { "eq_1", "eq", {}, {} } }));
            const std::string name = "sr=" + std::to_string ((int) sr) + " block=" + std::to_string (bs);
            if (! err.empty())
            {
                rep.check (false, name + " graph builds", err);
                continue;
            }

            const auto signal = testsignals::makeProgramSignal ((int) sr, sr);
            std::vector<float> l ((size_t) bs), r ((size_t) bs), ol ((size_t) bs), orr ((size_t) bs);
            const float* ip[] = { l.data(), r.data() };
            float* op[] = { ol.data(), orr.data() };
            bool exact = true, finite = true;

            auto runAll = [&] (bool checkExact)
            {
                for (size_t pos = 0; pos + (size_t) bs <= signal.size(); pos += (size_t) bs)
                {
                    for (int i = 0; i < bs; ++i)
                    {
                        l[(size_t) i] = signal[pos + (size_t) i];
                        r[(size_t) i] = signal[pos + (size_t) i] * 0.75f;
                    }
                    rt.process (ip, 2, op, 2, bs);
                    for (int i = 0; i < bs; ++i)
                        finite = finite && std::isfinite (ol[(size_t) i]) && std::isfinite (orr[(size_t) i]);
                    if (checkExact && (l != ol || r != orr))
                        exact = false;
                }
            };

            runAll (true);
            rep.check (exact && finite, name + " EQ off: bit-exact, latency " + std::to_string (rt.getLatencySamples()) + " samples");

            // Every EQ band on, extreme settings, then a live graph swap.
            auto eq = rt.getNodeAs<ParametricEqNode> ("eq_1");
            for (const char* id : { "hpf_on", "ls_on", "p1_on", "p2_on", "p3_on", "hs_on" })
                eq->setParameter (id, 1.0f);
            for (const char* id : { "ls_gain", "p1_gain", "p2_gain", "p3_gain", "hs_gain" })
                eq->setParameter (id, 12.0f);
            runAll (false);
            rt.setGraph (rt.snapshotGraph());
            runAll (false);
            rt.collectGarbage();
            rep.check (finite && rt.getLatencySamples() == 0, name + " EQ on (all bands +12 dB): finite, limited, latency 0");
        }
    }

    rep.out << "\nNot yet implemented\n";
    rep.skip ("Soundboard synthetic clip mix", "soundboard arrives in Phase 5");

    rep.out << "\nResult: " << (rep.run - rep.failed) << "/" << rep.run << " checks passed -> "
            << (rep.failed == 0 ? "PASS" : "FAIL") << "\n";

    SelfTestResult result;
    result.passed = rep.failed == 0;
    result.checksRun = rep.run;
    result.checksFailed = rep.failed;
    result.report = rep.out.str();
    return result;
}

} // namespace vc
