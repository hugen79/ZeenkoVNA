#pragma once
// Small radix-2 complex FFT used by the time-domain transform. Input sizes must be
// powers of two; callers zero-pad to the next power of two first.
#include "sweep.h"
#include <QVector>

QVector<Complex> fft(const QVector<Complex> &input, bool inverse = false);
int nextPowerOfTwo(int n);
