#include "accumulator.h"
#include <algorithm>

void SweepAccumulator::setMode(Mode mode)
{
    if (m_mode == mode)
        return;
    m_mode = mode;
    reset();
}

void SweepAccumulator::setDepth(int depth)
{
    depth = std::clamp(depth, 2, 256);
    if (m_depth == depth)
        return;
    m_depth = depth;
    reset();
}

void SweepAccumulator::reset()
{
    m_samples = 0;
    m_state.clear();
}

bool SweepAccumulator::sameGrid(const QVector<SweepPoint> &a, const QVector<SweepPoint> &b)
{
    if (a.size() != b.size())
        return false;
    for (int i = 0; i < a.size(); ++i)
        if (std::abs(a[i].freqHz - b[i].freqHz) > 1e-3)
            return false;
    return true;
}

Complex SweepAccumulator::held(const Complex &current, const Complex &incoming, bool maxHold)
{
    const double a = std::abs(current);
    const double b = std::abs(incoming);
    return (maxHold ? b > a : b < a) ? incoming : current;
}

QVector<SweepPoint> SweepAccumulator::process(const QVector<SweepPoint> &frame)
{
    if (frame.isEmpty())
        return {};
    if (m_mode == Mode::Off) {
        m_state = frame;
        m_samples = 1;
        return frame;
    }
    if (m_state.isEmpty() || !sameGrid(m_state, frame)) {
        m_state = frame;
        m_samples = 1;
        return frame;
    }

    ++m_samples;
    const double w = 1.0 / double(std::max(1, m_depth));
    for (int i = 0; i < m_state.size() && i < frame.size(); ++i) {
        const SweepPoint &in = frame[i];
        SweepPoint &s = m_state[i];
        auto combine = [&](Complex &stored, const Complex &incoming) {
            switch (m_mode) {
            case Mode::Off:
                break;
            case Mode::Average:
                // Average until the configured depth is reached, then become an exponential
                // average. This is the same "Average (N)" behaviour as the reference tool.
                if (m_samples <= m_depth)
                    stored = (stored * double(m_samples - 1) + incoming) / double(m_samples);
                else
                    stored = stored * (1.0 - w) + incoming * w;
                break;
            case Mode::Exponential:
                stored = stored * (1.0 - w) + incoming * w;
                break;
            case Mode::MinHold:
                stored = held(stored, incoming, false);
                break;
            case Mode::MaxHold:
                stored = held(stored, incoming, true);
                break;
            }
        };
        combine(s.s11, in.s11);
        combine(s.s21, in.s21);
        combine(s.s12, in.s12);
        combine(s.s22, in.s22);
        s.freqHz = in.freqHz;
    }
    return m_state;
}
