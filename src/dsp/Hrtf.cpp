#include "Hrtf.h"

#include "Fft.h"
#include "HrtfData.h"
#include "OfflineResampler.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>

namespace vc::dsp {

namespace hd = hrtfdata;

std::shared_ptr<const HrtfSet> HrtfSet::forRate (double sampleRate)
{
    static std::mutex lock;
    static std::map<long long, std::weak_ptr<const HrtfSet>> cache;
    const auto key = (long long) std::llround (sampleRate > 0.0 ? sampleRate : 48000.0);
    std::lock_guard<std::mutex> g (lock);
    if (auto existing = cache[key].lock())
        return existing;
    auto made = std::make_shared<const HrtfSet> ((double) key);
    cache[key] = made;
    return made;
}

HrtfSet::HrtfSet (double sampleRate) : rate (sampleRate)
{
    const double ratio = rate / hd::kRate;
    taps = std::max (16, (int) std::lround (hd::kNumTaps * ratio));
    data.assign ((size_t) hd::kNumDirections * (size_t) taps, 0.0f);
    onset.assign ((size_t) hd::kNumDirections, 0.0f);
    std::vector<float> src ((size_t) hd::kNumTaps + 32, 0.0f);
    for (int d = 0; d < hd::kNumDirections; ++d)
    {
        for (int i = 0; i < hd::kNumTaps; ++i)
            src[(size_t) i] = (float) hd::kTaps[(size_t) d * hd::kNumTaps + (size_t) i] * hd::kScale;
        float* dst = data.data() + (size_t) d * (size_t) taps;
        if (std::abs (ratio - 1.0) < 1.0e-9)
        {
            std::copy (src.begin(), src.begin() + std::min (taps, hd::kNumTaps), dst);
        }
        else
        {
            // Resampling a response changes its gain by the rate ratio; undo that.
            const auto r = OfflineResampler::process (src.data(), src.size(), hd::kRate, rate);
            for (int i = 0; i < taps && i < (int) r.size(); ++i)
                dst[i] = r[(size_t) i] / (float) ratio;
        }
        onset[(size_t) d] = (float) (hd::kOnset[d] * ratio);
        maxDelay = std::max (maxDelay, onset[(size_t) d]);
    }
}

void HrtfSet::leftEar (float az, float el, float* out, float& delay) const noexcept
{
    // Elevation rings around `el`, then the two azimuths around `az` in each.
    el = std::clamp (el, hd::kRings[0].elevation, hd::kRings[hd::kNumRings - 1].elevation);
    int r0 = 0;
    while (r0 + 1 < hd::kNumRings && hd::kRings[r0 + 1].elevation <= el)
        ++r0;
    const int r1 = std::min (r0 + 1, hd::kNumRings - 1);
    const float span = hd::kRings[r1].elevation - hd::kRings[r0].elevation;
    const float te = span > 0.0f ? (el - hd::kRings[r0].elevation) / span : 0.0f;

    az = std::fmod (az, 360.0f);
    if (az < 0.0f)
        az += 360.0f;

    int idx[4];
    float w[4];
    for (int k = 0; k < 2; ++k)
    {
        const auto& ring = hd::kRings[k == 0 ? r0 : r1];
        const float ringWeight = k == 0 ? 1.0f - te : te;
        const float pos = az * (float) ring.count / 360.0f;
        const int i0 = std::min ((int) pos, ring.count - 1);
        const float u = ring.count > 1 ? pos - (float) i0 : 0.0f;
        idx[k * 2] = ring.first + i0;
        idx[k * 2 + 1] = ring.first + (i0 + 1) % ring.count;
        w[k * 2] = ringWeight * (1.0f - u);
        w[k * 2 + 1] = ringWeight * u;
    }
    std::fill (out, out + taps, 0.0f);
    delay = 0.0f;
    for (int k = 0; k < 4; ++k)
    {
        if (w[k] <= 0.0f)
            continue;
        const float* h = data.data() + (size_t) idx[k] * (size_t) taps;
        for (int i = 0; i < taps; ++i)
            out[i] += w[k] * h[i];
        delay += w[k] * onset[(size_t) idx[k]];
    }
}

void HrtfSet::lookup (float azimuthDeg, float elevationDeg, Pair& out) const noexcept
{
    // Listener view (+ = right) -> SOFA (counter-clockwise, + = left).
    leftEar (-azimuthDeg, elevationDeg, out.left, out.delayLeft);
    leftEar (azimuthDeg, elevationDeg, out.right, out.delayRight);
}

void HrtfSet::interauralCues (float azimuthDeg, const std::vector<float>& edges, float& itd, std::vector<float>& ild) const
{
    std::vector<float> l ((size_t) taps), r ((size_t) taps);
    Pair p { l.data(), r.data() };
    lookup (azimuthDeg, 0.0f, p);
    itd = (float) ((p.delayLeft - p.delayRight) / rate);
    int n = 1;
    while (n < taps * 2)
        n <<= 1;
    n = std::max (n, 512);
    Fft fft;
    fft.prepare (n);
    std::vector<Fft::Complex> L ((size_t) n), R ((size_t) n);
    for (int i = 0; i < taps; ++i)
    {
        L[(size_t) i] = l[(size_t) i];
        R[(size_t) i] = r[(size_t) i];
    }
    fft.forward (L.data());
    fft.forward (R.data());
    ild.assign (edges.size() > 0 ? edges.size() - 1 : 0, 0.0f);
    for (size_t b = 0; b + 1 < edges.size(); ++b)
    {
        double el = 1.0e-12, er = 1.0e-12;
        for (int k = 1; k < n / 2; ++k)
        {
            const double f = (double) k * rate / n;
            if (f < edges[b] || f >= edges[b + 1])
                continue;
            el += std::norm (L[(size_t) k]);
            er += std::norm (R[(size_t) k]);
        }
        ild[b] = (float) (10.0 * std::log10 (er / el));
    }
}

} // namespace vc::dsp
