#pragma once
// A thermal analysis run (TGA, DSC or both at once) and the reader for text exports: columns found by their
// header words and units, comma / semicolon / tab / space separators, decimal point or comma, several segments.
#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>
#include <cmath>

namespace thermal {

enum class SegmentType { Heating, Cooling, Isothermal };
enum class Atmosphere { Unknown, Inert, Air };
enum class Stated { Unknown, Yes, No };   // something the file (or the user) states, or not

QString segmentTypeName(SegmentType t);
QString atmosphereName(Atmosphere a);
Atmosphere atmosphereFromName(const QString &s);

// A part of the temperature programme: points [begin, end) of the run.
struct Segment {
    int begin = 0, end = 0;
    SegmentType type = SegmentType::Heating;
    double rate = NAN;   // K/min from a straight line through temperature against time; NaN without time
    Atmosphere atmosphere = Atmosphere::Unknown;   // from the file or entered: a step's meaning depends on it
    double tStart = NAN, tEnd = NAN;               // °C at the first and last point
};

struct Run {
    QString path, name, format;
    QVector<double> time;       // s (empty when the file has no time column)
    QVector<double> temp;       // °C (sample temperature)
    QVector<double> mass;       // mg, or % when massPercent
    bool massPercent = false;
    QVector<double> heatFlow;   // mW, or W/g when heatFlowPerGram
    bool heatFlowPerGram = false;
    bool heatFlowArbitrary = false;   // µV, no unit or an unknown unit: not calibrated, no enthalpy
    QString heatFlowUnknownUnit;      // the file's heat-flow unit when it is not one we know (a Warning; no enthalpy)
    QVector<double> dtgFile;    // a derivative column as exported (not used for analysis; ours is recomputed)
    QString dtgUnit;
    QString sample, instrument, method, measured, purgeGas;   // as the file states them; empty when it does not
    double sampleMass = NAN;    // mg (from the header or entered)
    Stated blankCorrected = Stated::Unknown;   // blank crucible / buoyancy subtracted
    Stated exoUp = Stated::Unknown;            // DSC sign convention as the file states it
    QVector<Segment> segments;
    bool segmentsFromFile = false;   // their limits are the file's; otherwise found from the temperature, to about half a minute
    QStringList notes;          // what the reader assumed or dropped

    int size() const { return int(temp.size()); }
    bool hasMass() const { return !mass.isEmpty(); }
    bool hasHeatFlow() const { return !heatFlow.isEmpty(); }
    bool hasTime() const { return !time.isEmpty(); }
    QString kindName() const;   // "TGA", "DSC", "TGA + DSC"
};

// Reads a run by its content: a TA Instruments Q series (core/ta_qseries.h) or TRIOS (core/ta_trios.h, its Excel
// export core/ta_trios_xls.h) file or else a text export.
// readTextData: text only. Returns false with a reason when no temperature column with mass or heat flow is found.
bool readText(const QString &path, Run *run, QString *error);
bool readTextData(const QByteArray &bytes, const QString &name, Run *run, QString *error);

// Splits the run into segments: by a segment column when the file has one (segmentIds), otherwise where the
// temperature programme changes direction or holds. Keeps atmospheres already set where segments still match.
void detectSegments(Run *run, const QVector<int> &segmentIds = {});

// The run's point index range of the largest heating segment (TGA steps and DSC heating peaks are looked for there).
int mainHeating(const Run &r);

}  // namespace thermal
