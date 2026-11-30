// Monitor bridge: second output device on its own clock (drift, rates, stalls, RT safety).

#include "TestHarness.h"
#include "AllocationGuard.h"

#include "monitor/MonitorBridge.h"
#include "monitor/MonitorPolicy.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <random>
#include <thread>
#include <vector>

using namespace vc;

namespace {

constexpr double kPi = 3.14159265358979323846;

/**
    Event-driven simulation of two devices with independent clocks: the
    producer runs at pRate x (1 + pPpm), the consumer at cRate x (1 + cPpm),
    both in REAL seconds. Single-threaded, deterministic.
*/
struct Sim
{
    MonitorBridge& bridge;
    double pRate, cRate;
    int pBlock, cBlock;
    double pPpm = 0.0, cPpm = 0.0;
    double freq = 1000.0;
    bool jitterConsumer = false;

    double tP = 0.0, tC = 0.0;
    std::uint64_t produced = 0;
    std::vector<float> out;            // consumer output (left)
    std::vector<double> fillSamples;   // fill (ms) after each pull
    std::vector<double> targetSamples;
    std::mt19937 rng { 1234 };
    bool producerRunning = true, consumerRunning = true;

    void run (double seconds)
    {
        const double end = std::max (tP, tC) + seconds;
        std::vector<float> pl ((size_t) pBlock), cl (4096), cr (4096);
        while (std::min (tP, tC) < end)
        {
            if (tP <= tC)
            {
                for (int i = 0; i < pBlock; ++i)
                    pl[(size_t) i] = (float) (0.5 * std::sin (2.0 * kPi * freq * (double) (produced + (std::uint64_t) i) / pRate));
                const float* ch[] = { pl.data() };
                if (producerRunning)
                {
                    bridge.push (ch, 1, pBlock);
                    produced += (std::uint64_t) pBlock;
                }
                tP += pBlock / (pRate * (1.0 + pPpm * 1e-6));
            }
            else
            {
                int n = cBlock;
                if (jitterConsumer)
                    n = std::uniform_int_distribution<int> (cBlock / 2, cBlock * 3 / 2) (rng);
                if (consumerRunning)
                {
                    float* o[] = { cl.data(), cr.data() };
                    bridge.pull (o, 2, n);
                    out.insert (out.end(), cl.begin(), cl.begin() + n);
                    const auto s = bridge.getStats();
                    fillSamples.push_back (s.fillMs);
                    targetSamples.push_back (s.targetMs);
                }
                tC += n / (cRate * (1.0 + cPpm * 1e-6));
            }
        }
    }
};

/** Cycles per sample from upward zero crossings (linear interpolation) over [from, to). */
double measureCyclesPerSample (const std::vector<float>& x, size_t from, size_t to)
{
    double first = -1.0, last = -1.0;
    int crossings = 0;
    for (size_t i = from + 1; i < to; ++i)
        if (x[i - 1] < 0.0f && x[i] >= 0.0f)
        {
            const double pos = (double) (i - 1) + x[i - 1] / (double) (x[i - 1] - x[i]);
            if (first < 0.0)
                first = pos;
            last = pos;
            ++crossings;
        }
    return crossings > 1 ? (crossings - 1) / (last - first) : 0.0;
}

double rms (const std::vector<float>& x, size_t from, size_t to)
{
    double s = 0.0;
    for (size_t i = from; i < to; ++i)
        s += (double) x[i] * x[i];
    return std::sqrt (s / (double) std::max<size_t> (1, to - from));
}

float maxStep (const std::vector<float>& x, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = from + 1; i < to; ++i)
        m = std::max (m, std::abs (x[i] - x[i - 1]));
    return m;
}

void checkClean (const Sim& sim, double warmupSeconds, double cRate)
{
    const size_t from = (size_t) (warmupSeconds * cRate), to = sim.out.size();
    CHECK (to > from + (size_t) cRate);
    // Long-term frequency = ideal: the bridge consumes exactly what's produced.
    const double ideal = sim.freq / cRate * (1.0 + sim.pPpm * 1e-6) / (1.0 + sim.cPpm * 1e-6);
    const double measured = measureCyclesPerSample (sim.out, from, to);
    const double errPpm = (measured / ideal - 1.0) * 1e6;
    std::printf ("    frequency error %.1f ppm (clocks differ by %.0f ppm)\n", errPpm, sim.pPpm - sim.cPpm);
    CHECK (std::abs (errPpm) < 60.0);
    CHECK_NEAR (rms (sim.out, from, to), 0.5 / std::sqrt (2.0), 0.01);
    // No clicks: a 0.5-amplitude sine moves at most 2*pi*f/rate*0.5 per sample.
    const float bound = (float) (2.0 * kPi * sim.freq / cRate * 0.5 * 1.25);
    CHECK (maxStep (sim.out, from, to) < bound);
}

} // namespace

TEST (monitor_bridge_tracks_clock_drift_without_underruns)
{
    for (const double ppm : { 250.0, -400.0 })
    {
        MonitorBridge b;
        b.setProducerFormat (48000.0, 128);
        b.prepareConsumer (48000.0, 480);   // WASAPI shared: 10 ms
        Sim sim { b, 48000.0, 48000.0, 128, 480 };
        sim.pPpm = ppm / 2.0;
        sim.cPpm = -ppm / 2.0;
        sim.run (3.0);
        const auto warm = b.getStats();
        sim.run (60.0);
        const auto s = b.getStats();
        CHECK (s.running);
        CHECK_EQ (s.underruns, warm.underruns);
        CHECK_EQ (s.underruns, 0u);
        CHECK_EQ (s.overruns, 0u);
        CHECK_EQ (s.resyncs, 0u);
        CHECK (! s.resampling());
        // The controller settles on the clock difference.
        std::printf ("    drift %.0f ppm -> correction %.0f ppm, fill %.2f ms (target %.2f ms)\n", ppm, s.correctionPpm, s.fillMs, s.targetMs);
        CHECK_NEAR (s.correctionPpm, ppm, 40.0);
        // Fill (= bridge latency) stays near the target the whole time.
        for (size_t i = sim.fillSamples.size() / 10; i < sim.fillSamples.size(); ++i)
            CHECK (std::abs (sim.fillSamples[i] - s.targetMs) < 3.0);
        CHECK (s.targetMs < 20.0);
        checkClean (sim, 3.0, 48000.0);
    }
}

TEST (monitor_bridge_converts_other_monitor_rates)
{
    for (const double monitorRate : { 44100.0, 96000.0 })
    {
        MonitorBridge b;
        b.setProducerFormat (48000.0, 64);
        const int block = (int) (monitorRate / 100.0);
        b.prepareConsumer (monitorRate, block);
        Sim sim { b, 48000.0, monitorRate, 64, block };
        sim.pPpm = 120.0;
        sim.run (40.0);
        const auto s = b.getStats();
        CHECK (s.resampling());
        CHECK_EQ (s.underruns, 0u);
        CHECK_EQ (s.resyncs, 0u);
        checkClean (sim, 4.0, monitorRate);
    }
}

TEST (monitor_bridge_recovers_from_stalls_jitter_and_restarts)
{
    MonitorBridge b;
    b.setProducerFormat (48000.0, 256);
    b.prepareConsumer (48000.0, 480);
    Sim sim { b, 48000.0, 48000.0, 256, 480 };
    sim.cPpm = 300.0;
    sim.run (3.0);
    CHECK (b.getStats().running);

    // Monitor device stalls for 2 s: the main callback keeps going, the ring
    // fills up and frames are dropped (never waits).
    sim.consumerRunning = false;
    sim.run (2.0);
    CHECK (b.getStats().overruns > 0);
    sim.consumerRunning = true;
    sim.run (1.0);
    auto s = b.getStats();
    CHECK (s.resyncs >= 1);
    CHECK (std::abs (s.fillMs - s.targetMs) < 3.0);   // back to normal latency, not 1.3 s behind

    // Main device stalls (e.g. being reopened): the monitor runs dry, fades to
    // silence and re-primes with a bigger target.
    sim.producerRunning = false;
    sim.run (0.5);
    s = b.getStats();
    CHECK (s.underruns >= 1);
    const size_t tail = sim.out.size();
    for (size_t i = tail - 4800; i < tail; ++i)
        CHECK (sim.out[i] == 0.0f);
    sim.producerRunning = true;
    sim.run (2.0);
    CHECK (b.getStats().running);

    // Main device reopened at another rate/block: re-primes cleanly.
    b.setProducerFormat (48000.0, 128);
    sim.pBlock = 128;
    sim.run (2.0);
    s = b.getStats();
    CHECK (s.running);

    // Jittery monitor callbacks (half to 1.5x the nominal block): may grow the
    // target once or twice, then no more underruns.
    sim.jitterConsumer = true;
    sim.run (10.0);
    const auto settled = b.getStats().underruns;
    sim.run (30.0);
    s = b.getStats();
    std::printf ("    jitter: target %.2f ms, underruns while settling %u, afterwards %u\n", s.targetMs,
                 settled, s.underruns - settled);
    CHECK_EQ (s.underruns, settled);
    CHECK (s.targetMs <= MonitorBridge::kMaxTargetSeconds * 1000.0);
    for (float v : sim.out)
        CHECK (std::isfinite (v) && std::abs (v) <= 1.0f);
}

TEST (monitor_bridge_never_allocates_and_is_inert_without_a_monitor)
{
    MonitorBridge b;
    b.setProducerFormat (48000.0, 128);
    std::vector<float> in (128, 0.25f), l (1024), r (1024);
    const float* ch[] = { in.data(), in.data() };
    float* out[] = { l.data(), r.data() };

    // No monitor: push is a no-op (nothing written, nothing counted).
    for (int i = 0; i < 1000; ++i)
        b.push (ch, 2, 128);
    CHECK_EQ (b.getStats().overruns, 0u);
    CHECK (! b.getStats().consumerActive);

    b.prepareConsumer (44100.0, 512);
    b.setGainDb (-6.0f);
    vctest::resetAudioThreadAllocationStats();
    {
        vctest::ScopedAudioThread audio;
        for (int i = 0; i < 2000; ++i)
        {
            b.push (ch, 2, 128);
            if (i % 4 == 0)
                b.pull (out, 2, 441 + (i % 3) * 10);   // < 512 source frames per 4 pushes
        }
    }
    const auto stats = vctest::getAudioThreadAllocationStats();
    CHECK_EQ (stats.allocations, (std::size_t) 0);
    CHECK_EQ (stats.deallocations, (std::size_t) 0);
    // DC 0.25 at -6 dB.
    CHECK_NEAR (l[100], 0.25f * std::pow (10.0f, -6.0f / 20.0f), 1e-3f);

    b.stopConsumer();
    CHECK (! b.getStats().running);
    b.pull (out, 2, 256);
    CHECK (l[0] == 0.0f && l[255] == 0.0f);
}

TEST (monitor_bridge_producer_and_consumer_threads_run_concurrently)
{
    // Real threads (TSan checks the memory ordering): ~0.4 s of 2.7 ms / 10 ms callbacks.
    MonitorBridge b;
    b.setProducerFormat (48000.0, 128);
    b.prepareConsumer (48000.0, 480);
    std::atomic<bool> stop { false };
    std::atomic<bool> finite { true };
    std::thread producer ([&]
    {
        std::vector<float> buf (128);
        double phase = 0.0;
        while (! stop.load())
        {
            for (auto& v : buf)
            {
                v = (float) (0.5 * std::sin (phase));
                phase += 2.0 * kPi * 440.0 / 48000.0;
            }
            const float* ch[] = { buf.data() };
            b.push (ch, 1, 128);
            std::this_thread::sleep_for (std::chrono::microseconds (2667));
        }
    });
    std::thread consumer ([&]
    {
        std::vector<float> l (480), r (480);
        float* out[] = { l.data(), r.data() };
        while (! stop.load())
        {
            b.pull (out, 2, 480);
            for (float v : l)
                if (! std::isfinite (v))
                    finite = false;
            std::this_thread::sleep_for (std::chrono::milliseconds (10));
        }
    });
    for (int i = 0; i < 40; ++i)
    {
        (void) b.getStats();
        b.setGainDb ((float) (i % 7) * -3.0f);
        std::this_thread::sleep_for (std::chrono::milliseconds (10));
    }
    stop = true;
    producer.join();
    consumer.join();
    CHECK (finite.load());
}

TEST (monitor_policy_picks_shared_modes_refuses_the_main_output_and_backs_off)
{
    using P = MonitorPolicy;
    CHECK (P::chooseType ({ "Windows Audio (Exclusive Mode)", "Windows Audio", "Windows Audio (Low Latency Mode)" })
           == "Windows Audio (Low Latency Mode)");
    CHECK (P::chooseType ({ "Windows Audio (Exclusive Mode)", "Windows Audio" }) == "Windows Audio");
    CHECK (P::chooseType ({ "ASIO", "Windows Audio (Exclusive Mode)" }).empty());
    CHECK (P::chooseType ({ "ALSA" }) == "ALSA");

    const std::vector<std::string> outs { "Speakers", "Headphones", "CABLE Input" };
    CHECK (P::check ("", "CABLE Input", outs) == P::Eligibility::notChosen);
    CHECK (P::check ("CABLE Input", "CABLE Input", outs) == P::Eligibility::sameAsMain);
    CHECK (P::check ("USB Headset", "CABLE Input", outs) == P::Eligibility::missing);
    CHECK (P::check ("Headphones", "CABLE Input", outs) == P::Eligibility::ok);

    CHECK_NEAR (P::retryDelaySeconds (1), 2.0, 0.0);
    CHECK_NEAR (P::retryDelaySeconds (2), 4.0, 0.0);
    CHECK_NEAR (P::retryDelaySeconds (3), 8.0, 0.0);
    CHECK_NEAR (P::retryDelaySeconds (50), 10.0, 0.0);

    CHECK_NEAR (P::chooseRate (48000.0, { 44100.0, 48000.0 }, 44100.0), 48000.0, 0.0);
    CHECK_NEAR (P::chooseRate (48000.0, { 44100.0 }, 44100.0), 44100.0, 0.0);
    CHECK_NEAR (P::chooseRate (48000.0, { 44100.0, 96000.0 }, 0.0), 96000.0, 0.0);
    CHECK_NEAR (P::chooseRate (96000.0, { 44100.0, 48000.0 }, 0.0), 48000.0, 0.0);

    const auto ok = P::total (3.0, 0.0, 6.0, 10.0, 3.0);
    CHECK_NEAR (ok.totalMs, 22.0, 1e-9);
    CHECK (! ok.warn);
    CHECK (P::total (3.0, 20.0, 6.0, 10.0, 3.0).warn);   // + pitch shift: 42 ms
}
