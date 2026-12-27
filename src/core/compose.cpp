#include "core/compose.h"
#include "core/numeric.h"

#include <QJsonArray>
#include <QRegularExpression>

namespace thermal {

namespace {

constexpr double kStep = 2, kWindow = 12;   // K: the grid, and the window over which the loss per kelvin is taken
constexpr double kR = 8.314e-3;             // kJ/(mol K)
constexpr double kUsualE = 200;             // kJ/mol, only for the middle of the range a reference may move in
constexpr double kAlike = 0.95;
constexpr double kPlain = 0.6;              // a plain peak fits clearly better: its misfit is below this share
using Vec = QVector<double>;

double rateOf(const Run &r) {
    const int s = mainHeating(r);
    return s < 0 ? NAN : r.segments[s].rate;
}

// mass against an even temperature grid, points in time order; a mean over the points of each cell
Vec massOnGrid(const Run &r, double t0, int n) {
    const Segment &S = r.segments[mainHeating(r)];
    Vec sum(n, 0.0), out(n, NAN);
    QVector<int> cnt(n, 0);
    for (int i = S.begin; i < S.end; ++i) {
        const double u = (r.temp[i] - t0) / kStep;
        if (!std::isfinite(u) || u < -0.5 || u >= n - 0.5) continue;
        const int k = int(std::lround(u));
        sum[k] += r.mass[i], ++cnt[k];
    }
    for (int k = 0; k < n; ++k) out[k] = cnt[k] >= 3 ? sum[k] / cnt[k] : valueAt(r.temp, r.mass, t0 + k * kStep, S.begin, S.end);
    return out;
}

// loss per kelvin, in % of refMass; NaN where the run has no data
Vec lossRate(const Run &r, double refMass, double t0, int n) {
    const Vec m = massOnGrid(r, t0, n);
    int a = 0, b = n;
    while (a < n && !std::isfinite(m[a])) ++a;
    while (b > a && !std::isfinite(m[b - 1])) --b;
    Vec out(n, NAN);
    if (b - a < 10) return out;
    const Vec d = savitzkyGolay(m.mid(a, b - a), int(kWindow / kStep) | 1, 2, 1);
    for (int i = a; i < b; ++i) out[i] = -d[i - a] / kStep / refMass * 100;
    return out;
}

// Kissinger: ln(beta/Tp²) = const - E/(R Tp): the peak at t1 °C and rate b1 lies there at rate b2
double kissinger(double t1, double b1, double b2, double E) {
    if (!(b1 > 0) || !(b2 > 0)) return 0;
    const double T1 = t1 + 273.15, c = std::log(b1 / (T1 * T1)) + E / (kR * T1);
    double T = T1;
    for (int i = 0; i < 30; ++i) T = E / kR / (c - std::log(b2 / (T * T)));
    return T - T1;
}

// symmetric positive matrix; false when it cannot be solved
bool invert(QVector<Vec> a, QVector<Vec> *inv) {
    const int n = int(a.size());
    *inv = QVector<Vec>(n, Vec(n, 0.0));
    Vec scale(n);
    for (int i = 0; i < n; ++i) {
        (*inv)[i][i] = 1;
        scale[i] = std::sqrt(a[i][i]);
        if (!(scale[i] > 0)) return false;
    }
    for (int i = 0; i < n; ++i) for (int j = 0; j < n; ++j) a[i][j] /= scale[i] * scale[j];
    for (int c = 0; c < n; ++c) {
        int p = c;
        for (int r = c + 1; r < n; ++r) if (std::abs(a[r][c]) > std::abs(a[p][c])) p = r;
        if (std::abs(a[p][c]) < 1e-9) return false;
        std::swap(a[p], a[c]), std::swap((*inv)[p], (*inv)[c]);
        const double d = a[c][c];
        for (int j = 0; j < n; ++j) a[c][j] /= d, (*inv)[c][j] /= d;
        for (int r = 0; r < n; ++r) {
            const double f = a[r][c];
            if (r == c || f == 0) continue;
            for (int j = 0; j < n; ++j) a[r][j] -= f * a[c][j], (*inv)[r][j] -= f * (*inv)[c][j];
        }
    }
    for (int i = 0; i < n; ++i) for (int j = 0; j < n; ++j) (*inv)[i][j] /= scale[i] * scale[j];
    return true;
}

double dot(const Vec &a, const Vec &b) {
    double s = 0;
    for (int i = 0; i < a.size(); ++i) s += a[i] * b[i];
    return s;
}

struct Fit { Vec x; double rss = INFINITY; };
// least squares, the first `positive` columns not negative
Fit solve(const QVector<Vec> &cols, int positive, const Vec &y) {
    const int p = int(cols.size());
    QVector<Vec> g(p, Vec(p));
    Vec b(p);
    for (int i = 0; i < p; ++i) {
        b[i] = dot(cols[i], y);
        for (int j = 0; j <= i; ++j) g[i][j] = g[j][i] = dot(cols[i], cols[j]);
    }
    QVector<bool> on(p, true);
    Fit f;
    for (int round = 0; round < 4 * p; ++round) {
        QVector<int> id;
        for (int i = 0; i < p; ++i) if (on[i]) id << i;
        QVector<Vec> m(id.size(), Vec(id.size())), inv;
        for (int i = 0; i < id.size(); ++i) for (int j = 0; j < id.size(); ++j) m[i][j] = g[id[i]][id[j]];
        f.x = Vec(p, 0.0);
        if (!invert(m, &inv)) {   // two columns the same: leave the last positive one out
            for (int i = int(id.size()) - 1; i >= 0; --i) if (id[i] < positive) { on[id[i]] = false; break; }
            continue;
        }
        for (int i = 0; i < id.size(); ++i) for (int j = 0; j < id.size(); ++j) f.x[id[i]] += inv[i][j] * b[id[j]];
        int worst = -1;
        for (int i : id) if (i < positive && f.x[i] < 0 && (worst < 0 || f.x[i] * std::sqrt(g[i][i]) < f.x[worst] * std::sqrt(g[worst][worst]))) worst = i;
        if (worst >= 0) { on[worst] = false; continue; }
        int back = -1;   // one left out that would now help
        for (int i = 0; i < positive; ++i) {
            if (on[i] || round > 2 * p) continue;
            double grad = b[i];
            for (int j = 0; j < p; ++j) grad -= g[i][j] * f.x[j];
            if (grad > 1e-9 * std::sqrt(g[i][i] * dot(y, y)) && back < 0) back = i;
        }
        if (back < 0) break;
        on[back] = true;
    }
    f.rss = 0;
    for (int k = 0; k < y.size(); ++k) {
        double r = y[k];
        for (int i = 0; i < p; ++i) r -= cols[i][k] * f.x[i];
        f.rss += r * r;
    }
    return f;
}

QString f1(double v, int p = 1) { return QString::number(v, 'f', p); }

}  // namespace

Composition compose(const Run &run, const QVector<Reference> &refs, const ComposeSettings &st) {
    Composition c;
    c.sample = run.name;
    c.basis = st.basis.basisName();
    auto fail = [&](const QString &why) { c.ok = false, c.error = why; return c; };
    if (refs.isEmpty()) return fail(QStringLiteral("No reference runs."));
    if (refs.size() > 8) return fail(QStringLiteral("More than eight reference runs: leave out those that cannot be in the sample."));
    const TgaResult tga = analyseTga(run, st.basis);
    if (!tga.ok) return fail(tga.error);

    // each reference on a wide grid: % of its mass before its own first loss (dry), its peak and its extent
    const double g0 = 30;
    const int gn = 600;
    const int R = int(refs.size());
    QVector<Vec> refRate(R);
    Vec peakT(R), mdry(R);
    struct Extent { double low, top, high; };   // °C
    QVector<QVector<Extent>> steps(R);          // of each reference; mainStep: the one with the tallest peak
    QVector<int> mainStep(R, 0);
    for (int k = 0; k < R; ++k) {
        const Run &q = refs[k].run;
        if (!q.hasMass() || mainHeating(q) < 0) return fail(QStringLiteral("%1: no mass while the temperature rises.").arg(refs[k].name));
        if (!(refs[k].contentPct > 0 && refs[k].contentPct <= 100)) return fail(QStringLiteral("%1: the content must lie between 0 and 100 %.").arg(refs[k].name));
        const double dry = dryPlateau(q);
        const Segment &S = q.segments[mainHeating(q)];
        mdry[k] = std::isfinite(dry) ? valueAt(q.temp, q.mass, dry, S.begin, S.end) : q.mass[S.begin];
        if (!(mdry[k] > 0)) return fail(QStringLiteral("%1: its mass is zero.").arg(refs[k].name));
        refRate[k] = lossRate(q, mdry[k] * refs[k].contentPct / 100, g0, gn);
        int p = -1;
        for (int i = 0; i < gn; ++i)
            if (g0 + i * kStep >= (std::isfinite(dry) ? dry : 120) && std::isfinite(refRate[k][i]) && (p < 0 || refRate[k][i] > refRate[k][p])) p = i;
        if (p < 0 || refRate[k][p] < 0.02) return fail(QStringLiteral("%1: no mass loss to compare with.").arg(refs[k].name));
        peakT[k] = g0 + p * kStep;
        // every step above a twentieth of the tallest peak that gives at least 2 % of the loss: PVC and EVA have two
        const Vec &u = refRate[k];
        const int first = std::max(1, int(std::ceil(((std::isfinite(dry) ? dry : 120) - g0) / kStep)));
        const auto high = [&](int i) { return std::isfinite(u[i]) && u[i] > 0.05 * u[p]; };
        double all = 0;
        for (int i = first; i < gn; ++i) if (high(i)) all += u[i];
        for (int i = first; i < gn; ++i) {
            if (!high(i)) continue;
            int lo = i, top = i, hi = i;
            double sum = 0;
            for (; hi < gn && high(hi); ++hi) sum += u[hi], top = u[hi] > u[top] ? hi : top;
            const bool main = p >= lo && p < hi;
            if (main) mainStep[k] = int(steps[k].size());
            if (main || sum >= 0.02 * all) steps[k] << Extent{g0 + std::max(0, lo - 1) * kStep, g0 + top * kStep, g0 + (hi < gn && std::isfinite(u[hi]) ? hi : hi - 1) * kStep};
            i = hi;
        }
    }
    const double rate = rateOf(run);
    Vec centre(R, 0.0), reach(R, st.maxShiftK);
    for (int k = 0; k < R; ++k) {
        const bool stated = refs[k].activationKJ > 0;
        const double b1 = rateOf(refs[k].run);
        centre[k] = kissinger(peakT[k], b1, rate, stated ? refs[k].activationKJ : kUsualE);
        if (stated) reach[k] = 0;
        if (!(b1 > 0) || !(rate > 0)) c.remarks << QStringLiteral("%1: the heating rate of %2 is not known, so no shift for it.").arg(refs[k].name, b1 > 0 ? QStringLiteral("the sample") : QStringLiteral("the reference"));
        else if (std::abs(std::log(b1 / rate)) > 0.05) c.remarks << QStringLiteral("%1: measured at %2 K/min, the sample at %3; moved by %4 K for it (%5 kJ/mol%6).").arg(refs[k].name, f1(b1), f1(rate), f1(centre[k], 0))
                .arg(stated ? refs[k].activationKJ : kUsualE, 0, 'f', 0).arg(stated ? QString() : QStringLiteral(", assumed"));
    }

    // the range: around all references, inside every run
    const Segment &S = run.segments[mainHeating(run)];
    double lo = INFINITY, hi = 0;
    for (const auto &q : steps) lo = std::min(lo, q.first().low - 60), hi = std::max(hi, q.last().high + 80);
    lo = std::max(180., lo);
    if (std::isfinite(st.from)) lo = st.from;
    if (std::isfinite(st.to)) hi = st.to;
    lo = std::max(lo, run.temp[S.begin] + 15), hi = std::min(hi, run.temp[S.end - 1] - 10);
    const int i0 = int(std::ceil((lo - g0) / kStep)), i1 = std::min(gn - 1, int(std::floor((hi - g0) / kStep)));
    if (i0 < 0 || i1 - i0 < 40) return fail(QStringLiteral("The runs share less than 80 K of heating: nothing to compare."));
    const int n = i1 - i0 + 1;
    c.fromT = g0 + i0 * kStep, c.toT = g0 + i1 * kStep;
    const Vec y = lossRate(run, tga.refMass, g0, gn).mid(i0, n);
    for (double v : y) if (!std::isfinite(v)) return fail(QStringLiteral("The sample has gaps in this range."));
    for (int k = 0; k < R; ++k) {
        const auto ends = [&](const Extent &e) { return e.high + centre[k] - reach[k] > c.toT + 5; };
        if (ends(steps[k][mainStep[k]])) return fail(QStringLiteral("The sample's run ends before %1 has decomposed (%2 °C).").arg(refs[k].name).arg(steps[k][mainStep[k]].high + centre[k], 0, 'f', 0));
        while (ends(steps[k].last())) steps[k].removeLast();   // a later step outside the run: the limit comes from those inside
        // the same at the start: a main step that began before the range leaves only its tail to fit
        const auto starts = [&](const Extent &e) { return e.low + centre[k] + reach[k] < c.fromT - 5; };
        if (starts(steps[k][mainStep[k]])) return fail(QStringLiteral("The range starts after %1 has begun to decompose (%2 °C).").arg(refs[k].name).arg(steps[k][mainStep[k]].low + centre[k], 0, 'f', 0));
        while (starts(steps[k].first())) steps[k].removeFirst(), --mainStep[k];
    }
    for (int i = 0; i < n; ++i) c.T << g0 + (i0 + i) * kStep;

    auto shifted = [&](int k, double d, double broad = 1) {   // outside its own run a reference loses nothing more
        Vec v(n, 0.0);
        const auto add = [&](double top, double from, double to) {
            for (int i = 0; i < n; ++i) {
                const double T = top + (c.T[i] - d - top) / broad, u = (T - g0) / kStep;
                const int j = int(std::floor(u));
                const double a = j >= 0 && j + 1 < gn ? refRate[k][j] : NAN, b = j >= 0 && j + 1 < gn ? refRate[k][j + 1] : NAN;
                if (T >= from && T < to && std::isfinite(a) && std::isfinite(b)) v[i] += (a + (b - a) * (u - j)) / broad;
            }
        };
        if (broad == 1) { add(peakT[k], -INFINITY, INFINITY); return v; }
        for (int j = 0; j < steps[k].size(); ++j)   // each step about its own peak
            add(steps[k][j].top, j ? (steps[k][j - 1].high + steps[k][j].low) / 2 : -INFINITY, j + 1 < steps[k].size() ? (steps[k][j].high + steps[k][j + 1].low) / 2 : INFINITY);
        return v;
    };
    QVector<Vec> shifts(R);
    QVector<QVector<Vec>> col(R);
    QVector<int> at(R);
    for (int k = 0; k < R; ++k) {
        const int m = int(std::floor(reach[k] / 4));
        for (int j = -m; j <= m; ++j) shifts[k] << centre[k] + 4 * j, col[k] << shifted(k, centre[k] + 4 * j);
        at[k] = m;
    }
    Vec one(n, 1.0), slope(n);
    for (int i = 0; i < n; ++i) slope[i] = 2. * i / (n - 1) - 1;
    QVector<Vec> extra;       // losses that no reference gives
    Vec extraT, extraW;
    auto columns = [&] {
        QVector<Vec> v;
        for (int k = 0; k < R; ++k) v << col[k][at[k]];
        v << extra << one << slope;
        return v;
    };
    auto fit = [&] { return solve(columns(), R + int(extra.size()), y); };
    auto search = [&] {
        Fit best = fit();
        for (int sweep = 0; sweep < 4; ++sweep) {
            bool moved = false;
            for (int k = 0; k < R; ++k) {
                const int keep = at[k];
                int b = keep;
                for (int j = 0; j < shifts[k].size(); ++j) {
                    at[k] = j;
                    const Fit f = fit();
                    if (f.rss < best.rss * (1 - 1e-6)) best = f, b = j;
                }
                at[k] = b;
                moved |= b != keep;
            }
            if (!moved) break;
        }
        return best;
    };
    Fit best = search();
    auto residual = [&](const Fit &f) {
        Vec r = y;
        const auto v = columns();
        for (int j = 0; j < v.size(); ++j) for (int i = 0; i < n; ++i) r[i] -= v[j][i] * f.x[j];
        return r;
    };
    // points that count as independent, from how alike neighbouring residuals are
    auto independent = [&](const Vec &r) {
        const double s = dot(r, r);
        double l = 0;
        for (int i = 1; i < n; ++i) l += r[i] * r[i - 1];
        const double q = std::clamp(s > 0 ? l / s : 0.8, 0.6, 0.97);
        return n * (1 - q) / (1 + q);
    };
    // the mass noise sets the least misfit worth explaining
    const Vec white = [&] { Vec d; const Vec m = lossRate(run, tga.refMass, g0, gn).mid(i0, n); for (int i = 2; i < n; ++i) d << m[i] - 2 * m[i - 1] + m[i - 2]; return d; }();
    const double floorRms = robustSigma(white);
    for (int round = 0; round < 3; ++round) {
        const auto keepAt = at;
        Fit top = best;
        Vec topCol;
        double topT = NAN, topW = NAN;
        QVector<int> topAt = at;
        for (double w : {12., 22., 36.})
            for (double t = c.fromT + w; t <= c.toT - w; t += 8) {
                Vec e(n);
                for (int i = 0; i < n; ++i) e[i] = std::exp(-0.5 * std::pow((c.T[i] - t) / w, 2)) / (w * std::sqrt(2 * 3.14159265358979323846));
                extra << e;
                at = keepAt;
                const Fit f = fit();
                if (f.rss < top.rss) top = f, topCol = e, topT = t, topW = w, topAt = at;
                extra.removeLast();
            }
        at = topAt;
        if (topCol.isEmpty()) break;
        extra << topCol;
        const Fit f = search();
        // kept only when it takes a good part of the misfit away and the misfit was more than noise
        const double before = best.rss, dof = std::max(3., independent(residual(f)) - R - 2);
        if (before / n < 4 * floorRms * floorRms || (before - f.rss) / f.rss * dof / 3 < 5) {
            extra.removeLast();
            at = keepAt;
            break;
        }
        best = f;
        extraT << topT, extraW << topW;
    }

    const Vec res = residual(best);
    c.misfit = std::sqrt(best.rss / n);
    c.measured = y, c.fitted = Vec(n), c.background = Vec(n);
    const int E = int(extra.size()), P = R + E + 2;
    for (int i = 0; i < n; ++i) c.fitted[i] = y[i] - res[i], c.background[i] = best.x[P - 2] + best.x[P - 1] * slope[i];
    c.driftPct = best.x[P - 2] * (c.toT - c.fromT);
    for (double v : y) c.lossPct = (std::isfinite(c.lossPct) ? c.lossPct : 0) + v * kStep;

    // uncertainty: the misfit as noise over the independent points, all columns together, and the shifts that fit nearly as well
    const double neff = std::max(P + 4., independent(res)), s2 = std::max(best.rss / n, floorRms * floorRms) * neff / (neff - P);
    auto covariance = [&](QVector<Vec> *inv) {
        const auto v = columns();
        QVector<Vec> m(P, Vec(P));
        for (int i = 0; i < P; ++i) for (int j = 0; j < P; ++j) m[i][j] = dot(v[i], v[j]) + (i == j ? 1e-9 * dot(v[i], v[i]) : 0);
        return invert(m, inv);
    };
    QVector<Vec> inv;
    if (!covariance(&inv)) return fail(QStringLiteral("The references cannot be told apart at all: leave one out."));
    const double k2 = s2 * n / neff;
    // how alike two references are, each free to move
    for (int a = 0; a < R; ++a)
        for (int b = a + 1; b < R; ++b) {
            double most = 0;
            for (const Vec &u : col[a]) for (const Vec &v : col[b]) most = std::max(most, dot(u, v) / std::sqrt(dot(u, u) * dot(v, v)));
            if (most >= kAlike) c.alike << Alike{a, b, most};
        }
    for (Alike &x : c.alike)   // of three alike the loss of two is not known either
        for (const Alike &o : c.alike) if (&o != &x && (o.a == x.a || o.a == x.b || o.b == x.a || o.b == x.b)) x.sum = false;
    const auto lossOf = [&](int k) {   // of 1 g of the material in the range, g
        double sum = 0;
        for (double v : col[k][at[k]]) sum += v * kStep / 100;
        return std::max(sum, 0.01);
    };
    // the unknowns with an uncertainty: the amount of each reference, then the loss of each two that are alike
    const int Q = R + int(c.alike.size());
    Vec la, lb;
    for (const Alike &x : c.alike) la << lossOf(x.a), lb << lossOf(x.b);
    const auto unknown = [&](const Fit &f, int q) { return q < R ? f.x[q] : la[q - R] * f.x[c.alike[q - R].a] + lb[q - R] * f.x[c.alike[q - R].b]; };
    const auto change = [&](const Fit &f, int q) { return unknown(f, q) - unknown(best, q); };
    Vec var(Q);
    for (int q = 0; q < Q; ++q) {
        if (q < R) { var[q] = k2 * inv[q][q]; continue; }
        const Alike &x = c.alike[q - R];
        const double p = la[q - R], u = lb[q - R];
        var[q] = k2 * std::max(0., p * p * inv[x.a][x.a] + u * u * inv[x.b][x.b] + 2 * p * u * inv[x.a][x.b]);
    }
    Vec shiftVar(Q, 0.0);
    for (int m = 0; m < R; ++m) {
        const int keep = at[m];
        double w = 0;
        Vec ss(Q, 0.0);
        for (int j = 0; j < shifts[m].size(); ++j) {
            at[m] = j;
            const Fit f = fit();
            const double p = std::exp(-0.5 * (f.rss - best.rss) / k2);
            w += p;
            for (int q = 0; q < Q; ++q) ss[q] += p * std::pow(change(f, q), 2);
        }
        at[m] = keep;
        if (w > 0) for (int q = 0; q < Q; ++q) shiftVar[q] += ss[q] / w;
    }
    // ... and the same reference over a broader range: in a sample a material often decomposes less sharply than alone
    // (when a broader one fits better, the difference to it counts in full)
    Vec wideVar(Q, 0.0);
    for (int m = 0; m < R; ++m) {
        const Vec keep = col[m][at[m]];
        QVector<Fit> tried;
        double least = best.rss, w = 0;
        for (double broad : {1.25, 1.5, 2., 2.5})
            for (int j = 0; j < shifts[m].size(); ++j) {
                col[m][at[m]] = shifted(m, shifts[m][j], broad);
                tried << fit();
                least = std::min(least, tried.last().rss);
            }
        col[m][at[m]] = keep;
        Vec ss(Q, 0.0);
        for (const Fit &f : tried) {
            const double p = std::exp(-0.5 * (f.rss - least) / k2);
            w += p;
            for (int q = 0; q < Q; ++q) ss[q] += p * std::pow(change(f, q), 2);
        }
        for (int q = 0; q < Q; ++q) wideVar[q] = std::max(wideVar[q], ss[q] / std::max(w, 1.));
    }
    // ... and an unknown loss right under its peak: how much it could take from it, by how well each place fits
    Vec underVar(Q, 0.0);
    for (int m = 0; m < R; ++m) {
        if (!(best.x[m] > 0)) continue;
        const double Tk = peakT[m] + shifts[m][at[m]];
        QVector<Fit> tried;
        double least = best.rss;
        for (double wd : {12., 17., 24., 34.})
            for (double t = Tk - 36; t <= Tk + 36; t += 9) {
                Vec e(n);
                for (int i = 0; i < n; ++i) e[i] = std::exp(-0.5 * std::pow((c.T[i] - t) / wd, 2)) / (wd * std::sqrt(2 * 3.14159265358979323846));
                extra << e;
                const Fit f = fit();
                extra.removeLast();
                tried << f;
                least = std::min(least, f.rss);
            }
        for (int q = 0; q < Q; ++q) {
            if (q < R ? q != m : c.alike[q - R].a != m && c.alike[q - R].b != m) continue;
            double w = 0, ss = 0;
            for (const Fit &f : tried) { const double p = std::exp(-0.5 * (f.rss - least) / k2); w += p, ss += p * std::pow(change(f, q), 2); }
            underVar[q] = std::max(underVar[q], ss / w);
        }
    }
    // would a plain peak in its place fit clearly better than the reference? Then something loses mass there, but not shown to be this
    QVector<bool> plain(R, false);
    for (int k = 0; k < R; ++k) {
        if (!(best.x[k] > 0)) continue;
        const Vec keep = col[k][at[k]];
        const double Tk = peakT[k] + shifts[k][at[k]];
        double least = INFINITY;
        for (double wd : {8., 12., 17., 22., 29.})
            for (double t = Tk - 24; t <= Tk + 24; t += 4) {
                for (int i = 0; i < n; ++i) col[k][at[k]][i] = std::exp(-0.5 * std::pow((c.T[i] - t) / wd, 2)) / (wd * std::sqrt(2 * 3.14159265358979323846));
                least = std::min(least, fit().rss);
            }
        col[k][at[k]] = keep;
        plain[k] = least < kPlain * best.rss;
    }
    // the losses that no reference gives could lie a little elsewhere or be wider: every place that fits nearly as well
    Vec placeVar(Q, 0.0);
    for (int e = 0; e < E; ++e) {
        const Vec keep = extra[e];
        double w = 0;
        Vec ss(Q, 0.0);
        for (double wd : {8., 12., 17., 22., 29., 36.})
            for (double t = std::max(c.fromT, extraT[e] - 60); t <= std::min(c.toT, extraT[e] + 60); t += 6) {
                for (int i = 0; i < n; ++i) extra[e][i] = std::exp(-0.5 * std::pow((c.T[i] - t) / wd, 2)) / (wd * std::sqrt(2 * 3.14159265358979323846));
                const Fit f = fit();
                const double p = std::exp(-0.5 * std::max(0., f.rss - best.rss) / k2);
                w += p;
                for (int q = 0; q < Q; ++q) ss[q] += p * std::pow(change(f, q), 2);
            }
        extra[e] = keep;
        for (int q = 0; q < Q; ++q) placeVar[q] += w > 0 ? ss[q] / w : 0;
    }
    for (int q = 0; q < Q; ++q) shiftVar[q] += placeVar[q] + wideVar[q] + underVar[q];
    // where such a loss lies on a reference's own peak, part of it can have been counted as that reference
    Vec onTop(R, 0.0);
    for (int k = 0; k < R; ++k)
        for (int e = 0; e < E; ++e) {
            const Vec &u = col[k][at[k]];
            onTop[k] += best.x[R + e] * 100 * dot(u, extra[e]) / std::max(1e-12, dot(u, u)) * dot(u, extra[e]) / std::sqrt(dot(extra[e], extra[e]) * dot(u, u)) * 0.8;
        }
    // without a blank the drift is not a straight line: 0.02 mg over the range, a tenth of it like a step (Help)
    double refMg = run.massPercent ? run.sampleMass * tga.refMass / 100 : tga.refMass;
    if (run.blankCorrected != Stated::Yes && !(refMg > 0)) {   // in % without the mass: the drift of a small sample
        refMg = 5;
        c.remarks << QStringLiteral("The sample mass is not known and no blank is stated: the limits allow for the drift of a 5 mg sample.");
    }
    const double driftSd = run.blankCorrected == Stated::Yes ? 0.02 : std::max(0.02, 0.1 * 0.02 / refMg * 100);
    double explained = 0, other = 0;
    for (int j = 0; j < E; ++j) {
        const double a = best.x[R + j];
        if (a <= 0) continue;
        Unexplained u{extraT[j], extraT[j] - 2 * extraW[j], extraT[j] + 2 * extraW[j], a, std::sqrt(k2 * inv[R + j][R + j] + driftSd * driftSd)};
        other += a;
        c.other << u;
    }
    for (int k = 0; k < R; ++k) {
        Amount p;
        p.name = refs[k].name;
        const double gives = lossOf(k);
        p.wt = best.x[k] * 100;
        p.sd = std::sqrt((var[k] + shiftVar[k]) * 1e4 + std::pow(driftSd / gives, 2) + std::pow(0.03 * p.wt, 2) + onTop[k] * onTop[k]);   // 3 %: residue and weighing of the reference
        p.lod = 3 * p.sd;
        p.unlike = plain[k] && p.wt >= p.lod;
        p.found = p.wt >= p.lod && !p.unlike;
        if (p.unlike) c.remarks << QStringLiteral("Something loses %1 % where %2 decomposes, but not in the shape of its reference: not shown to be %2.").arg(f1(p.wt * gives), p.name);
        p.below = p.wt + 1.645 * p.sd;
        p.lossPct = p.wt * gives;
        p.peakC = peakT[k] + shifts[k][at[k]];
        explained += p.lossPct;
        p.residuePct = 100 * (1 - gives);
        p.shiftK = shifts[k][at[k]], p.rateShiftK = centre[k];
        p.shiftAtLimit = shifts[k].size() > 1 && (at[k] == 0 || at[k] == shifts[k].size() - 1);
        if (p.found && p.shiftAtLimit) c.remarks << QStringLiteral("%1 fits best at the end of the range it may move in (%2 K). In the sample it decomposes at another temperature than in its reference run: a formulation of known content is the better reference.").arg(p.name, f1(p.shiftK, 0));
        c.parts << p;
        Vec one100 = col[k][at[k]];
        for (double &v : one100) v /= 100;
        c.shape << one100;
    }
    // of two alike the data give the loss of both, not their masses: the residues can differ
    for (int q = 0; q < c.alike.size(); ++q) {
        Alike &x = c.alike[q];
        const double la = lossOf(x.a), lb = lossOf(x.b);
        x.lossPct = c.parts[x.a].lossPct + c.parts[x.b].lossPct;
        x.lossSd = std::sqrt((var[R + q] + shiftVar[R + q]) * 1e4 + std::pow(0.03 * x.lossPct, 2) + std::pow(std::max(la * onTop[x.a], lb * onTop[x.b]), 2) + driftSd * driftSd);
        x.wtFrom = std::max(0., x.lossPct - 2 * x.lossSd) / std::max(la, lb), x.wtTo = (x.lossPct + 2 * x.lossSd) / std::min(la, lb);
    }
    c.unexplainedPct = explained + other > 0 ? 100 * other / (explained + other) : 0;
    if (c.driftPct > 0.5 * c.lossPct && c.driftPct > 0.3) c.remarks << QStringLiteral("%1 % leaves evenly over the whole range: filler, drift, or a material that decomposes less sharply than its reference. It counts in every limit.").arg(f1(c.driftPct));
    c.spans = !(other > explained && other > 0.3);
    if (!c.spans) c.remarks << QStringLiteral("The references do not explain most of the loss, so only limits. A reference is missing.");
    for (Amount &p : c.parts) if (!c.spans) p.found = false;
    // a loss that either of two could give: the sum is known, neither amount alone (alone neither may pass its detection limit)
    for (const Alike &a : c.alike) {
        Amount &p = c.parts[a.a], &q = c.parts[a.b];
        if (!p.found && !q.found && !(c.spans && a.lossPct >= 3 * a.lossSd && !p.unlike && !q.unlike)) continue;
        p.shared = q.shared = true;
    }
    for (Alike &x : c.alike) x.sum &= c.parts[x.a].shared && c.parts[x.b].shared;   // nothing found: no sum to tell
    for (Amount &p : c.parts) if (p.shared) p.found = false;
    // The most there can be, whatever the shape: all loss in its range (twice as wide as in the reference run) but for what
    // other materials surely lose there. Without a blank, a gain of 0.02 mg over 700 K can have hidden some of it.
    for (int k = 0; k < R; ++k) {
        Amount &p = c.parts[k];
        const Extent &e = steps[k].first(), &l = steps[k].last();   // the outer sides of all its steps, over all the shift it may take
        p.fromT = std::max(c.fromT, shifts[k].first() + e.top - 2 * (e.top - e.low) - 10), p.toT = std::min(c.toT, shifts[k].last() + l.top + 2 * (l.high - l.top) + 10);
        double loss = 0;   // the sample's, and (own) that of 1 g of the material in the same range, at the least favourable shift
        for (int i = 0; i < n; ++i) {
            if (c.T[i] < p.fromT || c.T[i] > p.toT) continue;
            loss += y[i] * kStep;
            for (int m = 0; m < R; ++m)
                if (m != k && c.parts[m].found) loss -= std::max(0., c.parts[m].wt - 1.645 * c.parts[m].sd) / 100 * col[m][at[m]][i] * kStep;
        }
        double own = INFINITY;
        for (const Vec &u : col[k]) {
            double o = 0;
            for (int i = 0; i < n; ++i) if (c.T[i] >= p.fromT && c.T[i] <= p.toT) o += u[i] * kStep / 100;
            own = std::min(own, o);
        }
        const double hidden = run.blankCorrected == Stated::Yes ? 0 : 0.02 / refMg * 100 * (p.toT - p.fromT) / 700;
        p.ceiling = std::max({p.below, 0., (loss + hidden + 1.645 * driftSd) / std::max(own, 0.01) * 1.05});   // 5 %: residue of the reference
    }
    QVector<double> shapeTo;
    for (Alike &a : c.alike) {
        shapeTo << a.wtTo;
        for (Amount *x : {&c.parts[a.a], &c.parts[a.b]})
            if (x->shared && c.parts[a.a].shared && c.parts[a.b].shared) x->ceiling = std::max(x->ceiling, (a.lossPct + 2 * a.lossSd) / (1 - x->residuePct / 100));
        // the table agrees with the sum: its upper end is raised to the limits, never a limit lowered to it (a shoulder
        // beyond the references can hold more than their fitted sum)
        if (a.sum) a.wtTo = std::max({a.wtTo, c.parts[a.a].ceiling, c.parts[a.b].ceiling});
    }
    for (int q = 0; q < c.alike.size(); ++q) {
        const Alike &a = c.alike[q];
        QString sum = !a.sum ? QString() : QStringLiteral(" Together they lose %1 ± %2 %, which is %3–%4 wt%.").arg(f1(a.lossPct), f1(a.lossSd), f1(a.wtFrom), f1(shapeTo[q]));
        if (a.sum && a.wtTo > shapeTo[q] + 0.05) sum.chop(1), sum += QStringLiteral("; with the loss nearby that nothing else explains, up to %1 wt%.").arg(f1(a.wtTo));
        c.remarks << QStringLiteral("%1 and %2 cannot be told apart by mass loss (%3 % alike).").arg(c.parts[a.a].name, c.parts[a.b].name, f1(100 * a.similarity, 0)) + sum + QStringLiteral(" IR or elemental analysis tells which.");
    }
    c.ok = true;
    return c;
}

QString amountText(const Composition &c, int k) {
    const Amount &p = c.parts[k];
    if (p.found) return QStringLiteral("%1 ± %2").arg(f1(p.wt, p.sd < 0.095 ? 2 : 1), f1(p.sd, p.sd < 0.095 ? 2 : 1));
    if (p.shared) return QStringLiteral("0–%1").arg(f1(p.ceiling, p.ceiling < 1 ? 2 : 1));
    return QStringLiteral("below %1").arg(f1(p.ceiling, p.ceiling < 1 ? 2 : 1));
}

QString composeText(const QVector<Composition> &samples) {
    QString o;
    for (const Composition &c : samples) {
        o += QStringLiteral("%1\n").arg(c.sample);
        if (!c.ok) { o += QStringLiteral("  No result: %1\n\n").arg(c.error); continue; }
        o += QStringLiteral("  loses %1 % from %2 to %3 °C; all in % of %4\n").arg(f1(c.lossPct, 2), f1(c.fromT, 0), f1(c.toT, 0), c.basis);
        for (int k = 0; k < c.parts.size(); ++k) {
            const Amount &p = c.parts[k];
            o += QStringLiteral("  %1: %2 wt% (%3; residue of the reference %4 %; moved by %5 K)\n").arg(p.name, amountText(c, k),
                p.found ? QStringLiteral("detection limit %1").arg(f1(p.lod, 2)) : QStringLiteral("all loss from %1 to %2 °C that nothing else explains; %3 in the shape of the reference").arg(f1(p.fromT, 0), f1(p.toT, 0), f1(p.below, 2)),
                f1(p.residuePct, 0), f1(p.shiftK, 0));
        }
        for (const Unexplained &u : c.other) o += QStringLiteral("  Not explained by a reference: %1 ± %2 % at %3 °C\n").arg(f1(u.lossPct, 2), f1(u.sd, 2), f1(u.T, 0));
        o += QStringLiteral("  Not explained: %1 % of the loss in steps; even loss or drift: %2 %\n").arg(f1(c.unexplainedPct, 0), f1(c.driftPct, 2));
        for (const QString &r : c.remarks) o += QStringLiteral("  ") + r + '\n';
        o += '\n';
    }
    return o;
}

QJsonObject toJson(const QVector<Composition> &all) {
    auto num = [](double v) { return std::isfinite(v) ? QJsonValue(v) : QJsonValue(); };
    QJsonArray samples;
    for (const Composition &c : all) {
        QJsonObject o{{"sample", c.sample}, {"ok", c.ok}, {"basis", c.basis}};
        if (!c.ok) { o["error"] = c.error; samples << o; continue; }
        QJsonArray parts, other, alike;
        for (int k = 0; k < c.parts.size(); ++k) {
            const Amount &p = c.parts[k];
            parts << QJsonObject{{"name", p.name}, {"found", p.found}, {"shared_with_another", p.shared}, {"wt_pct", num(p.wt)}, {"sd_wt_pct", num(p.sd)}, {"limit_wt_pct", p.found ? QJsonValue() : num(p.ceiling)}, {"limit_same_shape_wt_pct", num(p.below)}, {"ceiling_wt_pct", num(p.ceiling)}, {"range_C", QJsonArray{num(p.fromT), num(p.toT)}}, {"peak_C", num(p.peakC)}, {"detection_limit_wt_pct", num(p.lod)},
                                 {"shift_K", p.shiftK}, {"rate_shift_K", p.rateShiftK}, {"reference_residue_pct", num(p.residuePct)}, {"loss_pct", num(p.lossPct)}, {"text", amountText(c, k)}};
        }
        for (const Unexplained &u : c.other) other << QJsonObject{{"temperature_C", u.T}, {"from_C", u.fromT}, {"to_C", u.toT}, {"loss_pct", u.lossPct}, {"sd_pct", u.sd}};
        for (const Alike &a : c.alike) alike << QJsonObject{{"a", c.parts[a.a].name}, {"b", c.parts[a.b].name}, {"similarity", a.similarity}, {"sum_loss_pct", a.sum ? num(a.lossPct) : QJsonValue()}, {"sd_loss_pct", a.sum ? num(a.lossSd) : QJsonValue()}, {"sum_wt_pct_range", a.sum ? QJsonValue(QJsonArray{num(a.wtFrom), num(a.wtTo)}) : QJsonValue()}};
        o["from_C"] = c.fromT, o["to_C"] = c.toT, o["loss_pct"] = c.lossPct, o["references_span_the_loss"] = c.spans, o["unexplained_share_pct"] = c.unexplainedPct, o["even_loss_pct"] = c.driftPct;
        o["parts"] = parts, o["unexplained"] = other, o["alike"] = alike, o["remarks"] = QJsonArray::fromStringList(c.remarks);
        samples << o;
    }
    return {{"samples", samples}};
}

NameHint nameHint(const Run &run) {
    NameHint h;
    const int seg = mainHeating(run);
    if (seg < 0) return h;
    const bool needGas = run.segments[seg].atmosphere == Atmosphere::Unknown, needRate = !std::isfinite(run.segments[seg].rate);
    static const QRegularExpression rate(QStringLiteral("(\\d+(?:[.,]\\d+)?)\\s*(?:K|°\\s*C|C)\\s*(?:/|per|p|_)?\\s*min"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression gas(QStringLiteral("(?<![A-Za-z0-9])(N2|nitrogen|argon|Ar|helium|He|air|O2|oxygen)(?![A-Za-z0-9])"), QRegularExpression::CaseInsensitiveOption);
    const QPair<QString, QString> places[] = {{QStringLiteral("name"), QString(run.name).replace('_', ' ')}, {QStringLiteral("header"), QStringList{run.sample, run.method, run.purgeGas}.join(QStringLiteral("; "))}};
    for (const auto &[where, text] : places) {
        bool used = false;
        if (needRate && !std::isfinite(h.rate))
            if (const auto m = rate.match(text); m.hasMatch()) h.rate = m.captured(1).replace(',', '.').toDouble(), used = true;
        if (needGas && h.gas == Atmosphere::Unknown) {
            QStringList words;
            for (auto it = gas.globalMatch(text); it.hasNext();) words << it.next().captured(1);
            // "dried in air, 5 K/min N2": the gas beside the rate is the run's; two gases and no rate: no offer
            const auto m = rate.match(text);
            if (words.size() > 1 && m.hasMatch()) {
                const QString tail = text.mid(m.capturedStart());
                const auto g = gas.match(tail);
                words = g.hasMatch() ? QStringList{g.captured(1)} : QStringList{};
            }
            if (words.size() == 1) {
                const QString w = words[0].toLower();
                h.gas = w == "air" || w == "o2" || w == "oxygen" ? Atmosphere::Air : Atmosphere::Inert, h.gasWord = words[0], used = true;
            }
        }
        if (used && h.source.isEmpty()) h.source = where;
    }
    return h;
}

QString NameHint::text() const {
    QStringList p;
    if (!gasWord.isEmpty()) p << gasWord;
    if (std::isfinite(rate)) p << QStringLiteral("%1 K/min").arg(rate);
    return QStringLiteral("From the %1: %2. Right?").arg(source, p.join(QStringLiteral(", ")));
}

}  // namespace thermal
