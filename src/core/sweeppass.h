#pragma once
#include "sweep.h"
#include <utility>

// Both binary drivers receive ordered indices, not a sweep ID. A bitmap of all
// indices ever seen cannot prove that the samples came from the same pass.
class MeasuredSweepPass {
public:
    explicit MeasuredSweepPass(int points) : m_points(points) { m_samples.reserve(points); }

    void discard() { m_samples.clear(); }
    int count() const { return int(m_samples.size()); }
    bool complete() const { return count() == m_points; }
    const QVector<SweepPoint> &preview() const { return m_samples; }

    // A gap or wrap invalidates the entire prefix. Only index zero can start
    // a new pass, even if a previous pass was missing just one sample.
    bool append(int index, const SweepPoint &sample)
    {
        if (index != count())
            discard();
        if (index != count() || index >= m_points)
            return false;
        m_samples.append(sample);
        return true;
    }

    QVector<SweepPoint> takeComplete()
    {
        if (!complete())
            return {};
        return std::move(m_samples);
    }

private:
    const int m_points;
    QVector<SweepPoint> m_samples;
};
