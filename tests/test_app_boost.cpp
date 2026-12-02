// VoiceChanger - apps turned down in Windows and boosted back (D39).

#include "TestHarness.h"

#include "core/AppBoost.h"

#include <vector>

using namespace vc;

TEST (app_boost_restores_a_turned_down_app_and_guards_against_full_volume_streams)
{
    constexpr double rate = 48000.0;
    constexpr int n = 480;
    AppBoost b;
    std::vector<float> l (n), r (n);
    auto fill = [&] (float amplitude)
    {
        for (int i = 0; i < n; ++i)
            l[(size_t) i] = r[(size_t) i] = amplitude * (i % 2 == 0 ? 1.0f : -1.0f);
    };

    // Off: untouched (the test app, Linux, an app not turned down).
    fill (0.5f);
    CHECK_EQ (b.process (l.data(), r.data(), n, rate), 1.0f);
    CHECK_EQ (l[0], 0.5f);

    // A turned-down app (Windows volume 0.001): boosted back to its own level.
    b.setEnabled (true);
    fill (0.5f * AppBoost::kTurnDown);
    CHECK_EQ (b.process (l.data(), r.data(), n, rate), AppBoost::kBoost);
    CHECK_NEAR (l[0], 0.5f, 1e-5);
    CHECK_NEAR (r[1], -0.5f, 1e-5);
    CHECK (! b.sawLoud());

    // A full-volume stream (not turned down yet) is never boosted 60 dB...
    fill (0.5f);
    CHECK_EQ (b.process (l.data(), r.data(), n, rate), 1.0f);
    CHECK_EQ (l[0], 0.5f);
    CHECK (b.sawLoud());     // ...and the caller is told to turn it down again
    CHECK (! b.sawLoud());   // once

    // Held at unity briefly (the turn-down takes effect), then boosted again.
    int unity = 0;
    for (int k = 0; k < 100; ++k)
    {
        fill (0.2f * AppBoost::kTurnDown);
        if (b.process (l.data(), r.data(), n, rate) == 1.0f)
            ++unity;
        else
            break;
    }
    CHECK (unity >= 25 && unity <= 35);   // ~0.3 s of 10 ms packets
    CHECK_NEAR (l[0], 0.2f, 1e-5);

    // The worst a quiet untouched stream can do: just under the threshold, boosted to < +4 dBFS.
    fill (AppBoost::kLoudThreshold * 0.99f);
    b.process (l.data(), r.data(), n, rate);
    CHECK (l[0] < 1.5f);

    // The volume given back on release.
    CHECK_EQ (AppBoost::volumeToRestore (0.6f), 0.6f);
    CHECK_EQ (AppBoost::volumeToRestore (AppBoost::kTurnDown), 1.0f);   // our own leftover after a crash
    CHECK_EQ (AppBoost::volumeToRestore (0.0f), 1.0f);
}
