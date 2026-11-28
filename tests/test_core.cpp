// Phase 1 core tests: Tier A passthrough, latency, meters, settings, tuner,
// device-mode policy, offline self-test and the allocation guard.

#include "AllocationGuard.h"
#include "TestHarness.h"

#include "core/BufferSizeTuner.h"
#include "core/DeviceModePolicy.h"
#include "core/LatencyBreakdown.h"
#include "core/LevelMeter.h"
#include "core/PassthroughProcessor.h"
#include "core/SelfTest.h"
#include "core/SettingsStore.h"
#include "core/TestSignals.h"

#include <cstring>
#include <vector>

using namespace vc;

namespace {

bool bitEqual (const float* a, const float* b, int n)
{
    return std::memcmp (a, b, sizeof (float) * (size_t) n) == 0;
}

} // namespace

TEST (passthrough_is_bit_exact_with_zero_delay)
{
    const double sr = 48000.0;
    const int total = 48000;
    auto signal = testsignals::makeProgramSignal (total, sr, 777, 5000);

    for (int bs : { 32, 64, 100, 128, 256, 480, 512, 1024 })
    {
        PassthroughProcessor p;
        p.prepare (sr, bs);

        std::vector<float> out ((size_t) total, -1.0f);

        for (int pos = 0; pos < total; pos += bs)
        {
            const int n = std::min (bs, total - pos);
            const float* in[] = { signal.data() + pos };
            float* o[] = { out.data() + pos };
            p.process (in, 1, o, 1, n);
        }

        CHECK (bitEqual (signal.data(), out.data(), total));
        CHECK_EQ (testsignals::argMaxAbs (out), testsignals::argMaxAbs (signal));
        CHECK_EQ (testsignals::bestLagByCrossCorrelation (signal, out, 128), 0);
    }

    CHECK_EQ (PassthroughProcessor::getLatencySamples(), 0);
}

TEST (passthrough_channel_mapping)
{
    PassthroughProcessor p;
    p.prepare (48000.0, 64);

    std::vector<float> a (64), b (64), o1 (64, 9.f), o2 (64, 9.f), o3 (64, 9.f);
    for (int i = 0; i < 64; ++i) { a[(size_t) i] = (float) i * 0.01f; b[(size_t) i] = -(float) i * 0.01f; }

    // mono -> stereo duplicates
    {
        const float* in[] = { a.data() };
        float* out[] = { o1.data(), o2.data() };
        p.process (in, 1, out, 2, 64);
        CHECK (bitEqual (o1.data(), a.data(), 64));
        CHECK (bitEqual (o2.data(), a.data(), 64));
    }
    // stereo -> 3 channels: third cleared
    {
        const float* in[] = { a.data(), b.data() };
        float* out[] = { o1.data(), o2.data(), o3.data() };
        p.process (in, 2, out, 3, 64);
        CHECK (bitEqual (o1.data(), a.data(), 64));
        CHECK (bitEqual (o2.data(), b.data(), 64));
        for (float v : o3) CHECK (v == 0.0f);
    }
    // null input channel -> silence; no input at all -> silence
    {
        const float* in[] = { nullptr, b.data() };
        float* out[] = { o1.data(), o2.data() };
        p.process (in, 2, out, 2, 64);
        for (float v : o1) CHECK (v == 0.0f);
        CHECK (bitEqual (o2.data(), b.data(), 64));

        p.process (nullptr, 0, out, 2, 64);
        for (float v : o2) CHECK (v == 0.0f);
    }
    // in-place (input buffer == output buffer) is left untouched
    {
        std::vector<float> buf = a;
        const float* in[] = { buf.data() };
        float* out[] = { buf.data() };
        p.process (in, 1, out, 1, 64);
        CHECK (bitEqual (buf.data(), a.data(), 64));
    }
}

TEST (passthrough_mute_ramps_without_clicks)
{
    PassthroughProcessor p;
    p.prepare (48000.0, 32);
    CHECK_EQ (p.getRampLengthSamples(), 240);

    std::vector<float> in (32, 1.0f), out (32);
    const float* ip[] = { in.data() };
    float* op[] = { out.data() };

    p.setMuted (true);
    float prev = 1.0f, maxStep = 0.0f;
    for (int b = 0; b < 10; ++b)
    {
        p.process (ip, 1, op, 1, 32);
        for (float y : out) { maxStep = std::max (maxStep, std::abs (y - prev)); prev = y; }
    }
    CHECK (out.back() == 0.0f);
    CHECK (maxStep <= 1.0f / 240.0f + 1e-6f);

    p.setMuted (false);
    for (int b = 0; b < 10; ++b)
        p.process (ip, 1, op, 1, 32);
    CHECK (bitEqual (out.data(), in.data(), 32));
}

TEST (latency_breakdown_math)
{
    LatencyBreakdown l;
    l.sampleRate = 48000.0;
    l.inputSamples = 480;
    l.outputSamples = 240;
    CHECK_EQ (l.totalSamples(), 720);
    CHECK_NEAR (l.totalMs(), 15.0, 1e-9);
    CHECK_NEAR (l.appMs(), 0.0, 1e-12);
    CHECK (l.isZeroAppLatency());
    l.appSamples = 48;
    CHECK (! l.isZeroAppLatency());
    CHECK_NEAR (l.appMs(), 1.0, 1e-9);
}

TEST (level_meter_holds_peak_until_read)
{
    LevelMeter m;
    std::vector<float> a (16, 0.1f);
    a[5] = -0.75f;
    const float* ch[] = { a.data() };
    m.pushBlock (ch, 1, 16);
    m.pushPeak (0.2f);
    CHECK_NEAR (m.readAndReset(), 0.75f, 1e-7);
    CHECK_NEAR (m.readAndReset(), 0.0f, 0.0);
    CHECK_NEAR (LevelMeter::toDecibels (1.0f), 0.0, 1e-6);
    CHECK_NEAR (LevelMeter::toDecibels (0.0f), -100.0, 1e-6);
}

TEST (settings_json_round_trip)
{
    juce::TemporaryFile tmp (".json");
    SettingsStore store (tmp.getFile());

    // Missing file -> defaults
    CHECK (store.loadDeviceSettings() == DeviceSettings {});

    DeviceSettings s;
    s.deviceType = DeviceModePolicy::lowLatency;
    s.inputDevice = juce::String::fromUTF8 ("Microphone (Röde NT-USB)");
    s.outputDevice = "CABLE Input (VB-Audio Virtual Cable)";
    s.sampleRate = 48000.0;
    s.bufferSize = 128;
    s.autoBufferSize = false;
    s.muted = true;

    CHECK (store.saveDeviceSettings (s));
    CHECK (store.loadDeviceSettings() == s);

    // Corrupt file -> defaults, no crash
    CHECK (tmp.getFile().replaceWithText ("{ not json"));
    CHECK (store.loadDeviceSettings() == DeviceSettings {});

    // Out-of-range values are sanitised
    CHECK (tmp.getFile().replaceWithText (R"({"device":{"sampleRate":-5,"bufferSize":999999}})"));
    const auto d = store.loadDeviceSettings();
    CHECK_NEAR (d.sampleRate, 48000.0, 0.0);
    CHECK_EQ (d.bufferSize, 0);
}

TEST (buffer_size_tuner_steps_up_on_xruns_then_settles)
{
    const std::vector<int> sizes { 16, 32, 64, 128, 256 };
    CHECK_EQ (BufferSizeTuner::smallestUsable (sizes), 32);
    CHECK_EQ (BufferSizeTuner::smallestUsable ({ 8, 16 }), 0);

    BufferSizeTuner t (2.0);
    t.start (sizes, 32, 0.0, 5);
    CHECK (t.update (0.5, 5) == BufferSizeTuner::Action::None);
    CHECK (t.update (1.0, 7) == BufferSizeTuner::Action::StepUp);
    CHECK_EQ (t.getRecommendedSize(), 64);

    t.start (sizes, 64, 10.0, 7);
    CHECK (t.update (11.0, 7) == BufferSizeTuner::Action::None);
    CHECK (t.update (12.1, 7) == BufferSizeTuner::Action::Settled);
    CHECK (t.isSettled());

    t.start (sizes, 256, 0.0, 0);
    CHECK (t.update (0.1, 1) == BufferSizeTuner::Action::GaveUp);

    t.start (sizes, 64, 0.0, -1);
    CHECK (t.update (0.1, -1) == BufferSizeTuner::Action::Settled);
}

TEST (device_mode_policy_prefers_lowest_latency)
{
    const auto c = DeviceModePolicy::candidates ({ "Windows Audio", "DirectSound",
                                                   "Windows Audio (Low Latency Mode)",
                                                   "Windows Audio (Exclusive Mode)" });
    CHECK_EQ (c.size(), (size_t) 4);
    CHECK (c[0] == DeviceModePolicy::exclusive);
    CHECK (c[1] == DeviceModePolicy::lowLatency);
    CHECK (c[2] == DeviceModePolicy::shared);
    CHECK (c[3] == "DirectSound");

    const auto alsaOnly = DeviceModePolicy::candidates ({ "ALSA" });
    CHECK_EQ (alsaOnly.size(), (size_t) 1);

    CHECK (DeviceModePolicy::looksLikeVirtualCable ("CABLE Input (VB-Audio Virtual Cable)"));
    CHECK (! DeviceModePolicy::looksLikeVirtualCable ("Speakers (Realtek(R) Audio)"));
}

TEST (offline_selftest_passes)
{
    const auto r = runOfflineSelfTest();
    std::printf ("%s", r.report.c_str());
    CHECK (r.passed);
    CHECK (r.checksRun > 40);
    CHECK_EQ (r.checksFailed, 0);
}

TEST (allocation_guard_detects_allocations)
{
    // Direct ::operator new calls cannot be elided (unlike new-expressions,
    // which optimisers may remove), so this works in Release/TSan builds too.
    static void* volatile sink = nullptr;
    vctest::resetAudioThreadAllocationStats();
    {
        vctest::ScopedAudioThread audio;
        sink = ::operator new (64);
        ::operator delete (sink);
    }
    const auto stats = vctest::getAudioThreadAllocationStats();
    CHECK_EQ (stats.allocations, (std::size_t) 1);
    CHECK_EQ (stats.deallocations, (std::size_t) 1);
}

TEST (realtime_path_does_not_allocate)
{
    PassthroughProcessor p;
    LevelMeter inMeter, outMeter;
    p.prepare (48000.0, 512);

    std::vector<float> l (512, 0.25f), r (512, -0.25f), ol (512), orr (512);
    const float* in[] = { l.data(), r.data() };
    float* out[] = { ol.data(), orr.data() };

    vctest::resetAudioThreadAllocationStats();
    {
        vctest::ScopedAudioThread audio;
        for (int block = 0; block < 200; ++block)
        {
            if (block == 50)  p.setMuted (true);
            if (block == 120) p.setMuted (false);
            inMeter.pushBlock (in, 2, 512);
            p.process (in, 2, out, 2, 512);
            outMeter.pushBlock (out, 2, 512);
        }
    }
    const auto stats = vctest::getAudioThreadAllocationStats();
    CHECK_EQ (stats.allocations, (std::size_t) 0);
    CHECK_EQ (stats.deallocations, (std::size_t) 0);
}
