#pragma once
// Small numerical helpers shared by the TGA and DSC analyses.
#include <QVector>
#include <algorithm>
#include <cmath>

namespace thermal {

struct Line {
    double a = NAN, b = NAN;   // y = a + b x
    double at(double x) const { return a + b * x; }
    bool valid() const { return std::isfinite(a) && std::isfinite(b); }
};

// least-squares line through (x[i], y[i]) for i in [from, to); fewer than 2 points: NaN
inline Line fitLine(const QVector<double> &x, const QVector<double> &y, int from, int to) {
    from = std::max(from, 0), to = std::min<int>(to, int(std::min(x.size(), y.size())));
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    int n = 0;
    for (int i = from; i < to; ++i) {
        if (!std::isfinite(x[i]) || !std::isfinite(y[i])) continue;
        sx += x[i], sy += y[i], sxx += x[i] * x[i], sxy += x[i] * y[i], ++n;
    }
    if (n < 2) return {};
    const double d = n * sxx - sx * sx;
    if (std::abs(d) < 1e-300) return {};
    const double b = (n * sxy - sx * sy) / d;
    return {(sy - b * sx) / n, b};
}

// x where two lines cross
inline double crossing(const Line &p, const Line &q) {
    if (!p.valid() || !q.valid() || std::abs(p.b - q.b) < 1e-300) return NAN;
    return (q.a - p.a) / (p.b - q.b);
}

inline double median(QVector<double> v) {
    v.erase(std::remove_if(v.begin(), v.end(), [](double x) { return !std::isfinite(x); }), v.end());
    if (v.isEmpty()) return NAN;
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return v[v.size() / 2];
}

// robust standard deviation (median absolute deviation × 1.4826)
inline double robustSigma(const QVector<double> &v) {
    const double m = median(v);
    QVector<double> d;
    d.reserve(v.size());
    for (double x : v)
        if (std::isfinite(x)) d << std::abs(x - m);
    return 1.4826 * median(d);
}

// y at x by linear interpolation along points [from, to) whose x need not be monotonic: the first crossing
inline double valueAt(const QVector<double> &x, const QVector<double> &y, double at, int from, int to) {
    for (int i = from + 1; i < to; ++i) {
        const double x0 = x[i - 1], x1 = x[i];
        if ((x0 <= at && at <= x1) || (x1 <= at && at <= x0)) {
            if (x1 == x0) return y[i];
            return y[i - 1] + (y[i] - y[i - 1]) * (at - x0) / (x1 - x0);
        }
    }
    return NAN;
}

// trapezoidal integral of y dx over [from, to]
inline double trapz(const QVector<double> &x, const QVector<double> &y, int from, int to) {
    double s = 0;
    for (int i = from + 1; i <= to; ++i) s += 0.5 * (y[i] + y[i - 1]) * (x[i] - x[i - 1]);
    return s;
}

}  // namespace thermal
