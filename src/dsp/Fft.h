#pragma once

#include <cmath>
#include <complex>
#include <vector>

namespace vc::dsp {

/**
    Small in-place radix-2 complex FFT (power-of-two sizes).
    prepare() allocates the twiddle and bit-reversal tables (message thread);
    forward() / inverse() are REAL-TIME SAFE (no allocation, no locks).
    inverse() is unscaled: inverse (forward (x)) == size * x.
*/
class Fft
{
public:
    using Complex = std::complex<float>;

    void prepare (int n)
    {
        size = n;
        twiddles.resize ((size_t) n / 2);
        for (int k = 0; k < n / 2; ++k)
        {
            const double a = -2.0 * 3.14159265358979323846 * k / n;
            twiddles[(size_t) k] = Complex ((float) std::cos (a), (float) std::sin (a));
        }
        bitrev.resize ((size_t) n);
        int bits = 0;
        while ((1 << bits) < n)
            ++bits;
        for (int i = 0; i < n; ++i)
        {
            int r = 0;
            for (int b = 0; b < bits; ++b)
                r |= ((i >> b) & 1) << (bits - 1 - b);
            bitrev[(size_t) i] = r;
        }
    }

    int getSize() const noexcept { return size; }

    void forward (Complex* x) const noexcept { transform (x, false); }
    void inverse (Complex* x) const noexcept { transform (x, true); }

private:
    void transform (Complex* x, bool inv) const noexcept
    {
        for (int i = 0; i < size; ++i)
            if (const int j = bitrev[(size_t) i]; j > i)
                std::swap (x[i], x[j]);
        for (int len = 2; len <= size; len <<= 1)
        {
            const int half = len / 2, step = size / len;
            for (int start = 0; start < size; start += len)
                for (int k = 0; k < half; ++k)
                {
                    const auto w = twiddles[(size_t) (k * step)];
                    const float wr = w.real(), wi = inv ? -w.imag() : w.imag();
                    const Complex u = x[start + k + half];
                    // Plain multiply (std::complex's operator* calls a slow NaN-safe helper).
                    const Complex a = x[start + k], b (u.real() * wr - u.imag() * wi, u.real() * wi + u.imag() * wr);
                    x[start + k] = a + b;
                    x[start + k + half] = a - b;
                }
        }
    }

    int size = 0;
    std::vector<Complex> twiddles;
    std::vector<int> bitrev;
};

} // namespace vc::dsp
