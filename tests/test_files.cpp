// Reading and writing of measurement files: synthetic exports (calcium oxalate monohydrate, made-up numbers) in layouts
// that an instrument's software plausibly writes, and the round trip of our own run file.
#include "core/analysis.h"
#include "core/run.h"
#include "core/runfile.h"
#include "core/simulate.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QStringEncoder>
#include <cstdio>
#include <functional>

using namespace thermal;

namespace {
int failures = 0;
void check(bool ok, const char *what, double a = NAN, double b = NAN) {
    if (!ok) {
        std::printf("FAIL %s (%g vs %g)\n", what, a, b);
        ++failures;
    }
}
void near(double a, double b, double tol, const char *what) { check(std::abs(a - b) <= tol, what, a, b); }

double logistic(double T, double c, double w) { return 1 / (1 + std::exp(-(T - c) / w)); }

// calcium oxalate monohydrate, 10 mg, 10 K/min from 30 °C: water, CO, CO2 (12.33, 19.17, 30.12 % of the start)
double oxalateMg(double T) {
    return 10 * (1 - 0.1233 * logistic(T, 180, 8) - 0.1917 * logistic(T, 500, 10) - 0.3012 * logistic(T, 720, 12));
}
constexpr int kPoints = 870;   // 30 to 900 °C, one point per 6 s
double tempAt(int i) { return 30 + i; }
double minutesAt(int i) { return i / 10.0; }

QByteArray num(double v, int prec) { return QByteArray::number(v, 'f', prec); }

// A value missing in some rows (an empty cell, "NaN") and short numeric records. In a table with a separator, a row
// with every cell there whose gaps lie only in columns not used (a derivative) is read and stays in its block (0.2.1);
// a row without a used value, a short record and any gap in a whitespace table end a block and are left out, as in 0.1.9.
QByteArray csvOxalate(const QByteArray &header, std::function<QByteArray(int)> row) {
    QByteArray f = header + "\n";
    for (int i = 0; i < kPoints; ++i) f += row(i) + "\n";
    return f;
}
QByteArray oxalateRow(int i, const char *sep = ",") {
    return num(minutesAt(i), 2) + sep + num(tempAt(i), 2) + sep + num(oxalateMg(tempAt(i)), 5);
}

void testMissingValues() {
    {   // comma-separated; the derivative is empty in two rows and NaN in one, the temperature is missing in one
        QByteArray f = "Time (min),Temperature (°C),Weight (mg),Deriv. Weight (%/°C)\n";
        for (int i = 0; i < kPoints; ++i) {
            const QByteArray t = num(minutesAt(i), 2), T = i == 500 ? QByteArray() : num(tempAt(i), 2), m = num(oxalateMg(tempAt(i)), 5);
            const QByteArray d = i == 200 || i == 400 ? QByteArray() : i == 300 ? QByteArray("NaN") : QByteArray("0.01");
            f += t + "," + T + "," + m + "," + d + "\n";
        }
        Run r;
        QString err;
        check(readTextData(f, "gaps", &r, &err), "csv with gaps read");
        check(r.size() == kPoints - 1, "csv with gaps: only the row without a temperature left out", r.size(), kPoints - 1);
        check(r.segments.size() == 2, "csv with gaps: only that row ends a block", r.segments.size());
        check(r.notes.join(" ").contains("3 rows with an empty or NaN cell"), "csv with gaps: a note for the rows read");
    }
    {   // whitespace-separated: a missing value shortens the row; left out, ends the block
        QByteArray f = "Time (min)  Temperature (°C)  Weight (mg)\n";
        for (int i = 0; i < kPoints; ++i)
            f += num(minutesAt(i), 2) + "  " + (i == 300 ? QByteArray() : num(tempAt(i), 2)) + "  " + num(oxalateMg(tempAt(i)), 5) + "\n";
        Run r;
        QString err;
        check(readTextData(f, "ws", &r, &err), "whitespace with a gap read");
        check(r.size() == kPoints - 1, "whitespace: the short row left out", r.size(), kPoints - 1);
        check(r.segments.size() == 2, "whitespace: the short row ends a block", r.segments.size());
    }
    {   // the derivative is not defined at the first point: that row is data, not the header
        const QByteArray f = csvOxalate("Time (min),Temperature (°C),Weight (mg),DTG (%/min)",
                                        [](int i) { return oxalateRow(i) + (i == 0 ? ",NaN" : ",-0.1"); });
        Run r;
        QString err;
        check(readTextData(f, "first", &r, &err) && r.size() == kPoints, "first row with NaN: read", r.size());
        check(r.segments.size() == 1 && std::abs(r.temp.first() - 30) < 1e-9, "first row with NaN: one segment from 30 °C");
    }
    {   // the derivative column is never filled: no rows of numbers
        const QByteArray f = csvOxalate("Time (min),Temperature (°C),Weight (mg),DTG (%/min)", [](int i) { return oxalateRow(i) + ",NaN"; });
        Run r;
        QString err;
        check(readTextData(f, "allnan", &r, &err) && r.size() == kPoints && r.segments.size() == 1, "NaN in every row: read, the column left out", r.size());
    }
    {   // the same column empty in every row: the rows have three cells, the header four
        const QByteArray f = csvOxalate("Time (min),Temperature (°C),Weight (mg),DTG (%/min)", [](int i) { return oxalateRow(i) + ","; });
        Run r;
        QString err;
        check(readTextData(f, "allempty", &r, &err) && r.size() == kPoints, "empty column in every row: read", r.size());
        check(r.segments.size() == 1 && r.hasMass(), "empty column in every row: one segment with the mass");
        check(r.notes.join(" ").contains("is empty"), "empty column in every row: a note");
    }
    {   // tab-separated, an empty column between time and temperature
        const QByteArray f = csvOxalate("Time (min)\tAux\tTemperature (°C)\tWeight (mg)", [](int i) {
            return num(minutesAt(i), 2) + "\t\t" + num(tempAt(i), 2) + "\t" + num(oxalateMg(tempAt(i)), 5);
        });
        Run r;
        QString err;
        check(readTextData(f, "tabgap", &r, &err) && r.size() == kPoints && r.hasMass(), "empty tab column: read, the column left out", r.size());
    }
    {   // two columns: the mass missing in one row ("NaN") and empty in another ("50,")
        const QByteArray f = csvOxalate("Temperature (°C),Weight (mg)", [](int i) {
            const QByteArray m = i == 300 ? QByteArray("NaN") : i == 500 ? QByteArray() : num(oxalateMg(tempAt(i)), 5);
            return num(tempAt(i), 2) + "," + m;
        });
        Run r;
        QString err;
        check(readTextData(f, "two", &r, &err), "two columns with gaps: read");
        check(r.size() == kPoints - 2, "two columns: the two rows left out", r.size(), kPoints - 2);
        check(r.segments.size() == 3, "two columns: each gap ends a block", r.segments.size());
    }
    for (const char *record : {"2,300\n", "2,300,\n"}) {   // a short numeric record between two blocks, padded or not
        QByteArray f = "Time (min),Temperature (°C),Weight (mg)\n";
        for (int i = 0; i < 300; ++i) f += oxalateRow(i) + "\n";
        f += record;
        for (int i = 0; i < 300; ++i) f += num(30 + minutesAt(i), 2) + "," + num(tempAt(300 + i), 2) + "," + num(oxalateMg(tempAt(300 + i)), 5) + "\n";
        Run r;
        QString err;
        check(readTextData(f, "record", &r, &err), "block record: read");
        check(r.size() == 600, "block record: the record is no point", r.size(), 600);
        check(r.segments.size() == 2, "block record: two segments", r.segments.size());
    }
    {   // codex 0.2.1 review cases, each a short table of 30 rows
        auto table = [](const QByteArray &head, std::function<QByteArray(int)> row, int n = 30) {
            QByteArray f = head + "\n";
            for (int i = 0; i < n; ++i) f += row(i) + "\n";
            return f;
        };
        Run r;
        QString err;
        // 1: an empty segment cell in most rows but filled later: no widening past a filled cell, no NaN segment
        QByteArray f = table("Time (min),Temperature (°C),Weight (mg),Segment",
                             [](int i) { return num(i, 0) + "," + num(30 + i, 0) + ",10" + (i < 20 ? QByteArray(",") : QByteArray(",1")); });
        check(readTextData(f, "seg", &r, &err) && r.size() == 10, "review 1: the rows with a segment read, those without left out", r.size());
        // 3: a segment column and a missing temperature: two segments, not one
        f = table("Time (min),Temperature (°C),Weight (mg),Segment",
                  [](int i) { return num(i, 0) + "," + (i == 15 ? QByteArray() : num(30 + i, 0)) + ",10,1"; });
        check(readTextData(f, "segblock", &r, &err) && r.size() == 29 && r.segments.size() == 2, "review 3: the gap still ends a block", r.segments.size());
        // 4: five rows, the first with a NaN derivative
        f = table("Time (min),Temperature (°C),Weight (mg),DTG (%/min)",
                  [](int i) { return num(i, 0) + "," + num(30 + i, 0) + ",10," + (i == 0 ? "NaN" : "-0.1"); }, 5);
        check(readTextData(f, "five", &r, &err) && r.size() == 5, "review 4: five rows, one with a gap, read", r.size());
        // 5: a first row without a mass right under the header
        f = table("Temperature (°C),Weight (mg)", [](int i) { return num(29 + i, 0) + (i == 0 ? QByteArray(",") : QByteArray(",10")); });
        check(readTextData(f, "lead", &r, &err) && r.size() == 29, "review 5: header found, the first row left out", r.size());
        // 7: a units row with an empty unit last
        f = table("Time,Temperature,Weight,Segment\nmin,°C,mg,", [](int i) { return num(i, 0) + "," + num(30 + i, 0) + ",10,1"; });
        check(readTextData(f, "units", &r, &err) && r.size() == 30 && r.hasMass(), "review 7: units row with an empty unit", r.size());
        // 8: a mass change without the sample mass beside a heat flow: the gap in the change drops no DSC point
        f = table("Time (min),Temperature (°C),Mass Change (mg),Heat Flow (mW)",
                  [](int i) { return num(i, 0) + "," + num(30 + i, 0) + "," + (i == 2 ? QByteArray() : num(-0.1 * i, 1)) + "," + num(i, 0); });
        check(readTextData(f, "dsc", &r, &err) && r.size() == 30 && !r.hasMass() && r.segments.size() == 1, "review 8: all DSC points kept", r.size());
    }
    {   // numeric metadata with empty cells above the header: not data, the header is still found
        QByteArray f = "Instrument,TGA\n1,,,\n2,,,\nTime (min),Temperature (°C),Weight (mg),DTG (%/min)\n";
        for (int i = 0; i < kPoints; ++i) f += oxalateRow(i) + ",-0.1\n";
        Run r;
        QString err;
        check(readTextData(f, "meta", &r, &err) && r.size() == kPoints && r.segments.size() == 1, "metadata with gaps: read", r.size());
    }
    {   // a block record padded to every cell ("2,300,,"): no mass, so no point, and it still ends the block
        QByteArray f = "Time (min),Temperature (°C),Weight (mg),DTG (%/min)\n";
        for (int i = 0; i < 300; ++i) f += oxalateRow(i) + ",-0.1\n";
        f += "2,300,,\n";
        for (int i = 300; i < 600; ++i) f += oxalateRow(i) + ",-0.1\n";
        Run r;
        QString err;
        check(readTextData(f, "record4b", &r, &err) && r.size() == 600 && r.segments.size() == 2, "fully padded record: no point, two segments", r.size());
    }
    {   // the mass column empty in every row and no heat flow: refused, not read as zeros
        const QByteArray f = csvOxalate("Time (min),Temperature (°C),Weight (mg)",
                                        [](int i) { return num(minutesAt(i), 2) + "," + num(tempAt(i), 2) + ","; });
        Run r;
        QString err;
        check(!readTextData(f, "nomass", &r, &err), "mass column empty: refused");
    }
    {   // a padded record with an optional derivative column: no point either
        QByteArray f = "Time (min),Temperature (°C),Weight (mg),DTG (%/min)\n";
        for (int i = 0; i < 300; ++i) f += oxalateRow(i) + ",-0.1\n";
        f += "2,3,\n";
        for (int i = 300; i < 600; ++i) f += oxalateRow(i) + ",-0.1\n";
        Run r;
        QString err;
        check(readTextData(f, "record4", &r, &err), "padded record: read");
        check(r.size() == 600, "padded record: no point", r.size(), 600);
        check(r.segments.size() == 2, "padded record: two segments", r.segments.size());
        if (r.size() == 600) near(r.temp[300], tempAt(300), 1e-9, "padded record: points after it in place");
    }
    {   // numeric records with empty cells above the header are no table
        const QByteArray f = "Sample batch\n1,,\n2,,\n" + csvOxalate("Time (min),Temperature (°C),Weight (mg)", [](int i) { return oxalateRow(i); });
        Run r;
        QString err;
        check(readTextData(f, "meta", &r, &err), "numeric metadata: read");
        check(r.size() == kPoints, "numeric metadata: all points", r.size(), kPoints);
    }
    {   // mass loss in %: a last row without temperature is no row and does not decide the sign
        const QByteArray f = csvOxalate("Time (min),Temperature (°C),Mass Loss (%)", [](int i) {
            return num(minutesAt(i), 2) + "," + num(tempAt(i), 2) + "," + num(-(100 - oxalateMg(tempAt(i)) * 10), 4);
        }) + num(minutesAt(kPoints), 2) + ",,0\n";
        Run r;
        QString err;
        check(readTextData(f, "loss", &r, &err), "signed loss: read");
        check(r.size() == kPoints, "signed loss: the row without temperature left out", r.size(), kPoints);
        if (r.size() == kPoints) near(r.mass.last(), oxalateMg(tempAt(kPoints - 1)) * 10, 1e-3, "signed loss: mass = 100 % + change");
    }
}

// columns: a duration beside the time (unit "hr", "min."), is not the time
void testColumns() {
    for (const char *hold : {"Hold Duration (hr)", "Hold Duration (min.)"}) {
        const QByteArray f = csvOxalate(QByteArray(hold) + ",Time (s),Temperature (°C),Weight (mg)", [](int i) {
            return "5," + num(minutesAt(i) * 60, 1) + "," + num(tempAt(i), 2) + "," + num(oxalateMg(tempAt(i)), 5);
        });
        Run r;
        QString err;
        check(readTextData(f, "hold", &r, &err), hold);
        check(r.size() == kPoints && r.time.size() == kPoints, "hold duration: all points with time", r.time.size(), kPoints);
        if (r.time.size() == kPoints) near(r.time[100], minutesAt(100) * 60, 1e-6, hold);
    }
    // columns beside the sample temperature, as 0.1.9 read them: an ambient °F/kelvin column, a qualifier "(min.)" before the
    // mass unit, "Differential" in a temperature name, an underscore before DeltaT
    struct Case { const char *header; const char *what; };
    for (const Case &c : {Case{"Ambient (°F),Temperature (°C),Weight (mg)", "ambient °F is not the temperature"},
                          Case{"Ambient (Kelvin),Temperature (°C),Weight (mg)", "ambient kelvin is not the temperature"},
                          Case{"Sample_DeltaT (°C),Temperature (°C),Weight (mg)", "Sample_DeltaT is not the temperature"}}) {
        const QByteArray f = csvOxalate(c.header, [](int i) { return "68," + num(tempAt(i), 2) + "," + num(oxalateMg(tempAt(i)), 5); });
        Run r;
        QString err;
        check(readTextData(f, "aux", &r, &err), c.what);
        check(r.size() == kPoints, c.what, r.size(), kPoints);
        if (r.size() == kPoints) near(r.temp[100], tempAt(100), 1e-9, c.what);
    }
    {
        const QByteArray f = csvOxalate("Temperature (Differential Scanning Calorimetry) (°C),Weight (mg)",
                                        [](int i) { return num(tempAt(i), 2) + "," + num(oxalateMg(tempAt(i)), 5); });
        Run r;
        QString err;
        check(readTextData(f, "dsc", &r, &err) && r.size() == kPoints, "\"Differential\" in the temperature name: read", r.size(), kPoints);
        if (r.size() == kPoints) near(r.temp[100], tempAt(100), 1e-9, "Differential: temperature");
    }
    {   // brackets 0.1.9 did not know as units leave the column to its name: "(c.)", "(kelvin.)", a weight difference in °F
        for (const char *h : {"Temperature (°C),Weight (c.)", "Temperature (°C),Weight (kelvin.)", "Temperature (°C),Weight Difference (°F)"}) {
            const QByteArray f = csvOxalate(h, [](int i) { return num(tempAt(i), 2) + "," + num(oxalateMg(tempAt(i)), 5); });
            Run r;
            QString err;
            check(readTextData(f, "odd", &r, &err) && r.mass.size() == kPoints, h, r.mass.size(), kPoints);
            if (r.size() == kPoints) near(r.temp[100], tempAt(100), 1e-9, h);
        }
        // a difference with a written-out time unit is still not the temperature
        const QByteArray f = csvOxalate("Temperature (Difference) (min.),Temperature (°C),Weight (mg)",
                                        [](int i) { return "0.1," + num(tempAt(i), 2) + "," + num(oxalateMg(tempAt(i)), 5); });
        Run r;
        QString err;
        check(readTextData(f, "diffmin", &r, &err) && r.size() == kPoints, "difference (min.): read", r.size(), kPoints);
        if (r.size() == kPoints) near(r.temp[100], tempAt(100), 1e-9, "difference (min.) is not the temperature");
    }
    {   // a DTA signal named "Temperature Difference" in µV stays the signal; a mass column whose only bracket is "(min.)"
        const QByteArray f = csvOxalate("Temperature (°C),Temperature Difference (uV)",
                                        [](int i) { return num(tempAt(i), 2) + "," + num(0.1 * i, 2); });
        Run r;
        QString err;
        check(readTextData(f, "dta", &r, &err) && r.heatFlow.size() == kPoints, "DTA signal in uV kept", r.heatFlow.size(), kPoints);
        const QByteArray g = csvOxalate("Temperature (°C),Weight (min.)",
                                        [](int i) { return num(tempAt(i), 2) + "," + num(oxalateMg(tempAt(i)), 5); });
        Run q;
        check(readTextData(g, "wmin", &q, &err) && q.mass.size() == kPoints, "Weight (min.): the mass by its name", q.mass.size(), kPoints);
    }
    {
        const QByteArray f = csvOxalate("Temperature (°C),Weight (min.) (mg)",
                                        [](int i) { return num(tempAt(i), 2) + "," + num(oxalateMg(tempAt(i)), 5); });
        Run r;
        QString err;
        check(readTextData(f, "minq", &r, &err) && r.size() == kPoints, "\"(min.)\" before the mass unit: read", r.size(), kPoints);
        if (r.mass.size() == kPoints) near(r.mass[0], oxalateMg(tempAt(0)), 1e-4, "(min.) (mg): mass in mg");
    }
}

// files that begin like a TA Q series text export are ordinary tables; a real such export is not read (as 0.1.9)
void testNotTaText() {
    const QByteArray table = csvOxalate("Time (min),Temperature (°C),Weight (mg)", [](int i) { return oxalateRow(i); });
    for (const QByteArray pre : {QByteArray("EXPORT\nVERSION 1.0\nStartOfData\n"),
                                 QByteArray("EXPORT\nVERSION 1.0\nNsig 3\nSig1 Time (min)\nSig2 Temperature (°C)\nSig3 Weight (mg)\nStartOfData\n")}) {
        Run r;
        QString err;
        check(readTextData(pre + table, "export", &r, &err), "begins like a TA text export: read as a table");
        check(r.size() == kPoints, "begins like a TA text export: all points", r.size(), kPoints);
    }
}
void testEncodings() {
    const QString text = QString::fromUtf8(csvOxalate("Time (min)\tTemperature (°C)\tWeight (mg)", [](int i) {
        return num(minutesAt(i), 2) + "\t" + num(tempAt(i), 2) + "\t" + num(oxalateMg(tempAt(i)), 5);
    }));
    for (auto enc : {QStringConverter::Utf16LE, QStringConverter::Utf16BE}) {
        QStringEncoder e(enc);   // no byte order mark
        const QByteArray bytes = e(text);
        Run r;
        QString err;
        check(readTextData(bytes, "u16", &r, &err) && r.size() == kPoints, "UTF-16 without a byte order mark", r.size(), kPoints);
        if (r.size() == kPoints) near(r.temp[100], tempAt(100), 1e-9, "UTF-16 temperature");
        QStringEncoder e2(enc);
        Run r2;
        check(readTextData(e2(QStringLiteral("Sample: \u0100\n") + text), "u16x", &r2, &err) && r2.size() == kPoints,
              "UTF-16 without a byte order mark, a character beyond U+00FF", r2.size(), kPoints);
        QStringEncoder b(enc, QStringConverter::Flag::WriteBom);
        check(readTextData(b(text), "u16bom", &r, &err) && r.size() == kPoints, "UTF-16 with a byte order mark");
    }
}

// units written out in other ways
void testUnits() {
    struct Case {
        const char *time, *temp;
        double timeFactor;        // s per unit
        double t0, tScale;        // °C = (value - t0) * tScale
    };
    const Case cases[] = {{"Time (mins)", "Temperature (°C)", 60, 0, 1},
                          {"Time (hr)", "Temperature (°C)", 3600, 0, 1},
                          {"Time (sec)", "Temperature (°F)", 1, 32, 1 / 1.8},
                          {"Time (min)", "Temperature (Kelvin)", 60, 273.15, 1}};
    for (const Case &c : cases) {
        const QByteArray f = csvOxalate(QByteArray(c.time) + "," + c.temp + ",Weight (mg)", [&](int i) {
            const double T = tempAt(i) / c.tScale + c.t0;
            return num(minutesAt(i) * 60 / c.timeFactor, 6) + "," + num(T, 4) + "," + num(oxalateMg(tempAt(i)), 5);
        });
        Run r;
        QString err;
        check(readTextData(f, "units", &r, &err), c.temp);
        check(r.size() == kPoints && r.time.size() == kPoints, "units: all points with their time", r.time.size(), kPoints);
        if (r.size() != kPoints || r.time.size() != kPoints) continue;
        near(r.time[100], minutesAt(100) * 60, 1e-2, c.time);
        near(r.temp[100], tempAt(100), 1e-2, c.temp);
        const int h = mainHeating(r);
        check(h >= 0, "units: a heating found");
        if (h >= 0) near(r.segments[h].rate, 10, 0.05, "heating rate in K/min");
    }
}

// a temperature difference (SDT) is not the temperature
void testTemperatureDifference() {
    for (const char *dt : {"Temperature Difference (°C)", "Temperature Difference (°C/mg)", "Temperature (Difference) (°C)",
                           "DeltaT (°C)", "Delta T (°C)", "ΔT (°C)"}) {
        const QByteArray f = csvOxalate(QByteArray("Time (min),") + dt + ",Temperature (°C),Weight (mg)", [](int i) {
            return num(minutesAt(i), 2) + ",0.05," + num(tempAt(i), 2) + "," + num(oxalateMg(tempAt(i)), 5);
        });
        Run r;
        QString err;
        check(readTextData(f, "sdt", &r, &err), "SDT export read");
        check(r.size() == kPoints, "SDT: all points", r.size(), kPoints);
        if (r.size() == kPoints) near(r.temp[100], tempAt(100), 1e-9, dt);
    }
}

// the text export of the TA Instruments Q series software (header, StartOfData, tab-separated rows with marker rows):
// read since 0.2.1 (synthetic, laid out as the Q500 export published with pyTGA)
QByteArray taText(bool wide) {
    QStringList l{"CLOSED", "VERSION\t2.0", "Language\tEnglish", "Instrument\tTGA Q500 V0.0 Build 0", "Module\tTGA",
                  "Sample\tcalcium oxalate monohydrate", "Size\t10.0000\tmg", "Xcomment\tGas1: Nitrogen", "Xcomment\tGas2: Air",
                  "Controls\tGas 2  Event Off  Sampling 0.5", "OrgMethod\t1: Select gas 1", "OrgMethod\t2: Ramp 10.00 °C/min to 900.00 °C",
                  "Nsig\t4", "Sig1\tTime (min)", "Sig2\tTemperature (°C)", "Sig3\tWeight (mg)", "Sig4\tSample Purge Flow (mL/min)",
                  "StartOfData", "-3\t1\t0\t0"};
    for (int i = 0; i < kPoints; ++i)
        l << QStringLiteral("%1\t%2\t%3\t60.00").arg(minutesAt(i), 0, 'f', 4).arg(tempAt(i), 0, 'f', 3).arg(oxalateMg(tempAt(i)), 0, 'f', 5);
    l << "-1\t900\t0\t0";
    const QString s = l.join(QStringLiteral("\r\n")) + QStringLiteral("\r\n");
    if (!wide) return s.toLatin1();
    QStringEncoder e(QStringConverter::Utf16LE, QStringConverter::Flag::WriteBom);
    return e(s);
}

bool readBytes(const QByteArray &bytes, Run *r, QString *err) {
    const QString path = QDir::temp().filePath(QStringLiteral("librethermal-test-ta.txt"));
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(bytes);
    f.close();
    const bool ok = readText(path, r, err);
    QFile::remove(path);
    return ok;
}

void testTaTextExport() {
    for (bool wide : {true, false}) {
        Run r;
        QString err;
        check(readBytes(taText(wide), &r, &err), "TA text export: read");
        check(r.size() == kPoints && r.format.contains("text export"), "TA text export: every point, the markers left out", r.size(), kPoints);
        if (r.size() != kPoints) continue;
        near(r.time[10], 60 * minutesAt(10), 1e-6, "TA text export: time in s");
        near(r.mass[500], oxalateMg(tempAt(500)), 1e-4, "TA text export: mass");
        near(r.sampleMass, 10, 1e-9, "TA text export: Size");
        check(r.purgeGas == QStringLiteral("Nitrogen") && r.segments.first().atmosphere == Atmosphere::Inert, "TA text export: gas 1, nitrogen");
        check(r.notes.join(" ").contains("2 rows that mark an event"), "TA text export: note on the marker rows");
        check(r.sample == QStringLiteral("calcium oxalate monohydrate"), "TA text export: sample name");
    }
    auto changed = [](const QString &from, const QString &to) {
        QByteArray b = taText(false);
        return b.replace(from.toLatin1(), to.toLatin1());
    };
    Run r;
    QString err;
    check(!readBytes(changed("CLOSED", "OPEN"), &r, &err) && err.contains("not closed"), "TA text export: an open file refused");
    check(!readBytes(changed("VERSION\t2.0", "VERSION\t9.0"), &r, &err) && err.contains("version"), "TA text export: another version refused");
    check(!readBytes(changed("\t60.00\r\n", "\r\n"), &r, &err) && err.contains("values"), "TA text export: rows too short refused");
    check(!readBytes(changed("Sig4\tSample Purge Flow (mL/min)\r\n", ""), &r, &err), "TA text export: a signal not named refused");
    check(readBytes(changed("\r\n", "\r"), &r, &err) && r.size() == kPoints, "TA text export: CR line ends", r.size());
    check(!readBytes(changed("StartOfData\r\n", "StartOfData\r\nTime (min)\tTemperature (°C)\tWeight (mg)\tFlow\r\n").replace("CLOSED", "OPEN").replace("\r\n", "\r"), &r, &err),
          "TA text export: an open file with CR line ends still refused");
    check(!readBytes(changed("StartOfData\r\n", "StartOfData\r\nTime (min)\tTemperature (°C)\tWeight (mg)\tFlow\r\n").replace("CLOSED", "OPEN"), &r, &err),
          "TA text export: an open file with a column header still refused");
    check(!readBytes(changed("\t60.00\r\n", "\t\t60.00\r\n"), &r, &err), "TA text export: an empty cell refused");
    {   // whitespace table whose rows have an empty tab column: read as before (3 columns under a space header)
        QByteArray w = "Time Temperature Weight\n";
        for (int i = 0; i < 30; ++i) w += num(i, 0) + "\t\t" + num(30 + i, 0) + "\t10\n";
        check(readTextData(w, "wstab", &r, &err) && r.size() == 30, "whitespace table with empty tab cells: read", r.size());
    }
    {   // agy 0.2.1 cases
        QByteArray a = "Time (min),Temp (°C),Mass (mg),DTG\n";
        for (int i = 0; i < 5; ++i) a += num(i, 0) + "," + num(25 + i, 0) + ",10,NaN\n";
        a += "# Segment 2\n";
        for (int i = 5; i < 11; ++i) a += num(i, 0) + "," + num(25 + i, 0) + ",10,NaN\n";
        check(readTextData(a, "blocks", &r, &err) && r.size() == 11 && r.segments.size() == 2, "agy 1: both blocks of gap rows", r.size());
        QByteArray b = "Time,Temp,Mass,DTG\nmin,°C,mg,\n";
        for (int i = 0; i < 5; ++i) b += num(i, 0) + "," + num(25 + i, 0) + ",10,\n";
        b += "5,30,10,0.5\n";
        check(readTextData(b, "unitsw", &r, &err) && r.size() == 6 && r.hasMass(), "agy 2: widened under a units row", r.size());
        QByteArray c = "1\t2\t\t3\nSample\tA\nTime\tDTG\tTemp (°C)\tMass (mg)\n";
        for (int i = 0; i < 5; ++i) c += num(i, 0) + "\t\t" + num(25 + i, 0) + "\t10\n";
        check(readTextData(c, "tabmeta", &r, &err) && r.size() == 5 && r.hasMass(), "agy 3: tab table under numeric metadata", r.size());
        QByteArray d = "Time,Temp (°C),Mass (mg),DTG\n0,25,10,NaN\n\n";
        for (int i = 1; i < 6; ++i) d += num(i, 0) + "," + num(25 + i, 0) + ",10,0.1\n";
        check(readTextData(d, "blankgap", &r, &err) && r.size() == 6, "agy 5: gap row above a blank line", r.size());
    }
    {   // numeric metadata above the header and units of a table of rows with gaps: not the table
        QByteArray m = "Time (min),Temperature (K),Weight (g),Aux\n0,300,1,NaN\nTime,Temperature,Weight,Aux\ns,°C,mg,\n";
        for (int i = 0; i < 30; ++i) m += num(i, 0) + "," + num(31 + i, 0) + ",10,NaN\n";
        check(readTextData(m, "metanan", &r, &err) && r.size() == 30 && std::abs(r.temp.first() - 31) < 1e-9 && std::abs(r.time[1] - 1) < 1e-9,
              "metadata line with NaN: not data, the real units used", r.size());
    }
}

// our own run file: what is read back is what was written
void testRoundTrip() {
    {   // a text export with its notes and a reference temperature
        const QByteArray f = "Sample mass: 10.00 mg\nAtmosphere: nitrogen\n" + csvOxalate("Time (min);Temperature (°C);Weight (%)", [](int i) {
            QByteArray s = num(minutesAt(i), 2) + ";" + num(tempAt(i), 2) + ";" + num(oxalateMg(tempAt(i)) * 10, 4);
            return s.replace('.', ',');
        });
        Run r;
        QString err;
        check(readTextData(f, "rt", &r, &err), "round trip: export read");
        Settings s;
        s.tga.refAtTemperature = true, s.tga.refTemp = 250;
        const Analysis a = analyse(r, &s);
        Run r2;
        Settings s2;
        check(runFromJson(runToJson(r, s, a), &r2, &s2, &err), "round trip: run file read");
        check(r2.temp == r.temp && r2.time == r.time && r2.mass == r.mass && r2.massPercent == r.massPercent, "round trip: data");
        check(r2.notes == r.notes && r2.sampleMass == r.sampleMass && r2.segments.size() == r.segments.size(), "round trip: notes, sample mass, segments");
        check(s2.tga.refAtTemperature && s2.tga.refTemp == 250, "round trip: reference temperature");
        const Analysis a2 = analyse(r2, &s2, false);
        check(a2.tga.steps.size() == a.tga.steps.size() && a.tga.steps.size() == 3, "round trip: three steps", a2.tga.steps.size());
        for (int k = 0; k < std::min(a.tga.steps.size(), a2.tga.steps.size()); ++k) {
            check(a2.tga.steps[k].lossPct == a.tga.steps[k].lossPct, "round trip: same loss");
            check(a2.tga.steps[k].onset == a.tga.steps[k].onset, "round trip: same onset");
        }
    }
    {   // DSC: the user's sign convention against the file's is kept
        Run r = simulateDsc();
        r.exoUp = Stated::Yes;
        Settings s;
        analyse(r, &s);
        s.dsc.exoUp = false;   // the user's choice
        s.autoPeaks = false;
        const Analysis a = analyse(r, &s, false);
        Run r2;
        Settings s2;
        QString err;
        check(runFromJson(runToJson(r, s, a), &r2, &s2, &err), "round trip: DSC read");
        check(!s2.dsc.exoUp && !s2.autoPeaks && s2.peakWindows.size() == s.peakWindows.size(), "round trip: exo down and peak windows kept");
        check(r2.heatFlow == r.heatFlow && r2.heatFlowPerGram == r.heatFlowPerGram, "round trip: heat flow");
    }
}

}  // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    testMissingValues();
    testColumns();
    testNotTaText();
    testEncodings();
    testUnits();
    testTemperatureDifference();
    testTaTextExport();
    testRoundTrip();
    if (failures) {
        std::printf("%d failures\n", failures);
        return 1;
    }
    std::printf("all tests passed\n");
    return 0;
}
