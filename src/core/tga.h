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
    double refTemp = 120;            // °C, on the first heating segment; NaN: the plateau after the volatile loss (dryPlateau)
    bool refAtEnd = false;           // mass in % of the mass at the end of the heating (goes before refAtTemperature)
    QString basisName() const;       // "the initial mass", "the mass at 120 °C", "the dry mass (plateau)", "the final mass"
    // Savitzky–Golay window, in K of the heating segment. 10 K: on a simulated run (1 point per 1/6 K,
    // 0.015 % mass noise) 5 K left DTG noise at ~2 % of the largest peak, visibly ragged; 10 K cuts it to ~0.7 %
    // while staying well under the width of a typical decomposition step (some 30 K at 10 K/min), so peak
    // temperatures move by < 2 K and neighbouring steps (100+ K apart) are not merged.
    double dtgWindowK = 10;
    int dtgOrder = 2;
    double minStepPct = 0.5;         // smaller steps are not reported
    double minSampleMg = 5;          // the sample-mass check (a setting, not a standard's limit)
    double driftLimitPct = 0.3;      // mass change before the first step that counts as drift
};

struct Step {
    int segment = -1;
    int peak = 0;                    // point index of the DTG peak
    int lossFrom = 0, lossTo = 0;    // the step's range: plateau to plateau, where its loss is read (shown as from–to)
    double lossFromT = NAN, lossToT = NAN;
    int edgeFrom = 0, edgeTo = 0;    // the 2 % edges: where the DTG falls to 2 % of its peak (or to a neighbour); not shown
    double edgeFromT = NAN, edgeToT = NAN;   // (the tangents' plateaus start here)
    double onset = NAN, endset = NAN, peakT = NAN;   // °C
    double lossPct = NAN;            // of the reference mass
    double residuePct = NAN;         // mass left after the step
    double dtgPeak = NAN;            // %/°C (negative: mass loss)
    double peakToNoise = NAN;        // DTG peak / DTG noise
    struct Inner { double T = NAN, share = NAN; bool shoulder = false; };   // share: of the loss rate at the main peak
    QVector<Inner> inner;            // further peaks and shoulders of the DTG inside this step
    bool overlapsPrevious = false;   // DTG does not return to its low level between this step and the one before
    Atmosphere atmosphere = Atmosphere::Unknown;
};

// A mass loss during a hold after the ramp, e.g. carbon burnt in air: no onset or DTG peak, there is no ramp.
struct HoldLoss {
    int segment = -1;
    double temp = NAN;               // °C, the median over the hold
    double lossPct = NAN;            // from where the hold's temperature is reached to its last point, of the reference mass
    double earlyPct = 0;             // the part of it that lies in the segment before (segments found from the rate end late)
    double residuePct = NAN;         // at the end of the hold
    Atmosphere atmosphere = Atmosphere::Unknown;
    bool gasToAir = false;           // the ramp and the segment before were inert, this one is oxidising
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
    QVector<HoldLoss> holds;         // later isothermal segments that lose at least the smallest step
    QString smoothing() const;       // "Savitzky–Golay, order 2, 31 points (5.0 K)"
};

bool setBasis(const QString &word, TgaSettings *s);   // "initial", "dry", "final" or a temperature in °C

// Where the mass changes least between 100 and 250 °C on the main heating (the plateau after water or solvent); NaN without one
double dryPlateau(const Run &run);

TgaResult analyseTga(const Run &run, const TgaSettings &s = {});

}  // namespace thermal
