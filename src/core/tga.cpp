#include "core/tga.h"
#include "core/numeric.h"

#include <QHash>
#include <algorithm>

namespace thermal {

namespace {

// weights of a Savitzky–Golay filter over points u = -left..right, evaluated at u = 0
QVector<double> sgWeights(int left, int right, int order, int deriv) {
    const int k = std::min(order, left + right);
    QVector<double> w(left + right + 1, 0.0);
    if (deriv > k) return w;
    const int m = k + 1;
    // normal equations M x = e_deriv, M[p][q] = sum u^(p+q)
    QVector<QVector<double>> a(m, QVector<double>(m + 1, 0.0));
    for (int p = 0; p < m; ++p) {
        for (int q = 0; q < m; ++q) {
            double s = 0;
            for (int u = -left; u <= right; ++u) s += std::pow(double(u), p + q);
            a[p][q] = s;
        }
        a[p][m] = p == deriv ? 1 : 0;
    }
    for (int c = 0; c < m; ++c) {   // Gauss-Jordan with partial pivoting
        int piv = c;
        for (int r = c + 1; r < m; ++r)
            if (std::abs(a[r][c]) > std::abs(a[piv][c])) piv = r;
        std::swap(a[c], a[piv]);
        if (std::abs(a[c][c]) < 1e-300) return w;
        for (int r = 0; r < m; ++r) {
            if (r == c) continue;
            const double f = a[r][c] / a[c][c];
            for (int q = c; q <= m; ++q) a[r][q] -= f * a[c][q];
        }
    }
    double fact = 1;
    for (int i = 2; i <= deriv; ++i) fact *= i;
    for (int u = -left; u <= right; ++u) {
        double s = 0;
        for (int p = 0; p < m; ++p) s += a[p][m] / a[p][p] * std::pow(double(u), p);
        w[u + left] = fact * s;
    }
    return w;
}

QVector<double> slice(const QVector<double> &v, int a, int b) { return v.mid(a, b - a); }

}  // namespace

QVector<double> savitzkyGolay(const QVector<double> &y, int window, int order, int deriv) {
    const int n = int(y.size());
    QVector<double> out(n, NAN);
    if (n == 0) return out;
    window = std::min(window, n - (n % 2 == 0 ? 1 : 0));
    if (window < 3) window = std::min(3, n);
    const int h = window / 2;
    const QVector<double> mid = sgWeights(h, h, order, deriv);
    for (int i = 0; i < n; ++i) {
        int left = h, right = h;
        if (i - left < 0) left = i, right = std::min(window - 1 - left, n - 1 - i);
        if (i + right > n - 1) right = n - 1 - i, left = std::min(window - 1 - right, i);
        const QVector<double> w = (left == h && right == h) ? mid : sgWeights(left, right, order, deriv);
        double s = 0;
        for (int u = -left; u <= right; ++u) s += w[u + left] * y[i + u];
        out[i] = s;
    }
    return out;
}

QString TgaResult::smoothing() const {
    return QStringLiteral("Savitzky–Golay, order 2, %1 points (%2 K)").arg(window).arg(windowK, 0, 'f', 1);
}

QString TgaSettings::basisName() const {
    if (refAtEnd) return QStringLiteral("the final mass");
    if (!refAtTemperature) return QStringLiteral("the initial mass");
    return std::isfinite(refTemp) ? QStringLiteral("the mass at %1 °C").arg(refTemp, 0, 'f', 0) : QStringLiteral("the dry mass (plateau)");
}

bool setBasis(const QString &w, TgaSettings *s) {
    bool number = false;
    const double T = w.toDouble(&number);
    if (!number && w != "initial" && w != "dry" && w != "final") return false;
    s->refAtEnd = w == "final", s->refAtTemperature = number || w == "dry", s->refTemp = number ? T : w == "dry" ? NAN : 120;
    return true;
}

double dryPlateau(const Run &run) {
    const int seg = run.hasMass() ? mainHeating(run) : -1;
    if (seg < 0) return NAN;
    const Segment &S = run.segments[seg];
    double best = INFINITY, at = NAN;
    for (double T = 100; T <= 250; T += 2) {
        const double a = valueAt(run.temp, run.mass, T - 10, S.begin, S.end), b = valueAt(run.temp, run.mass, T + 10, S.begin, S.end);
        if (std::isfinite(a) && std::isfinite(b) && std::abs(a - b) < best) best = std::abs(a - b), at = T;
    }
    return at;
}

TgaResult analyseTga(const Run &run, const TgaSettings &st) {
    TgaResult r;
    if (!run.hasMass()) {
        r.error = QStringLiteral("No mass column: no TGA analysis.");
        return r;
    }
    const int seg = mainHeating(run);
    if (seg < 0) {
        r.error = QStringLiteral("No heating segment: steps are looked for while the temperature rises.");
        return r;
    }
    r.segment = seg;
    const Segment &S = run.segments[seg];
    const int n = run.size();

    // reference mass
    const double refTemp = st.refAtTemperature && !std::isfinite(st.refTemp) ? dryPlateau(run) : st.refTemp;
    if (st.refAtEnd) {   // the mean of the last 5 K, not one noisy point
        double sum = 0;
        int cnt = 0;
        for (int i = S.end - 1; i >= S.begin && (cnt < 3 || run.temp[i] > run.temp[S.end - 1] - 5); --i) sum += run.mass[i], ++cnt;
        r.refMass = sum / std::max(1, cnt), r.refT = run.temp[S.end - 1];
    } else if (st.refAtTemperature) {
        QVector<Segment> order = run.segments;   // the main heating first: a drying step before it starts with the wet mass
        order.prepend(S);
        for (const Segment &g : order) {
            if (g.type != SegmentType::Heating) continue;
            const double m = valueAt(run.temp, run.mass, refTemp, g.begin, g.end);
            if (std::isfinite(m)) {
                r.refMass = m, r.refT = refTemp;
                break;
            }
        }
        if (!std::isfinite(r.refMass)) {
            r.error = QStringLiteral("The run does not pass %1 °C while heating: choose another reference temperature.").arg(refTemp);
            return r;
        }
    } else {
        r.refMass = run.mass.first(), r.refT = run.temp.first();
    }
    if (!(std::abs(r.refMass) > 0)) {
        r.error = QStringLiteral("The reference mass is zero.");
        return r;
    }
    r.massPct.resize(n);
    for (int i = 0; i < n; ++i) r.massPct[i] = run.mass[i] / r.refMass * 100;

    // window from the main heating segment's temperature step per point
    QVector<double> dT;
    for (int i = S.begin + 1; i < S.end; ++i) dT << std::abs(run.temp[i] - run.temp[i - 1]);
    const double dTp = std::max(median(dT), 1e-6);
    const int segLen = S.end - S.begin;
    int w = int(std::lround(st.dtgWindowK / dTp));
    w = std::clamp(w | 1, 5, std::max(5, (segLen / 3) | 1));
    if (w > segLen) w = (segLen - 1) | 1;
    r.window = w;
    r.windowK = w * dTp;
    const int order = std::clamp(st.dtgOrder, 1, 4);

    r.dtg = QVector<double>(n, NAN);
    if (run.hasTime()) r.dtgPerMin = QVector<double>(n, NAN);
    for (const Segment &g : run.segments) {
        const int len = g.end - g.begin;
        if (len < 5) continue;
        const int wg = std::min(w, (len - 1) | 1);
        const QVector<double> dm = savitzkyGolay(slice(r.massPct, g.begin, g.end), wg, order, 1);
        const QVector<double> dTi = savitzkyGolay(slice(run.temp, g.begin, g.end), wg, order, 1);
        QVector<double> dti;
        if (run.hasTime()) dti = savitzkyGolay(slice(run.time, g.begin, g.end), wg, order, 1);
        for (int i = 0; i < len; ++i) {
            if (g.type != SegmentType::Isothermal && std::abs(dTi[i]) > 1e-9) r.dtg[g.begin + i] = dm[i] / dTi[i];
            if (!dti.isEmpty() && dti[i] > 0) r.dtgPerMin[g.begin + i] = dm[i] / dti[i] * 60;
        }
    }

    // DTG noise from the mass noise (residuals of a Savitzky–Golay smooth with the same window)
    {
        const QVector<double> m = slice(r.massPct, S.begin, S.end);
        const QVector<double> sm = savitzkyGolay(m, w, order, 0);
        QVector<double> res(m.size());
        for (int i = 0; i < m.size(); ++i) res[i] = m[i] - sm[i];
        const int h = w / 2;
        const double c0 = sgWeights(h, h, order, 0)[h];
        const double sigmaM = robustSigma(res) / std::sqrt(std::max(1e-6, 1 - c0));
        double sumU2 = 0;
        for (int u = -h; u <= h; ++u) sumU2 += double(u) * u;
        r.dtgNoise = sigmaM / std::sqrt(sumU2) / dTp;
    }

    // steps: regions where the DTG mass-loss rate stays above its low level, split at valleys between peaks
    const int a = S.begin, b = S.end, edge = w / 2;
    QVector<double> rate(n, 0.0);
    for (int i = a + edge; i < b - edge; ++i) rate[i] = std::isfinite(r.dtg[i]) ? -r.dtg[i] : 0;
    const double sigma = std::isfinite(r.dtgNoise) ? r.dtgNoise : 0;
    // A region starts where the rate passes 3 sigma and extends while it stays above 1 sigma (noise only, so a
    // small step beside a large one is found too). Inside a region each DTG peak is a step whose ends are where the
    // rate falls to 2 % of its own peak (or to the noise), i.e. back to its local baseline. Two neighbouring peaks
    // are separate steps when the DTG between them drops to 5 % of the smaller peak (or the noise); otherwise they
    // overlap and are split at the valley, or, with a shallow valley, are one step with a shoulder.
    const double seed = std::max(3 * sigma, 1e-9), lowR = std::max(sigma, 1e-9);
    const int wK10 = std::max(3, int(std::lround(10 / dTp)));
    const int hi = b - edge;   // the last usable point + 1
    // from p in direction dir while the rate stays above lv (a dip shorter than half the window is noise); the first
    // point at or below lv, or the limit
    auto walk = [&](int p, int dir, int limit, double lv) {
        int i = p;
        while (i != limit) {
            const int nx = i + dir;
            if (rate[nx] > lv) {
                i = nx;
                continue;
            }
            int j = nx, cnt = 0;
            while (j != limit && rate[j] <= lv && cnt < w / 2) j += dir, ++cnt;
            if (j != limit && rate[j] > lv && cnt < w / 2) {
                i = j;
                continue;
            }
            return nx;
        }
        return limit;
    };
    for (int i = a + edge; i < hi;) {
        if (rate[i] <= seed) {
            ++i;
            continue;
        }
        int i0 = walk(i, -1, a + edge, lowR);
        i0 = std::max(a, i0 - (i0 > a + edge ? 0 : 1));
        if (!r.steps.isEmpty() && i0 < r.steps.last().edgeTo) i0 = r.steps.last().edgeTo;
        const int i1 = std::min(walk(i, +1, hi - 1, lowR), b - 1);
        i = std::max(i + 1, i1 + 1);
        // peaks in [i0, i1]
        QVector<int> pk;
        for (int j = i0 + 1; j < i1; ++j)
            if (rate[j] >= rate[j - 1] && rate[j] > rate[j + 1] && rate[j] > seed) pk << j;
        if (pk.isEmpty()) pk << int(std::max_element(rate.begin() + i0, rate.begin() + i1 + 1) - rate.begin());
        auto valley = [&](int p, int q) { return int(std::min_element(rate.begin() + p, rate.begin() + q + 1) - rate.begin()); };
        auto separated = [&](int p, int q) { return rate[valley(p, q)] <= std::max(2 * sigma, 0.05 * std::min(rate[p], rate[q])); };
        // noise ripples and shoulders: a valley that is neither deep nor a return to the baseline joins two peaks
        for (bool merged = true; merged && pk.size() > 1;) {
            merged = false;
            int worst = -1;
            double worstProm = 1e300;
            for (int k = 0; k + 1 < pk.size(); ++k) {
                if (separated(pk[k], pk[k + 1])) continue;
                const int v = valley(pk[k], pk[k + 1]);
                const double lower = std::min(rate[pk[k]], rate[pk[k + 1]]);
                const double prom = lower - rate[v];
                if (prom < std::max(5 * sigma, 0.3 * lower) && prom < worstProm) worstProm = prom, worst = k;
            }
            if (worst >= 0) {
                pk.removeAt(rate[pk[worst]] < rate[pk[worst + 1]] ? worst : worst + 1);
                merged = true;
            }
        }
        const int np = int(pk.size());
        QVector<int> from(np), to(np);
        QVector<bool> ovl(np, false);   // overlaps the previous one
        for (int k = 0; k < np; ++k) {
            const double lv = std::max(lowR, 0.02 * rate[pk[k]]);
            const int left = k > 0 ? valley(pk[k - 1], pk[k]) : i0, right = k + 1 < np ? valley(pk[k], pk[k + 1]) : i1;
            from[k] = walk(pk[k], -1, left, lv);
            to[k] = walk(pk[k], +1, right, lv);
            if (k > 0 && !separated(pk[k - 1], pk[k])) ovl[k] = true, from[k] = left, to[k - 1] = left;
        }
        // The loss from plateau to plateau: on a side without an overlapping neighbour, from where the rate is back at the
        // noise (not at 2 % of the peak, which leaves out about 1 % of a step: calcium oxalate gave 12.23 / 18.99 / 29.82 %
        // for 12.33 / 19.17 / 30.12 %), never past the valley to the next peak
        auto lossRange = [&](int k) {
            const int nk = int(pk.size());
            const int left = k > 0 ? valley(pk[k - 1], pk[k]) : i0, right = k + 1 < nk ? valley(pk[k], pk[k + 1]) : i1;
            const int lf = ovl[k] ? from[k] : std::min(from[k], walk(pk[k], -1, left, lowR));
            const int lt = k + 1 < nk && ovl[k + 1] ? to[k] : std::max(to[k], walk(pk[k], +1, right, lowR));
            return std::pair<int, int>{lf, lt};
        };
        // a part smaller than the smallest step joins the overlapping neighbour it is less separated from
        while (true) {
            int k = -1;
            double least = st.minStepPct;
            for (int j = 0; j < pk.size(); ++j) {
                const bool hasN = ovl[j] || (j + 1 < pk.size() && ovl[j + 1]);
                const auto [lf, lt] = lossRange(j);
                const double loss = r.massPct[lf] - r.massPct[lt];
                if (hasN && loss < least) least = loss, k = j;
            }
            if (k < 0) break;
            const bool canL = ovl[k], canR = k + 1 < pk.size() && ovl[k + 1];
            const bool left = canL && (!canR || rate[from[k]] > rate[to[k]]);
            const int lo = left ? k - 1 : k, hi2 = lo + 1;
            const int keep = rate[pk[lo]] >= rate[pk[hi2]] ? pk[lo] : pk[hi2];
            to[lo] = to[hi2];
            pk[lo] = keep;
            pk.removeAt(hi2), from.removeAt(hi2), to.removeAt(hi2), ovl.removeAt(hi2);
        }
        for (int k = 0; k < pk.size(); ++k) {
            Step s;
            s.segment = seg;
            s.edgeFrom = from[k], s.edgeTo = to[k], s.peak = pk[k];
            s.overlapsPrevious = ovl[k] && !r.steps.isEmpty() && r.steps.last().edgeTo == s.edgeFrom;
            s.edgeFromT = run.temp[s.edgeFrom], s.edgeToT = run.temp[s.edgeTo], s.peakT = run.temp[s.peak];
            const auto [lossFrom, lossTo] = lossRange(k);
            s.lossFrom = lossFrom, s.lossTo = lossTo;
            s.lossFromT = run.temp[lossFrom], s.lossToT = run.temp[lossTo];
            s.lossPct = r.massPct[lossFrom] - r.massPct[lossTo];
            s.residuePct = r.massPct[lossTo];
            s.dtgPeak = r.dtg[s.peak];
            s.peakToNoise = sigma > 0 ? rate[s.peak] / sigma : INFINITY;
            s.atmosphere = S.atmosphere;
            if (s.lossPct < st.minStepPct) continue;
            r.steps << s;
        }
    }
    // A narrow step: over the step the DTG is smoothed over a third of its width (its loss divided by its DTG peak, about the
    // width at half height), as the DSC's slopes on a narrow peak, at least a tenth of the window and 5 points; the full
    // window lowers the peak of a logistic step of w = 5 K by 5 %. Twice, the second time with the new height. The steps and
    // their losses stay as found with the full window. Only a step that stands alone (no overlap with a neighbour) is
    // narrowed, and only where the narrow DTG still has its peak at the step's peak (not two steps taken as one) and stands
    // ten times above its own noise (Savitzky-Golay: the derivative's noise grows as the window's points to the power 1.5).
    for (int k = 0; k < r.steps.size(); ++k) {
        Step &s = r.steps[k];
        if (s.overlapsPrevious || (k + 1 < r.steps.size() && r.steps[k + 1].overlapsPrevious)) continue;
        if (!(s.lossFrom < s.peak && s.peak < s.lossTo)) continue;   // the peak stays where the full window found it, inside the step
        for (int pass = 0; pass < 2; ++pass) {
            if (!(std::abs(s.dtgPeak) > 0)) break;
            const double kelvin = std::clamp(std::abs(s.lossPct / s.dtgPeak) / 3, st.dtgWindowK / 10, st.dtgWindowK);
            const int wn = std::max(5, int(std::lround(kelvin / dTp)) | 1);
            if (wn >= w) break;
            const int lo = std::max(S.begin, s.lossFrom - wn / 2), hi = std::min(S.end, s.lossTo + wn / 2 + 1);
            if (hi - lo < wn) break;
            const QVector<double> dm = savitzkyGolay(slice(r.massPct, lo, hi), wn, order, 1);
            const QVector<double> dTi = savitzkyGolay(slice(run.temp, lo, hi), wn, order, 1);
            QVector<double> dti;
            if (run.hasTime()) dti = savitzkyGolay(slice(run.time, lo, hi), wn, order, 1);
            auto narrow = [&](int i) { return std::abs(dTi[i - lo]) > 1e-9 ? dm[i - lo] / dTi[i - lo] : NAN; };
            int top = s.peak;   // the narrow DTG's peak over the step (same sign as the step's)
            for (int i = s.lossFrom; i <= s.lossTo; ++i)
                if (std::isfinite(narrow(i)) && narrow(i) * s.dtgPeak > 0 && std::abs(narrow(i)) > std::abs(narrow(top))) top = i;
            const double here = narrow(s.peak), peakNarrow = narrow(top);
            const double noiseNarrow = sigma * std::pow(double(w) / wn, 1.5);
            if (!std::isfinite(here) || !std::isfinite(peakNarrow) || here * s.dtgPeak <= 0 || std::abs(here) < 0.8 * std::abs(peakNarrow) ||
                (noiseNarrow > 0 && std::abs(peakNarrow) < 10 * noiseNarrow))
                break;   // two steps taken as one, or too noisy for the narrow window: the full window's DTG stays
            for (int i = s.lossFrom + 1; i < s.lossTo; ++i) {   // (the ends stay: a neighbour's DTG meets them)
                if (std::isfinite(narrow(i))) r.dtg[i] = narrow(i), rate[i] = -narrow(i);   // (rate: the inner steps below)
                if (!dti.isEmpty() && dti[i - lo] > 0) r.dtgPerMin[i] = dm[i - lo] / dti[i - lo] * 60;
            }
            s.dtgPeak = r.dtg[s.peak];   // the height at the same place (moving the peak moved onsets and warnings)
            s.peakToNoise = noiseNarrow > 0 ? -s.dtgPeak / noiseNarrow : INFINITY;   // (as above: a loss positive)
        }
    }
    // tangents: the plateau before and after (up to 10 K, not into a neighbouring step), the tangent at the DTG peak
    for (int k = 0; k < r.steps.size(); ++k) {
        Step &s = r.steps[k];
        const Line tangent{r.massPct[s.peak] - s.dtgPeak * s.peakT, s.dtgPeak};
        const int prevTo = k > 0 ? r.steps[k - 1].edgeTo : a;
        const int nextFrom = k + 1 < r.steps.size() ? r.steps[k + 1].edgeFrom : b - 1;
        Line pre, post;
        if (s.edgeFrom - std::max(prevTo, s.edgeFrom - wK10) >= 3) pre = fitLine(run.temp, r.massPct, std::max(prevTo, s.edgeFrom - wK10), s.edgeFrom + 1);
        if (!pre.valid() || pre.b < s.dtgPeak * 0.5 || s.overlapsPrevious) pre = Line{r.massPct[s.edgeFrom], 0};
        if (std::min(nextFrom, s.edgeTo + wK10) - s.edgeTo >= 3) post = fitLine(run.temp, r.massPct, s.edgeTo, std::min(nextFrom, s.edgeTo + wK10) + 1);
        const bool nextOverlaps = k + 1 < r.steps.size() && r.steps[k + 1].overlapsPrevious;
        if (!post.valid() || post.b < s.dtgPeak * 0.5 || nextOverlaps) post = Line{r.massPct[s.edgeTo], 0};
        s.onset = crossing(pre, tangent);
        s.endset = crossing(post, tangent);
    }
    // further peaks and shoulders inside a step: where the DTG bends down (its second derivative over 24 K has a minimum),
    // at least 20 K from a stronger one. One reaction bends down once; the limits are from simulated single reactions.
    if (!r.steps.isEmpty()) {
        const QVector<double> bend = savitzkyGolay(slice(rate, a, b), std::max(7, int(std::lround(24 / dTp)) | 1), 3, 2);
        const int h20 = std::max(2, int(std::lround(20 / dTp)));
        for (Step &s : r.steps) {
            QVector<double> loses;   // within 10 K on either side, %
            double most = 0;
            for (int i = s.edgeFrom; i <= s.edgeTo; ++i) most = std::max(most, -bend[i - a]);
            for (int i = std::max(s.edgeFrom, a + edge) + 1; i < std::min(s.edgeTo, b - edge) - 1; ++i) {
                const double v = -bend[i - a];
                if (v < 0.15 * most || rate[i] < std::max(8 * sigma, 0.1 * rate[s.peak]) || std::abs(run.temp[i] - s.peakT) < 20) continue;
                if (run.temp[i] < s.onset || run.temp[i] > s.endset) continue;   // the tails
                bool top = true, valley = false;
                for (int j = std::max(a, i - h20); j <= std::min(b - 1, i + h20) && top; ++j) top = j == i || -bend[j - a] < v;
                if (!top) continue;
                // between it and the main peak the curve must bend up again
                for (int j = std::min(i, s.peak); j <= std::max(i, s.peak); ++j) valley |= bend[j - a] > 0.05 * most;
                if (!valley) continue;
                double before = rate[i], after = rate[i];   // a peak of its own falls on both sides within 15 K
                for (int j = i; j < b - edge && run.temp[j] < run.temp[i] + 15; ++j) after = std::min(after, rate[j]);
                for (int j = i; j > a + edge && run.temp[j] > run.temp[i] - 15; --j) before = std::min(before, rate[j]);
                s.inner << Step::Inner{run.temp[i], rate[i] / rate[s.peak], std::max(before, after) > 0.97 * rate[i]};
                int lo = i, hi = i;
                while (lo > a && run.temp[lo] > run.temp[i] - 10) --lo;
                while (hi < b - 1 && run.temp[hi] < run.temp[i] + 10) ++hi;
                loses << r.massPct[lo] - r.massPct[hi];
            }
            while (s.inner.size() > 3) {   // the three with the most loss
                const int k = int(std::min_element(loses.begin(), loses.end()) - loses.begin());
                s.inner.removeAt(k), loses.removeAt(k);
            }
        }
    }
    r.residuePct = r.massPct[b - 1];
    const int driftEnd = r.steps.isEmpty() ? b - 1 : r.steps.first().lossFrom;   // not counted twice
    r.driftPct = r.massPct[driftEnd] - r.massPct[a];
    r.driftFromT = run.temp[a], r.driftToT = run.temp[driftEnd];
    // holds after the ramp: the net change; a change within the scatter of single points is not a loss
    for (int k = seg + 1; k < run.segments.size(); ++k) {
        const Segment &g = run.segments[k];
        if (g.type != SegmentType::Isothermal || g.end - g.begin < 5) continue;
        QVector<double> diff;
        for (int i = g.begin + 1; i < g.end; ++i) diff << r.massPct[i] - r.massPct[i - 1];
        // where segments are found from the heating rate, the ramp keeps up to half a minute of the hold: go back
        // to where the temperature of the hold was reached (within 0.5 K), at most half a minute or three points
        const double T = median(slice(run.temp, g.begin, g.end));
        const Segment &before = run.segments[k - 1];
        int first = g.begin;
        while (!run.segmentsFromFile && before.type != SegmentType::Isothermal && first > before.begin && std::abs(run.temp[first - 1] - T) <= 0.5 &&
               (g.begin - first < 3 || (run.hasTime() && run.time[g.begin] - run.time[first - 1] <= 30)))
            --first;
        const double loss = r.massPct[first] - r.massPct[g.end - 1];
        if (!(loss >= st.minStepPct) || loss < 3 * robustSigma(diff)) continue;
        r.holds << HoldLoss{k, T, loss, first < g.begin ? r.massPct[first] - r.massPct[g.begin - 1] : 0, r.massPct[g.end - 1], g.atmosphere,
                            g.atmosphere == Atmosphere::Air && S.atmosphere == Atmosphere::Inert && run.segments[k - 1].atmosphere == Atmosphere::Inert};
    }
    r.ok = true;
    return r;
}

}  // namespace thermal
