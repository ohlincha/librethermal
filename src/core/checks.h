// Checks on runs and results: each finding is a plain verdict and what to do about it. The window and the report do not list
// them: core/assess.h turns them into answers and marks. The run file and LibreMaterials use the list.
// Stop findings block a result: the program shows no number while one stands.
// The thresholds are settings (TgaSettings, DscSettings) or stated here with the reason for each.
#pragma once

#include "core/dsc.h"
#include "core/tga.h"

namespace thermal {

struct Finding {
    enum Level { Note, Warning, Stop } level = Note;
    QString text;     // what is wrong, in one or two sentences
    QString advice;   // what to do
    QString topic;    // what it is about ("blank", "drift", ...): core/assess.h places it by this
};

using Findings = QVector<Finding>;
bool blocks(const Findings &f);
QString levelName(Finding::Level l);

// heating rate: a heating or cooling segment counts as not constant when more than 5 % of its points deviate from
// its mean rate by more than 10 % (local rate over about one minute)
constexpr double kRateTolerance = 0.10;
// a step whose DTG peak is less than this many times the DTG noise (one standard deviation) may be noise
constexpr double kMinPeakToNoise = 10;
// a loss after a change from inert gas to air is read as carbon only above this. The buoyancy of a 0.1 cm³ crucible
// changes by about 1 µg from N2 to air at 700 °C; the change of gas flow can shift the reading by several µg more.
constexpr double kGasChangeMg = 0.02;
constexpr double kGasChangePct = 1;      // used when the mass in mg is not known (0.02 mg of a 2 mg sample)
// a loss at the start of a hold that also lies in the ramp's last points is mentioned above this
constexpr double kEarlyLossPct = 0.1;
// below this, organic matter may be left after the inert ramp, not only carbon
constexpr double kOrganicsGoneC = 500;

// The local heating rate (K/min, over about one minute) at each point of segment k; NaN near its ends. Empty: no time, a hold or too short.
QVector<double> localRates(const Run &run, int k);

// The run itself: sample mass, temperature programme, atmosphere stated.
Findings checkRun(const Run &run, double minSampleMg);

// A TGA result: blank/buoyancy correction stated, drift before the first step, overlapping steps, DTG noise, what a loss in air after an inert ramp means.
Findings checkTga(const Run &run, const TgaResult &r, const TgaSettings &s);

// DSC peaks and glass transitions: sign convention stated, enthalpy computable.
Findings checkDsc(const Run &run, const QVector<DscPeak> &peaks, const QVector<GlassTransition> &glass, const DscSettings &s);

}  // namespace thermal
