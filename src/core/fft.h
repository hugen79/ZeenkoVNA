#pragma once
// Small radix-2 complex FFT used by the time-domain transform. Input sizes must be
// powers of two; callers zero-pad to the next power of two first.
#include "sweep.h"
#include <QVector>

QVector<Complex> fft(const QVector<Complex> &input, bool inverse = false);
// Returns 0 when the next power cannot be represented by int.
int nextPowerOfTwo(int n);
