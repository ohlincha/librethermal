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

}  // namespace thermal
