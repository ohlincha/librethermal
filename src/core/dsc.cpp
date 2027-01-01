#include "core/dsc.h"
#include "core/numeric.h"
#include "core/tga.h"

#include <utility>

namespace thermal {

QString baselineName(BaselineKind b) {
    return b == BaselineKind::Sigmoidal ? QStringLiteral("sigmoidal") : QStringLiteral("linear");
}

QVector<double> heatFlowPerGram(const Run &run, bool *perGram) {
    QVector<double> y = run.heatFlow;
    bool pg = run.heatFlowPerGram;
    if (!pg && !run.heatFlowArbitrary && run.sampleMass > 0) {
        for (double &v : y) v /= run.sampleMass;   // mW / mg = W/g
        pg = true;
    }
    if (perGram) *perGram = pg;
    return y;
}

namespace {

// the endothermic-positive signal
QVector<double> endoSignal(const Run &run, const DscSettings &s, bool *perGram) {
    QVector<double> y = heatFlowPerGram(run, perGram);
    if (s.exoUp)
        for (double &v : y) v = -v;
    return y;
}

bool range(const Run &run, const Window &w, int *i0, int *i1, QString *error) {
    if (w.segment < 0 || w.segment >= run.segments.size()) {
        *error = QStringLiteral("No such segment.");
        return false;
    }
    const Segment &g = run.segments[w.segment];
    if (g.type == SegmentType::Isothermal) {
        *error = QStringLiteral("An isothermal segment has no temperature window.");
        return false;
    }
    *i0 = -1, *i1 = -1;
    for (int i = g.begin; i < g.end; ++i)
        if (run.temp[i] >= w.from && run.temp[i] <= w.to) {
            if (*i0 < 0) *i0 = i;
            *i1 = i;
        }
    if (*i0 < 0 || *i1 - *i0 < 6) {
        *error = QStringLiteral("Too few points between %1 and %2 °C.").arg(w.from, 0, 'f', 1).arg(w.to, 0, 'f', 1);
        return false;
    }
    return true;
}

double meanAround(const QVector<double> &y, int i, int lo, int hi) {
    double s = 0;
    int n = 0;
    for (int k = std::max(lo, i - 2); k <= std::min(hi, i + 2); ++k) s += y[k], ++n;
    return n ? s / n : NAN;
}

// Slopes along [i0, i1], each from a parabola through the points within `kelvin` / 2 on either side (at least five). It is fitted
// over the time (without a time: over the temperature) that each point has, so uneven sampling does not matter.
struct Slopes {
    QVector<double> y, T;   // d(y)/du and dT/du
    double perT(int k) const { return std::abs(T[k]) > 1e-12 ? y[k] / T[k] : NAN; }   // d(y)/dT
};
Slopes slopes(const Run &run, const QVector<double> &y, int i0, int i1, double kelvin) {
    const QVector<double> &u = run.hasTime() ? run.time : run.temp;
    const double span = std::abs(u[i1] - u[i0]);
    // a third of a mean sampling step more, so that a step that varies a little loses no point
    const double half = kelvin / 2 * span / std::max(1e-9, std::abs(run.temp[i1] - run.temp[i0])) + span / (i1 - i0) / 3;
    Slopes out{QVector<double>(i1 - i0 + 1, NAN), QVector<double>(i1 - i0 + 1, NAN)};
    for (int i = i0; i <= i1; ++i) {
        int a = i, b = i;
        while (a > i0 && std::abs(u[a - 1] - u[i]) <= half) --a;
        while (b < i1 && std::abs(u[b + 1] - u[i]) <= half) ++b;
        while (b - a < 4 && (a > i0 || b < i1)) {
            if (b == i1 || (a > i0 && std::abs(u[a - 1] - u[i]) <= std::abs(u[b + 1] - u[i]))) --a;
            else ++b;
        }
        double S[5] = {0}, Y[3] = {0}, Q[3] = {0};
        for (int k = a; k <= b; ++k) {
            const double x = (u[k] - u[i]) / half, dT = run.temp[k] - run.temp[i];
            double f = 1;
            for (int q = 0; q < 5; ++q) {
                S[q] += f;
                if (q < 3) Y[q] += f * y[k], Q[q] += f * dT;
                f *= x;
            }
        }
        const double det = S[0] * (S[2] * S[4] - S[3] * S[3]) - S[1] * (S[1] * S[4] - S[2] * S[3]) + S[2] * (S[1] * S[3] - S[2] * S[2]);
        if (!(std::abs(det) > 1e-9)) continue;   // the same time or temperature at all these points
        const double c0 = S[2] * S[3] - S[1] * S[4], c1 = S[0] * S[4] - S[2] * S[2], c2 = S[1] * S[2] - S[0] * S[3];
        out.y[i - i0] = (c0 * Y[0] + c1 * Y[1] + c2 * Y[2]) / det / half;
        out.T[i - i0] = (c0 * Q[0] + c1 * Q[1] + c2 * Q[2]) / det / half;
    }
    return out;
}
// d(y)/dT along [i0, i1], smoothed over about `kelvin`
QVector<double> slopeT(const Run &run, const QVector<double> &y, int i0, int i1, double kelvin) {
    const Slopes s = slopes(run, y, i0, i1, kelvin);
    QVector<double> out(i1 - i0 + 1);
    for (int k = 0; k < out.size(); ++k) out[k] = s.perT(k);
    return out;
}

// the last point from i on in direction `step` that is within `kelvin` of point i (at least five points on), inside [lo, hi]
int reach(const QVector<double> &T, int i, int step, double kelvin, int lo, int hi) {
    int k = i;
    while (k + step >= lo && k + step <= hi && (std::abs(k + step - i) <= 5 || std::abs(T[k + step] - T[i]) <= kelvin)) k += step;
    return k;
}

// The straight line through the 5 K of signal beside a window (outside it), and whether it runs like a baseline
struct Beside {
    Line line;
    bool used = false;                      // false also with fewer than four points: nothing to say
    double middle = 0;                      // the mean temperature of its points
    double miss = 0, missNoise = 0;         // at the window's end: line minus signal, and what noise alone gives
    double bend = 0, bendNoise = INFINITY;  // slope of one half minus the other
    double slopeNoise = 0;
};
Beside beside(const QVector<double> &T, const QVector<double> &e, int end, int step, double level, const Segment &g) {
    Beside x;
    const int far = reach(T, end, step, 5, g.begin, g.end - 1), a = std::min(far, end), b = std::max(far, end), n = b - a + 1;
    if (n < 4) return x;
    x.line = fitLine(T, e, a, b + 1);
    x.used = x.line.valid();
    QVector<double> steps;   // between neighbours, the line's own slope left out
    for (int i = a; i <= b; ++i) {
        x.middle += T[i] / n;
        if (i > a) steps << e[i] - e[i - 1] - x.line.b * (T[i] - T[i - 1]);
    }
    const double noise = robustSigma(steps) / std::sqrt(2.0), span = std::max(1e-9, std::abs(T[b] - T[a]));
    x.slopeNoise = std::max(1e-12, noise * std::sqrt(12.0 / n) / span);
    x.miss = std::abs(x.line.at(T[end]) - level), x.missNoise = noise * std::sqrt(4.0 / n + 0.2);
    if (n >= 5) {
        const int mid = (a + b) / 2;
        x.bend = std::abs(fitLine(T, e, a, mid + 1).b - fitLine(T, e, mid, b + 1).b), x.bendNoise = 4 * x.slopeNoise;
    }
    return x;
}

DscPeak peakWith(const Run &run, const Window &w, const DscSettings &s) {
    DscPeak p;
    p.window = w;
    if (!run.hasHeatFlow()) {
        p.error = QStringLiteral("No heat flow column.");
        return p;
    }
    int i0, i1;
    if (!range(run, w, &i0, &i1, &p.error)) return p;
    p.i0 = i0, p.i1 = i1;
    bool perGram = false;
    const QVector<double> e = endoSignal(run, s, &perGram);
    const Segment &g = run.segments[w.segment];
    const QVector<double> &T = run.temp;
    const int m = i1 - i0 + 1;

    // linear: through the signal at both window ends
    const double e0 = meanAround(e, i0, g.begin, g.end - 1), e1 = meanAround(e, i1, g.begin, g.end - 1);
    QVector<double> B(m);
    for (int k = 0; k < m; ++k) B[k] = e0 + (e1 - e0) * (T[i0 + k] - T[i0]) / (T[i1] - T[i0]);
    // time of every point: the file's, or from the scan rate (the area is over time, not over points)
    QVector<double> t;
    if (run.hasTime()) t = run.time;
    else if (std::isfinite(g.rate) && std::abs(g.rate) > 0) {
        t.resize(run.size());
        for (int i = 0; i < run.size(); ++i) t[i] = (T[i1] > T[i0] ? T[i] : -T[i]) / (std::abs(g.rate) / 60);
    }
    if (s.baseline == BaselineKind::Sigmoidal) {
        // the straight lines before and after the window, weighted by the share of the peak area passed (iterated)
        double high = 0;
        QVector<double> above(run.size(), 0.0);
        for (int k = 0; k < m; ++k) above[i0 + k] = e[i0 + k] - B[k], high = std::max(high, std::abs(above[i0 + k]));
        const double wide = std::abs(T[i1] - T[i0]), chord = (e1 - e0) / (T[i1] - T[i0]), areaT = std::abs(trapz(T, above, i0, i1));
        Beside pre = beside(T, e, i0, -1, e0, g), post = beside(T, e, i1, 1, e1, g);
        // A line that misses the signal at the window's end by more than its noise, or bends: a glass transition or another peak
        // is there, and it is no baseline
        for (Beside *x : {&pre, &post})
            if (x->used && (x->miss > 0.02 * high + 3 * x->missNoise || x->bend * wide > 0.2 * high + 4 * x->bendNoise * wide)) x->used = false, p.tangentLeftOut = true;
        for (int side = 0; side < 2; ++side) {
            const Beside &x = side ? post : pre;
            if (x.line.valid() && x.miss > 3 * x.missNoise && areaT > 0) p.endShare[side] = x.miss * wide / 2 / areaT;
        }
        // too few or too noisy points for a slope: the straight line between the two ends
        for (Beside *x : {&pre, &post})
            if (x->used && x->slopeNoise * wide * wide / 8 > 0.05 * areaT) pre.used = post.used = false, p.tangentLeftOut = true;
        if (pre.used && post.used) {
            // The area under the baseline changes by |difference of the slopes| wide² / 8
            const double differ = std::abs(pre.line.b - post.line.b), uncertain = std::hypot(pre.slopeNoise, post.slopeNoise);
            if (differ * wide * wide / 8 > 0.02 * areaT) {
                if (differ < 3 * uncertain) {   // by noise only: one slope for both
                    const double wa = 1 / (pre.slopeNoise * pre.slopeNoise), wb = 1 / (post.slopeNoise * post.slopeNoise), both = (pre.line.b * wa + post.line.b * wb) / (wa + wb);
                    for (Beside *x : {&pre, &post}) x->line = {x->line.at(x->middle) - both * x->middle, both};
                } else if (differ * wide * wide / 8 > 0.05 * areaT) {   // two straight lines that do not fit together: the steeper one is a flank
                    // or, when both leave the line between the window's ends, the baseline is curved, which moves the area by two thirds
                    // of that; the curve does not tell which
                    const double share = differ * wide * wide / 8 / areaT;
                    if (std::min(std::abs(pre.line.b - chord), std::abs(post.line.b - chord)) > 0.25 * differ) p.edgeShare = std::max(p.edgeShare, 2 * share / 3);
                    (std::abs(pre.line.b) > std::abs(post.line.b) ? pre : post).used = false, p.tangentLeftOut = true;
                }
            }
        }
        // in place of a line that is not used: the slope of the other one through the signal at this end; without any, the straight
        // line between the two ends
        const double slope = pre.used ? pre.line.b : post.used ? post.line.b : chord;
        if (!pre.used) pre.line = {e0 - slope * T[i0], slope};
        if (!post.used) post.line = {e1 - slope * T[i1], slope};
        for (int it = 0; it < 8; ++it) {
            QVector<double> cum(m, 0.0);
            for (int k = 1; k < m; ++k) {
                // over time; without a time, over temperature (the same at a constant rate)
                const double dx = t.isEmpty() ? std::abs(T[i0 + k] - T[i0 + k - 1]) : std::abs(t[i0 + k] - t[i0 + k - 1]);
                cum[k] = cum[k - 1] + 0.5 * (std::abs(e[i0 + k] - B[k]) + std::abs(e[i0 + k - 1] - B[k - 1])) * dx;
            }
            const double tot = cum.last();
            if (!(tot > 0)) break;
            for (int k = 0; k < m; ++k) {
                const double a = cum[k] / tot;
                B[k] = (1 - a) * pre.line.at(T[i0 + k]) + a * post.line.at(T[i0 + k]);
            }
        }
    }
    QVector<double> d(run.size(), 0.0);
    int ip = i0;
    double big = 0;
    for (int k = 0; k < m; ++k) {
        d[i0 + k] = e[i0 + k] - B[k];
        if (std::abs(d[i0 + k]) > big) big = std::abs(d[i0 + k]), ip = i0 + k;
    }
    p.endothermic = d[ip] > 0;
    p.ip = ip;
    p.peakT = T[ip];
    p.height = d[ip];
    p.baseline.resize(m);
    for (int k = 0; k < m; ++k) p.baseline[k] = s.exoUp ? -B[k] : B[k];

    // tangents at the steepest points of the leading and trailing edges, onto the baseline (d = 0). The slopes are smoothed over
    // 2 K, or less on a narrow peak: a third of its area divided by its height (about its width at half height)
    const double sgn = p.endothermic ? 1 : -1;
    const double dir = T[i1] > T[i0] ? 1 : -1;   // heating: the leading edge is at lower temperature
    const double width = big > 0 ? std::abs(trapz(run.hasTime() ? run.time : T, d, i0, i1)) / big * (run.hasTime() ? std::abs((T[i1] - T[i0]) / (run.time[i1] - run.time[i0])) : 1) : 0;
    const double smooth = std::clamp(width / 3, 0.2, 2.0);
    const Slopes sl = slopes(run, d, i0, i1, smooth);
    // Where the sample's own temperature stalls or turns back while it melts or crystallises, a slope against temperature means
    // nothing: there the tangent is drawn against time, and the temperature read where it meets the baseline
    const auto onPeak = [&](int i) { return d[i] * sgn >= 0.1 * big; };
    bool stalls = false;
    if (run.hasTime()) {
        const double mean = (T[i1] - T[i0]) / (run.time[i1] - run.time[i0]);
        for (int i = i0; i <= i1; ++i) stalls |= onPeak(i) && sl.T[i - i0] / mean < 0.3;
    }
    QVector<double> v(m, NAN);   // how steeply the signal rises towards the peak (or, negative, falls after it) along the scan
    for (int k = 0; k < m; ++k)
        if (onPeak(i0 + k)) v[k] = sgn * (stalls ? sl.y[k] : dir * sl.perT(k));
    int lead = -1, trail = -1;
    for (int i = i0; i <= i1; ++i) {
        if (i < ip && v[i - i0] > 0 && (lead < 0 || v[i - i0] > v[lead - i0])) lead = i;
        if (i > ip && v[i - i0] < 0 && (trail < 0 || v[i - i0] < v[trail - i0])) trail = i;
    }
    // A second peak or a shoulder on a flank: going up from the outside, the slope passes a maximum and falls below half of it (by
    // more than its noise) before the steepest point. The onset is that of the first peak, the endset that of the last
    QVector<double> bends;
    for (int i = i0 + 1; i < i1; ++i) bends << d[i - 1] - 2 * d[i] + d[i + 1];
    const double perPoint = std::abs(T[i1] - T[i0]) / (m - 1);
    const double noise = robustSigma(bends) / std::sqrt(6.0) * std::sqrt(12.0) / (std::sqrt(std::max(5.0, smooth / perPoint)) * std::max(5 * perPoint, smooth)) *
                         (stalls ? std::abs((T[i1] - T[i0]) / (run.time[i1] - run.time[i0])) : 1);
    const auto outer = [&](int from, int to, int step, double sign) {   // the steepest point of the outer peak, or `to`
        int a = -1;
        // a peak begins on level signal: steepest at the window's end already, it is the tail of something outside the window
        const double edge = sign * sgn * (stalls ? sl.y[from - i0] : dir * sl.perT(from - i0));
        for (int i = from; to >= 0 && i != to; i += step) {
            const double x = sign * v[i - i0];
            if (!std::isfinite(x)) continue;
            if (x > 0.1 * std::abs(v[to - i0]) && (a < 0 || x > sign * v[a - i0])) a = i;
            else if (a >= 0 && x < 0.5 * sign * v[a - i0] && sign * v[a - i0] - x > 8 * noise) {
                if (!(edge > 0.5 * sign * v[a - i0])) return a;
                a = -1;   // go on: a real one may follow
            }
        }
        return to;
    };
    const int first = outer(i0, lead, 1, 1), last = outer(i1, trail, -1, -1);
    p.overlapping = first != lead || last != trail;
    // two peaks of about the same height: the outer flanks are the steepest anyway, and a valley lies between them
    if (first >= 0 && last > first) {
        const double least = std::max(8 * noise, 0.1 * std::min(std::abs(v[first - i0]), std::abs(v[last - i0])));
        bool fell = false;
        for (int i = first; i <= last && !p.overlapping; ++i) {
            fell |= v[i - i0] < -least;
            p.overlapping = fell && v[i - i0] > least;
        }
    }
    lead = first, trail = last;
    const auto meets = [&](int i) {   // the temperature where the tangent at point i meets the baseline; none beyond the segment
        double at = NAN;
        if (i < 0) return at;
        if (!stalls) at = T[i] - d[i] / sl.perT(i - i0);
        else at = valueAt(run.time, T, run.time[i] - d[i] / sl.y[i - i0], g.begin, g.end);
        return at >= std::min(g.tStart, g.tEnd) && at <= std::max(g.tStart, g.tEnd) ? at : NAN;
    };
    p.onset = meets(lead), p.endset = meets(trail);

    // area over time
    if (t.isEmpty()) {
        p.error = QStringLiteral("No time column and no heating rate: no enthalpy.");
    } else if (run.heatFlowArbitrary) {
        p.error = QStringLiteral("Heat flow not calibrated: no enthalpy.");
    } else {
        p.area = trapz(t, d, i0, i1);   // W/g·s = J/g, or mW·s = mJ
        if (perGram) p.enthalpy = p.area;
        else p.error = QStringLiteral("Sample mass not known: area in mJ, no J/g.");
    }
    p.ok = true;
    return p;
}

}  // namespace

DscPeak analysePeak(const Run &run, const Window &w, const DscSettings &s) {
    DscPeak p = peakWith(run, w, s);
    if (!p.ok) return p;
    // the same with the other baseline: where the two differ, the curve does not decide which area is right
    DscSettings with = s;
    with.baseline = s.baseline == BaselineKind::Linear ? BaselineKind::Sigmoidal : BaselineKind::Linear;
    const DscPeak q = peakWith(run, w, with);
    p.otherArea = q.area, p.otherEnthalpy = q.enthalpy;
    if (s.baseline == BaselineKind::Linear) p.edgeShare = q.edgeShare, p.endShare[0] = q.endShare[0], p.endShare[1] = q.endShare[1];
    return p;
}

double heatDoubt(const DscPeak &p) {
    const double other = std::abs(p.otherArea - p.area) / std::max(std::abs(p.area), 1e-12);
    return std::isfinite(other) ? std::max({other, p.edgeShare, p.endShare[0], p.endShare[1]}) : 0;
}

GlassTransition analyseGlass(const Run &run, const Window &w, const DscSettings &s) {
    GlassTransition gt;
    gt.window = w;
    if (!run.hasHeatFlow()) {
        gt.error = QStringLiteral("No heat flow column.");
        return gt;
    }
    int i0, i1;
    if (!range(run, w, &i0, &i1, &gt.error)) return gt;
    bool perGram = false;
    const QVector<double> e = endoSignal(run, s, &perGram);
    const QVector<double> &T = run.temp;
    const Segment &g = run.segments[w.segment];
    const int m = i1 - i0 + 1, edge = std::max(3, m / 5);
    const Line pre = fitLine(T, e, i0, i0 + edge), post = fitLine(T, e, i1 - edge + 1, i1 + 1);
    if (!pre.valid() || !post.valid()) {
        gt.error = QStringLiteral("Too few points beside the step.");
        return gt;
    }
    const double tc = 0.5 * (T[i0] + T[i1]);
    const double dir = post.at(tc) - pre.at(tc) >= 0 ? 1 : -1;
    const QVector<double> sl = slopeT(run, e, i0, i1, 2);
    int inf = -1;
    for (int i = i0 + edge; i <= i1 - edge; ++i) {
        const double v = sl[i - i0] * dir * (T[i1] > T[i0] ? 1 : -1);
        if (std::isfinite(v) && (inf < 0 || v > sl[inf - i0] * dir * (T[i1] > T[i0] ? 1 : -1))) inf = i;
    }
    if (inf < 0) {
        gt.error = QStringLiteral("No step found in the window.");
        return gt;
    }
    const Line tangent{e[inf] - sl[inf - i0] * T[inf], sl[inf - i0]};
    const double a = crossing(pre, tangent), b = crossing(post, tangent);
    gt.onset = a, gt.endset = b;   // in scan order: on cooling the onset is the higher temperature
    // midpoint: the curve halfway between the two extrapolated lines, the crossing nearest the inflection (the
    // lines may also meet elsewhere in the window, where the curve sits on both and the step is zero)
    int best = -1;
    for (int i = i0 + 1; i <= i1; ++i) {
        const double f0 = e[i - 1] - 0.5 * (pre.at(T[i - 1]) + post.at(T[i - 1]));
        const double f1 = e[i] - 0.5 * (pre.at(T[i]) + post.at(T[i]));
        if (((f0 <= 0 && f1 > 0) || (f0 >= 0 && f1 < 0)) && (best < 0 || std::abs(i - inf) < std::abs(best - inf))) {
            best = i;
            gt.midpoint = T[i - 1] + (T[i] - T[i - 1]) * f0 / (f0 - f1);
        }
    }
    // the noise about the line before the step: a step not clearly above it is no glass transition
    QVector<double> res;
    for (int i = i0; i < i0 + edge; ++i) res << e[i] - pre.at(T[i]);
    const double noise = robustSigma(res);
    if (std::isfinite(gt.midpoint) && !(std::abs(post.at(gt.midpoint) - pre.at(gt.midpoint)) > std::max(5 * noise, 1e-12))) {
        gt.error = QStringLiteral("No glass transition in the window (ΔCp about zero).");
        gt.midpoint = NAN;
    }
    if (std::isfinite(gt.midpoint)) {
        gt.step = post.at(gt.midpoint) - pre.at(gt.midpoint);
        if (perGram && std::isfinite(g.rate) && std::abs(g.rate) > 0) gt.deltaCp = gt.step / (std::abs(g.rate) / 60);   // above minus below the transition, on cooling, too
        else if (!perGram) gt.error = QStringLiteral("Sample mass not known: no ΔCp.");
        else gt.error = QStringLiteral("No heating rate: no ΔCp.");
    }
    const double sg = s.exoUp ? -1 : 1;
    gt.preLine = {sg * pre.a, sg * pre.b};
    gt.postLine = {sg * post.a, sg * post.b};
    gt.ok = std::isfinite(gt.midpoint);
    if (!gt.ok && gt.error.isEmpty()) gt.error = QStringLiteral("The curve does not cross halfway between the lines.");
    return gt;
}

QVector<Window> suggestPeaks(const Run &run, int segment) {
    QVector<Window> out;
    if (!run.hasHeatFlow() || segment < 0 || segment >= run.segments.size()) return out;
    const Segment &g = run.segments[segment];
    if (g.type == SegmentType::Isothermal || g.end - g.begin < 20) return out;
    const int n = g.end - g.begin;
    QVector<double> T = run.temp.mid(g.begin, n), y = run.heatFlow.mid(g.begin, n);
    // noise: residuals of a short smooth
    const QVector<double> sm = savitzkyGolay(y, 7, 2, 0);
    QVector<double> res(n);
    for (int i = 0; i < n; ++i) res[i] = y[i] - sm[i];
    const double noise = std::max(robustSigma(res) * 1.6, 1e-12);
    // a smooth baseline: a quadratic in T fitted with outliers (peaks) left out, a few rounds
    QVector<bool> use(n, true);
    QVector<double> base(n), dev(n);
    for (int it = 0; it < 6; ++it) {
        double S[5] = {0}, R[3] = {0};
        const double tc = 0.5 * (T.first() + T.last()), ts = std::max(1e-9, std::abs(T.last() - T.first()) / 2);
        for (int i = 0; i < n; ++i) {
            if (!use[i]) continue;
            const double x = (T[i] - tc) / ts;
            double p = 1;
            for (int k = 0; k < 5; ++k) S[k] += p, p *= x;
            R[0] += y[i], R[1] += y[i] * x, R[2] += y[i] * x * x;
        }
        // solve the 3x3 normal equations
        double M[3][4] = {{S[0], S[1], S[2], R[0]}, {S[1], S[2], S[3], R[1]}, {S[2], S[3], S[4], R[2]}};
        for (int c = 0; c < 3; ++c) {
            int pv = c;
            for (int r = c + 1; r < 3; ++r)
                if (std::abs(M[r][c]) > std::abs(M[pv][c])) pv = r;
            std::swap(M[c], M[pv]);
            if (std::abs(M[c][c]) < 1e-300) return out;
            for (int r = 0; r < 3; ++r)
                if (r != c) {
                    const double f = M[r][c] / M[c][c];
                    for (int q = c; q < 4; ++q) M[r][q] -= f * M[c][q];
                }
        }
        const double c0 = M[0][3] / M[0][0], c1 = M[1][3] / M[1][1], c2 = M[2][3] / M[2][2];
        QVector<double> absdev;
        for (int i = 0; i < n; ++i) {
            const double x = (T[i] - tc) / ts;
            base[i] = c0 + c1 * x + c2 * x * x;
            dev[i] = y[i] - base[i];
            if (use[i]) absdev << dev[i];
        }
        const double sd = std::max(robustSigma(absdev), noise);
        for (int i = 0; i < n; ++i) use[i] = std::abs(dev[i]) < 2.5 * sd && std::abs(T[i] - T.first()) >= 5 && std::abs(T.last() - T[i]) >= 5;
    }
    double big = 0;
    for (double v : dev) big = std::max(big, std::abs(v));
    const double thr = std::max(8 * noise, 0.05 * big), lowLevel = std::max(2 * noise, 0.03 * big);
    QVector<QPair<int, int>> spans;
    for (int i = 0; i < n;) {
        if (std::abs(dev[i]) <= thr) {
            ++i;
            continue;
        }
        const double sg = dev[i] > 0 ? 1 : -1;
        int a = i, b = i;
        while (a > 0 && dev[a - 1] * sg > lowLevel) --a;
        while (b < n - 1 && dev[b + 1] * sg > lowLevel) ++b;
        if (!spans.isEmpty() && a <= spans.last().second) spans.last().second = std::max(b, spans.last().second);
        else spans << qMakePair(a, b);
        i = b + 1;
    }
    // the first and last 5 K of a segment hold the start-up and end transients, not peaks
    int e0 = 0, e1 = n - 1;
    while (e0 < n - 1 && std::abs(T[e0] - T.first()) < 5) ++e0;
    while (e1 > 0 && std::abs(T.last() - T[e1]) < 5) --e1;
    for (int k = 0; k < spans.size(); ++k) {
        const int a = spans[k].first, b = spans[k].second;
        if (a <= e0 || b >= e1) continue;
        const int pad = std::max(3, (b - a) / 5);
        const int lo = std::max(k > 0 ? (spans[k - 1].second + a) / 2 : 0, a - pad);
        const int hi = std::min(k + 1 < spans.size() ? (b + spans[k + 1].first) / 2 : n - 1, b + pad);
        if (hi - lo < 6) continue;
        Window w;
        w.segment = segment;
        w.from = std::min(T[lo], T[hi]), w.to = std::max(T[lo], T[hi]);
        out << w;
    }
    return out;
}

const QVector<PolymerRef> &polymerReferences() {
    // B. Wunderlich's recommended values (ATHAS data bank), per mole of repeat unit: PE 4.11 kJ/mol (14.03 g/mol),
    // PP 8.7 kJ/mol (42.08 g/mol), PET 26.9 kJ/mol (192.2 g/mol); B. Wunderlich, Thermal Analysis of Polymeric Materials,
    // Springer, Berlin 2005, doi:10.1007/b137476. Other published values: PP about 165 to 209 J/g, PET 117 to 166 J/g.
    static const QString src = QStringLiteral("Wunderlich, Thermal Analysis of Polymeric Materials (2005), ATHAS data bank");
    static const QVector<PolymerRef> r{{QStringLiteral("PE"), QStringLiteral("polyethylene"), 293, src},
                                       {QStringLiteral("PP"), QStringLiteral("polypropylene (isotactic)"), 207, src},
                                       {QStringLiteral("PET"), QStringLiteral("poly(ethylene terephthalate)"), 140, src}};
    return r;
}

Crystallinity crystallinity(const Run &run, const QVector<DscPeak> &peaks, const CrystallinitySettings &s) {
    Crystallinity c;
    if (s.polymer.isEmpty()) return c;
    c.fraction = s.fraction;
    c.polymer = s.polymer == QLatin1String("other") ? QStringLiteral("the polymer") : s.polymer;
    for (const PolymerRef &p : polymerReferences())
        if (p.key == s.polymer) c.polymer = p.name, c.dH100 = p.dH100, c.source = p.source;
    if (std::isfinite(s.dH100) && s.dH100 > 0 && s.dH100 != c.dH100) c.dH100 = s.dH100, c.source = QStringLiteral("entered by the user");
    if (!(c.dH100 > 0)) return c.error = QStringLiteral("Enter the melting enthalpy of the fully crystalline polymer."), c;
    if (!(s.fraction > 0 && s.fraction <= 1)) return c.error = QStringLiteral("The polymer's mass fraction must be above 0 and at most 1."), c;
    for (int g = 0; g < run.segments.size() && c.melt < 0; ++g) {
        if (run.segments[g].type != SegmentType::Heating) continue;
        for (int k = 0; k < peaks.size(); ++k)
            if (peaks[k].ok && peaks[k].window.segment == g && peaks[k].endothermic && std::isfinite(peaks[k].enthalpy) &&
                (c.melt < 0 || peaks[k].enthalpy > peaks[c.melt].enthalpy))
                c.melt = k;
    }
    if (c.melt < 0) return c.error = QStringLiteral("No melting peak on heating: no crystallinity."), c;
    const DscPeak &m = peaks[c.melt];
    c.dHm = m.enthalpy;
    for (int k = 0; k < peaks.size(); ++k)
        if (peaks[k].ok && peaks[k].window.segment == m.window.segment && !peaks[k].endothermic && std::isfinite(peaks[k].enthalpy) &&
            peaks[k].peakT < m.peakT)
            c.cold << k, c.dHcc += std::abs(peaks[k].enthalpy);
    c.percent = 100 * (c.dHm - c.dHcc) / (c.dH100 * c.fraction);
    c.ok = true;
    return c;
}

QString crystallinityText(const Crystallinity &c) {
    if (!c.ok) return c.error;
    const auto f = [](double v, int p) { return QString::number(v, 'f', p); };
    QStringList peaks{QStringLiteral("peak %1 melting").arg(c.melt + 1)};
    for (int k : c.cold) peaks << QStringLiteral("peak %1 cold crystallization").arg(k + 1);
    return QStringLiteral("Crystallinity %1 % of %2: (ΔHm %3 − ΔHcc %4 J/g) / (ΔH100 %5 J/g × polymer fraction %6); %7. ΔH100 from %8; published values differ by 10 % or more.")
        .arg(f(c.percent, 1), c.polymer, f(c.dHm, 1), f(c.dHcc, 1), QString::number(c.dH100, 'g', 4), QString::number(c.fraction, 'g', 3), peaks.join(QStringLiteral(", ")), c.source);
}

}  // namespace thermal
