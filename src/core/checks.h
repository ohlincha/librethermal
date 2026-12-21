// Checks on runs and results: each finding is a plain verdict and what to do about it.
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
};

using Findings = QVector<Finding>;
bool blocks(const Findings &f);
QString levelName(Finding::Level l);

// heating rate: a heating or cooling segment counts as not constant when more than 5 % of its points deviate from
// its mean rate by more than 10 % (local rate over about one minute)
constexpr double kRateTolerance = 0.10;
// a step whose DTG peak is less than this many times the DTG noise (one standard deviation) may be noise
constexpr double kMinPeakToNoise = 10;

// The run itself: sample mass, temperature programme, atmosphere stated.
Findings checkRun(const Run &run, double minSampleMg);

// A TGA result: blank/buoyancy correction stated, drift before the first step, overlapping steps, DTG noise.
Findings checkTga(const Run &run, const TgaResult &r, const TgaSettings &s);

// DSC peaks and glass transitions: sign convention stated, enthalpy computable.
Findings checkDsc(const Run &run, const QVector<DscPeak> &peaks, const QVector<GlassTransition> &glass, const DscSettings &s);

}  // namespace thermal
