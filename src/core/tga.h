#pragma once
// Thermogravimetry: mass in % of a reference mass, DTG (Savitzky–Golay derivative) and mass-loss steps found from
// DTG peaks, each with tangent onset and endset (ISO 11358-1 construction), peak temperature, mass loss and residue.
#include "core/run.h"

namespace thermal {

// Savitzky–Golay: a polynomial of the given order fitted by least squares to `window` points (odd) around each
// point, evaluated there (deriv 0: smoothed value, 1: first derivative per point). At the ends the window is
// shifted inside the data.
QVector<double> savitzkyGolay(const QVector<double> &y, int window, int order, int deriv);

struct TgaSettings {
    bool refAtTemperature = false;   // mass in % of the mass at refTemp (e.g. after drying) instead of the first point
    double refTemp = 120;            // °C, on the first heating segment
    double dtgWindowK = 5;           // Savitzky–Golay window, in K of the heating segment
    int dtgOrder = 2;
    double minStepPct = 0.5;         // smaller steps are not reported
    double minSampleMg = 5;          // the sample-mass check (a setting, not a standard's limit)
    double driftLimitPct = 0.3;      // mass change before the first step that counts as drift
};

struct Step {
    int segment = -1;
    int from = 0, to = 0, peak = 0;  // point indices: where DTG leaves and returns to its low level, and its peak
    double fromT = NAN, toT = NAN;
    double onset = NAN, endset = NAN, peakT = NAN;   // °C
    double lossPct = NAN;            // of the reference mass
    double residuePct = NAN;         // mass left after the step
    double dtgPeak = NAN;            // %/°C (negative: mass loss)
    double peakToNoise = NAN;        // DTG peak / DTG noise
    bool overlapsPrevious = false;   // DTG does not return to its low level between this step and the one before
    Atmosphere atmosphere = Atmosphere::Unknown;
};

struct TgaResult {
    bool ok = false;
    QString error;
    int segment = -1;                // the heating segment analysed (the longest)
    double refMass = NAN;            // in the file's mass unit
    double refT = NAN;
    QVector<double> massPct;         // every point, % of the reference
    QVector<double> dtg;             // %/°C at every heating/cooling point (NaN in holds)
    QVector<double> dtgPerMin;       // %/min at every point (empty without time)
    int window = 0;                  // Savitzky–Golay points
    double windowK = NAN;            // ... in K
    double dtgNoise = NAN;           // %/°C, one standard deviation, from the mass noise
    double residuePct = NAN;         // at the end of the heating segment
    double driftPct = NAN;           // mass change from the segment start to the first step
    double driftFromT = NAN, driftToT = NAN;
    QVector<Step> steps;
    QString smoothing() const;       // "Savitzky–Golay, order 2, 31 points (5.0 K)"
};

TgaResult analyseTga(const Run &run, const TgaSettings &s = {});

}  // namespace thermal
