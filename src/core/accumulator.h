#pragma once
// Display-side sweep accumulation: running average, exponential average, min hold and max
// hold. A new frequency grid resets the accumulator, just like a changed trace layout.
#include "sweep.h"
#include <QVector>

class SweepAccumulator {
public:
    enum class Mode { Off = 0, Average = 1, Exponential = 2, MinHold = 3, MaxHold = 4 };

    Mode mode() const { return m_mode; }
    int depth() const { return m_depth; }
    int samples() const { return m_samples; }
    bool isEmpty() const { return m_state.isEmpty(); }

    void setMode(Mode mode);
    void setDepth(int depth);
    void reset();

    // Combine a newly measured (already calibrated) sweep with the running state and return
    // the data that should be displayed.
    QVector<SweepPoint> process(const QVector<SweepPoint> &frame);

private:
    static bool sameGrid(const QVector<SweepPoint> &a, const QVector<SweepPoint> &b);
    static Complex held(const Complex &current, const Complex &incoming, bool maxHold);

    Mode m_mode = Mode::Off;
    int m_depth = 8;
    int m_samples = 0;
    QVector<SweepPoint> m_state;
};
