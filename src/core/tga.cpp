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
    if (st.refAtTemperature) {
        for (const Segment &g : run.segments) {
            if (g.type != SegmentType::Heating) continue;
            const double m = valueAt(run.temp, run.mass, st.refTemp, g.begin, g.end);
            if (std::isfinite(m)) {
                r.refMass = m, r.refT = st.refTemp;
                break;
            }
        }
        if (!std::isfinite(r.refMass)) {
            r.error = QStringLiteral("The run does not pass %1 °C while heating: choose another reference temperature.").arg(st.refTemp);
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
    double rmax = 0;
    for (int i = a + edge; i < b - edge; ++i) {
        rate[i] = std::isfinite(r.dtg[i]) ? -r.dtg[i] : 0;
        rmax = std::max(rmax, rate[i]);
    }
    const double sigma = std::isfinite(r.dtgNoise) ? r.dtgNoise : 0;
    // a step starts where the rate passes 3 sigma and extends while it stays above 1 sigma (and 2 % of the largest:
    // the far tail of a broad step is not an overlap; the seed is never below the low level)
    const double low = std::max({sigma, 0.02 * rmax, 1e-9}), seed = std::max(3 * sigma, low);
    const int wK10 = std::max(3, int(std::lround(10 / dTp)));
    for (int i = a + edge; i < b - edge;) {
        if (rate[i] <= seed) {
            ++i;
            continue;
        }
        int i0 = i;
        while (i0 > a + edge && rate[i0 - 1] > low) --i0;
        i0 = std::max(a, i0 - 1);
        if (!r.steps.isEmpty() && i0 < r.steps.last().to) i0 = r.steps.last().to;
        int i1 = i;
        // a dip below the low level shorter than half the window is noise, not the end of the step
        while (i1 < b - edge) {
            if (rate[i1] > low) {
                ++i1;
                continue;
            }
            int j = i1;
            while (j < std::min(b - edge, i1 + w / 2) && rate[j] <= low) ++j;
            if (j < b - edge && rate[j] > low) {
                i1 = j;
                continue;
            }
            break;
        }
        i = i1;
        // peaks in [i0, i1)
        QVector<int> pk;
        for (int j = i0 + 1; j < i1 - 1; ++j)
            if (rate[j] >= rate[j - 1] && rate[j] > rate[j + 1]) pk << j;
        if (pk.isEmpty()) pk << int(std::max_element(rate.begin() + i0, rate.begin() + i1) - rate.begin());
        auto valley = [&](int p, int q) { return int(std::min_element(rate.begin() + p, rate.begin() + q + 1) - rate.begin()); };
        for (bool merged = true; merged && pk.size() > 1;) {
            merged = false;
            int worst = -1;
            double worstProm = 1e300;
            for (int k = 0; k + 1 < pk.size(); ++k) {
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
        QVector<int> bounds{i0};
        for (int k = 0; k + 1 < pk.size(); ++k) bounds << valley(pk[k], pk[k + 1]);
        bounds << std::min(i1, b - 1);
        // a part smaller than the smallest step joins the neighbour it is less separated from
        while (pk.size() > 1) {
            int k = -1;
            double least = st.minStepPct;
            for (int j = 0; j < pk.size(); ++j) {
                const double loss = r.massPct[bounds[j]] - r.massPct[bounds[j + 1]];
                if (loss < least) least = loss, k = j;
            }
            if (k < 0) break;
            const bool left = k > 0 && (k + 1 >= pk.size() || rate[bounds[k]] > rate[bounds[k + 1]]);
            const int other = left ? k - 1 : k + 1, cut = left ? k : k + 1;
            const int keep = rate[pk[k]] >= rate[pk[other]] ? pk[k] : pk[other];
            bounds.removeAt(cut);
            pk.removeAt(std::max(k, other));
            pk[std::min(k, other)] = keep;
        }
        for (int k = 0; k < pk.size(); ++k) {
            Step s;
            s.segment = seg;
            s.from = bounds[k], s.to = bounds[k + 1], s.peak = pk[k];
            s.overlapsPrevious = k > 0;
            s.fromT = run.temp[s.from], s.toT = run.temp[s.to], s.peakT = run.temp[s.peak];
            s.lossPct = r.massPct[s.from] - r.massPct[s.to];
            s.residuePct = r.massPct[s.to];
            s.dtgPeak = r.dtg[s.peak];
            s.peakToNoise = sigma > 0 ? rate[s.peak] / sigma : INFINITY;
            s.atmosphere = S.atmosphere;
            if (s.lossPct < st.minStepPct) continue;
            r.steps << s;
        }
    }
    // tangents: the plateau before and after (up to 10 K, not into a neighbouring step), the tangent at the DTG peak
    for (int k = 0; k < r.steps.size(); ++k) {
        Step &s = r.steps[k];
        const Line tangent{r.massPct[s.peak] - s.dtgPeak * s.peakT, s.dtgPeak};
        const int prevTo = k > 0 ? r.steps[k - 1].to : a;
        const int nextFrom = k + 1 < r.steps.size() ? r.steps[k + 1].from : b - 1;
        Line pre, post;
        if (s.from - std::max(prevTo, s.from - wK10) >= 3) pre = fitLine(run.temp, r.massPct, std::max(prevTo, s.from - wK10), s.from + 1);
        if (!pre.valid() || pre.b < s.dtgPeak * 0.5 || s.overlapsPrevious) pre = Line{r.massPct[s.from], 0};
        if (std::min(nextFrom, s.to + wK10) - s.to >= 3) post = fitLine(run.temp, r.massPct, s.to, std::min(nextFrom, s.to + wK10) + 1);
        const bool nextOverlaps = k + 1 < r.steps.size() && r.steps[k + 1].overlapsPrevious;
        if (!post.valid() || post.b < s.dtgPeak * 0.5 || nextOverlaps) post = Line{r.massPct[s.to], 0};
        s.onset = crossing(pre, tangent);
        s.endset = crossing(post, tangent);
    }
    r.residuePct = r.massPct[b - 1];
    const int driftEnd = r.steps.isEmpty() ? b - 1 : r.steps.first().from;
    r.driftPct = r.massPct[driftEnd] - r.massPct[a];
    r.driftFromT = run.temp[a], r.driftToT = run.temp[driftEnd];
    r.ok = true;
    return r;
}

}  // namespace thermal
