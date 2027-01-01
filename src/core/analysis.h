#pragma once
// One run's whole analysis: TGA steps, DSC peaks and glass transitions, and the checks, from one set of settings.
#include "core/assess.h"

namespace thermal {

struct Settings {
    TgaSettings tga;
    DscSettings dsc;
    bool autoPeaks = true;        // DSC peak windows suggested from the data (otherwise peakWindows as given)
    QVector<Window> peakWindows;
    QVector<Window> glassWindows;
    CrystallinitySettings crystal;   // DSC: the polymer's crystallinity (off while no polymer is chosen)
};

struct Analysis {
    TgaResult tga;
    QVector<DscPeak> peaks;
    QVector<GlassTransition> glass;
    Crystallinity crystal;
    Findings findings;
    Assessment assessment;   // what the window and the report show: answers, marks at the numbers, Details
};

// Analyses the run. With autoPeaks the suggested windows are written into settings->peakWindows.
// The DSC sign convention follows the file when it states one and `followFile` is set: do that once, when a run
// is opened; afterwards pass false so the user's Exo up / Exo down choice stays (the mismatch is then a Warning).
Analysis analyse(const Run &run, Settings *settings, bool followFile = true);

// The results as plain text (CLI, File ▸ Save report).
QString reportText(const Run &run, const Settings &settings, const Analysis &a);

}  // namespace thermal
