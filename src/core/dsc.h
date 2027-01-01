#pragma once
// Differential scanning calorimetry: a baseline (linear or sigmoidal) under a chosen peak window, onset, peak and
// endset temperatures, enthalpy from the peak area, and the glass transition (midpoint and ΔCp by tangents).
// General principles: ISO 11357-1:2023.
#include "core/run.h"

namespace thermal {

enum class BaselineKind { Linear, Sigmoidal };
QString baselineName(BaselineKind b);

struct DscSettings {
    bool exoUp = true;   // the sign convention of the signal: exothermic up (an input; the file's statement fills it)
    BaselineKind baseline = BaselineKind::Linear;
    double minSampleMg = 2;   // the sample-mass check (a setting, not a standard's limit)
};

// a temperature window in one segment (a heating or cooling segment is monotonic in temperature)
struct Window {
    int segment = -1;
    double from = NAN, to = NAN;   // °C, from < to
};

struct DscPeak {
    bool ok = false;
    QString error;
    Window window;
    int i0 = 0, i1 = 0, ip = 0;     // first, last and peak point
    QVector<double> baseline;       // the signal's baseline at points i0..i1, in the signal's own units and sign
    bool endothermic = true;
    double onset = NAN, peakT = NAN, endset = NAN;   // °C
    double enthalpy = NAN;          // J/g, positive for endothermic
    double area = NAN;              // mJ (when the signal is in mW) or J/g (W/g)
    bool tangentLeftOut = false;    // sigmoidal baseline: the signal beside the window is no baseline (another peak, a glass transition, noise), its tangent is not used
    double otherArea = NAN, otherEnthalpy = NAN;   // the same with the other baseline (linear or sigmoidal)
    double edgeShare = 0;           // what a baseline that is not straight beside the window may shift the area by, as a share of it
    double endShare[2] = {0, 0};    // the same for a signal that is still changing at the first and at the last point
    bool overlapping = false;       // two or more peaks in the window: the onset is that of the first, the endset that of the last
    double height = NAN;            // peak height above the baseline, in the signal's units (endothermic positive)
};

struct GlassTransition {
    bool ok = false;
    QString error;
    Window window;
    double onset = NAN, midpoint = NAN, endset = NAN;   // °C
    double step = NAN;              // heat-flow step at the midpoint, W/g (endothermic positive)
    double deltaCp = NAN;           // J/(g K), above minus below the transition on heating and on cooling
    QVector<double> preLine, postLine;   // a, b of the extrapolated lines (signal units vs °C), for plotting
};

// heat flow in W/g when the sample mass is known (or the file gives W/g), else as in the file
QVector<double> heatFlowPerGram(const Run &run, bool *perGram = nullptr);

DscPeak analysePeak(const Run &run, const Window &w, const DscSettings &s = {});
// how much the area depends on the baseline chosen, as a share of it; said at the enthalpy from kBaselineMatters on
constexpr double kBaselineMatters = 0.05;
double heatDoubt(const DscPeak &p);
GlassTransition analyseGlass(const Run &run, const Window &w, const DscSettings &s = {});

// peak windows suggested in a segment: where the signal leaves a smooth baseline by more than its noise
QVector<Window> suggestPeaks(const Run &run, int segment);

// Crystallinity of a polymer: X = (dHm - dHcc) / (dH100 * w), dHm the melting enthalpy, dHcc that of cold crystallization
// on the same heating, dH100 the melting enthalpy of the fully crystalline polymer, w the polymer's mass fraction in the sample.
// Built-in dH100 only where a checked source gives it; published values differ by 10 % or more, so the user may enter another.
struct PolymerRef {
    QString key, name;
    double dH100;      // J/g
    QString source;
};
const QVector<PolymerRef> &polymerReferences();   // PE, PP, PET
struct CrystallinitySettings {
    QString polymer;          // empty: not calculated; a key of polymerReferences(), or "other"
    double dH100 = NAN;       // J/g: the user's value (needed for "other"; replaces the built-in one when given)
    double fraction = 1;      // mass fraction of the polymer in the sample, 0 < w <= 1
};
struct Crystallinity {
    bool ok = false;
    QString error;            // why there is none (no heating with a melting peak ...)
    QString polymer, source;  // the name, and where dH100 comes from ("entered by the user" for the user's value)
    double dH100 = NAN, fraction = 1;
    int melt = -1;            // index of the melting peak
    QVector<int> cold;        // indices of the cold-crystallization peaks (exothermic, below the melting peak, same heating)
    double dHm = NAN, dHcc = 0, percent = NAN;   // J/g, J/g, %
};
// melting: the largest endothermic peak in the first heating segment that has one; cold crystallization: the exothermic
// peaks of that segment below its peak temperature
Crystallinity crystallinity(const Run &run, const QVector<DscPeak> &peaks, const CrystallinitySettings &s);
QString crystallinityText(const Crystallinity &c);   // the result, the formula with its numbers, and the source

}  // namespace thermal
