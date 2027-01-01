#include "fft.h"
#include <algorithm>
#include <cmath>
#include <limits>

int nextPowerOfTwo(int n)
{
    int size = 1;
    while (size < n) {
        if (size > std::numeric_limits<int>::max() / 2)
            return 0;
        size <<= 1;
    }
    return size;
}

QVector<Complex> fft(const QVector<Complex> &input, bool inverse)
{
    const int n = input.size();
    if (n <= 0)
        return {};
    if ((n & (n - 1)) != 0)
        return {};   // callers must pad; an empty result makes a missing pad obvious
    QVector<Complex> out = input;
    // Bit-reversal permutation.
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap(out[i], out[j]);
    }
    for (int len = 2; len <= n;) {
        const double angle = 2.0 * 3.14159265358979323846 / double(len) * (inverse ? 1.0 : -1.0);
        const Complex wlen(std::cos(angle), std::sin(angle));
        for (int i = 0; i < n; i += len) {
            Complex w(1.0, 0.0);
            for (int j = 0; j < len / 2; ++j) {
                const Complex u = out[i + j];
                const Complex v = out[i + j + len / 2] * w;
                out[i + j] = u + v;
                out[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
        if (len == n)
            break;
        len <<= 1;
    }
    if (inverse) {
        const double scale = 1.0 / double(n);
        for (Complex &v : out)
            v *= scale;
    }
    return out;
}
