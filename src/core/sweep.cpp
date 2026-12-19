#include "sweep.h"
#include <algorithm>
#include <cmath>

bool planSweepSegments(const QVector<SweepSegment> &input, int maxPointsPerSegment,
                       SweepSegmentPlan *plan, QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    if (!plan)
        return fail(QStringLiteral("No segmented sweep plan."));
    plan->segments.clear();
    plan->totalPoints = 0;
    plan->startHz = plan->stopHz = 0.0;
    if (input.isEmpty())
        return fail(QStringLiteral("A segmented sweep needs at least one segment."));
    if (input.size() > kMaxSweepSegments)
        return fail(QStringLiteral("A segmented sweep supports at most %1 segments.").arg(kMaxSweepSegments));

    QVector<SweepSegment> segments = input;
    for (const SweepSegment &s : segments) {
        if (!std::isfinite(s.startHz) || !std::isfinite(s.stopHz))
            return fail(QStringLiteral("A segmented sweep has a non-finite frequency."));
        if (!(s.startHz < s.stopHz))
            return fail(QStringLiteral("Each segment needs a start frequency below its stop frequency."));
        if (s.points < 2)
            return fail(QStringLiteral("Each segment needs at least 2 points."));
        if (maxPointsPerSegment < 2 || s.points > maxPointsPerSegment)
            return fail(QStringLiteral("The device supports at most %1 points per segment.").arg(maxPointsPerSegment));
    }
    std::sort(segments.begin(), segments.end(), [](const SweepSegment &a, const SweepSegment &b) {
        if (a.startHz != b.startHz)
            return a.startHz < b.startHz;
        return a.stopHz < b.stopHz;
    });
    for (int i = 1; i < segments.size(); ++i) {
        if (segments[i].startHz < segments[i - 1].stopHz)
            return fail(QStringLiteral("Sweep segments overlap. Move their start/stop frequencies apart."));
    }
    int total = 0;
    for (int i = 0; i < segments.size(); ++i) {
        total += segments[i].points;
        if (i > 0 && segments[i].startHz == segments[i - 1].stopHz)
            --total;   // contiguous bands measure their shared boundary once
    }
    if (total > kMaxSweepPoints)
        return fail(QStringLiteral("A segmented sweep cannot exceed %1 points.").arg(kMaxSweepPoints));
    plan->segments = segments;
    plan->totalPoints = total;
    plan->startHz = segments.first().startHz;
    plan->stopHz = segments.last().stopHz;
    return true;
}

bool planAutoSplice(double startHz, double stopHz, int totalPoints, int maxPointsPerSegment,
                    SweepSegmentPlan *plan, QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    if (!plan)
        return fail(QStringLiteral("No automatic sweep plan."));
    plan->segments.clear();
    plan->totalPoints = 0;
    plan->startHz = plan->stopHz = 0.0;
    if (!(startHz < stopHz))
        return fail(QStringLiteral("An automatic spliced sweep needs start < stop."));
    if (totalPoints < 2)
        return fail(QStringLiteral("An automatic spliced sweep needs at least 2 points."));
    if (totalPoints > kMaxSweepPoints)
        return fail(QStringLiteral("A sweep cannot exceed %1 points.").arg(kMaxSweepPoints));
    if (maxPointsPerSegment < 2)
        return fail(QStringLiteral("The device does not support a sweep."));
    const int stride = maxPointsPerSegment - 1;
    const int count = (totalPoints - 1 + stride - 1) / stride;
    const double step = (stopHz - startHz) / double(totalPoints - 1);
    for (int s = 0; s < count; ++s) {
        const int first = s * stride;
        const int last = std::min(totalPoints - 1, first + stride);
        SweepSegment segment;
        // Reuse the previous stop as this start so contiguous passes have bit-identical shared
        // boundaries; otherwise the join would have to tolerate a floating-point fuzz.
        segment.startHz = (s == 0) ? startHz : plan->segments.last().stopHz;
        segment.stopHz = (last == totalPoints - 1) ? stopHz : startHz + step * last;
        segment.points = last - first + 1;
        plan->segments.append(segment);
    }
    plan->totalPoints = totalPoints;
    plan->startHz = startHz;
    plan->stopHz = stopHz;
    return true;
}
