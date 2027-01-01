// Synthetic tests: exports written in several layouts, simulated TGA and DSC runs with known steps and peaks.
#include "core/compose.h"
#include "core/noise.h"
#include "core/numeric.h"
#include "core/analysis.h"
#include "core/runfile.h"
#include "core/simulate.h"
#include "core/ta_qseries.h"
#include "core/ta_trios.h"
#include "core/ta_trios_xls.h"
#include "core/xls.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QtEndian>
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QVariant>
#include <cstdio>
#include <functional>
#include <random>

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
constexpr double kPi = 3.14159265358979323846;

bool hasFinding(const Findings &f, Finding::Level l, const char *word) {
    for (const Finding &x : f)
        if (x.level == l && x.text.contains(QLatin1String(word), Qt::CaseInsensitive)) return true;
    return false;
}

// a simple TGA programme: T(t) for t in s; mass in mg
struct Prog {
    QVector<double> t, T, m;
};
Prog tgaProgramme(double hold, double T0, double T1, double ratePerMin, std::function<double(double)> mass, double dt = 2) {
    Prog p;
    const double rate = ratePerMin / 60, total = hold + (T1 - T0) / rate;
    for (double t = 0; t <= total + 1e-9; t += dt) {
        const double T = t < hold ? T0 : T0 + (t - hold) * rate;
        p.t << t, p.T << T, p.m << mass(T);
    }
    return p;
}
double logistic(double T, double c, double w) { return 1 / (1 + std::exp(-(T - c) / w)); }

QByteArray loc(double v, int prec, bool comma) {
    QByteArray s = QByteArray::number(v, 'f', prec);
    if (comma) s.replace('.', ',');
    return s;
}

void testReaders() {
    const Prog p = tgaProgramme(120, 30, 600, 10, [](double T) { return 12.5 * (1 - 0.05 * logistic(T, 300, 10)); });
    {   // (a) comma-separated, English, metadata, minutes, a DTG column
        QByteArray f = "Sample: x\nSample mass: 12.5 mg\nAtmosphere: Nitrogen\nBuoyancy correction: applied\n\n"
                       "Time (min),Temperature (°C),Weight (mg),Deriv. Weight (%/°C)\n";
        for (int i = 0; i < p.t.size(); ++i)
            f += loc(p.t[i] / 60, 4, false) + "," + loc(p.T[i], 3, false) + "," + loc(p.m[i], 5, false) + ",0.0\n";
        Run r;
        QString err;
        check(readTextData(f, "a", &r, &err), "csv read");
        check(r.hasMass() && !r.massPercent && r.hasTime() && !r.dtgFile.isEmpty(), "csv columns");
        near(r.sampleMass, 12.5, 1e-9, "csv sample mass");
        near(r.time.last(), p.t.last(), 0.01, "csv minutes to s");
        near(r.temp[10], p.T[10], 1e-3, "csv temperature");
        check(r.blankCorrected == Stated::Yes, "csv blank stated");
        check(r.segments.size() == 2 && r.segments[0].type == SegmentType::Isothermal && r.segments[1].type == SegmentType::Heating,
              "csv segments iso + heating", r.segments.size());
        if (r.segments.size() == 2) {
            near(r.segments[1].rate, 10, 0.05, "csv heating rate");
            check(r.segments[1].atmosphere == Atmosphere::Inert, "csv atmosphere");
        }
    }
    {   // (b) semicolon, decimal comma, slash units, percent mass, heat flow, a segment column (heating, cooling)
        QByteArray f = "#FORMAT:;NETZSCH5\n#SAMPLE MASS /mg:;8,20\n#ATMOSPHERE:;synthetic air\n"
                       "##Temp./°C;Time/min;DSC/(mW/mg);Mass/%;Segment\n";
        for (int i = 0; i < 300; ++i) {
            const double T = 30 + i, t = i / 10.0;
            f += loc(T, 2, true) + ";" + loc(t, 3, true) + ";" + loc(-0.1, 4, true) + ";" + loc(100 - i * 0.001, 4, true) + ";1\n";
        }
        for (int i = 0; i < 200; ++i) {
            const double T = 329 - i, t = 30 + i / 10.0;
            f += loc(T, 2, true) + ";" + loc(t, 3, true) + ";" + loc(0.1, 4, true) + ";" + loc(99.7, 4, true) + ";2\n";
        }
        Run r;
        QString err;
        check(readTextData(f, "b", &r, &err), "semicolon read");
        near(r.sampleMass, 8.2, 1e-9, "semicolon sample mass");
        check(r.massPercent && r.heatFlowPerGram, "semicolon units");
        near(r.temp[1], 31, 1e-9, "decimal comma");
        near(r.mass[1], 99.999, 1e-9, "decimal comma mass");
        check(r.segments.size() == 2 && r.segments[1].type == SegmentType::Cooling, "segment column", r.segments.size());
        check(!r.segments.isEmpty() && r.segments[0].atmosphere == Atmosphere::Air, "semicolon atmosphere");
    }
    {   // (c) tab-separated, a units row, kelvin, seconds, sample and programme temperatures, a °C/min column
        QByteArray f = "Run information\tx\nTime\tProgram Temperature\tSample Temperature\tMass\tHeating rate\n"
                       "s\tK\tK\tmg\t°C/min\n";
        for (int i = 0; i < p.t.size(); ++i)
            f += loc(p.t[i], 1, false) + "\t" + loc(p.T[i] + 273.15 + 2, 3, false) + "\t" + loc(p.T[i] + 273.15, 3, false) + "\t" +
                 loc(p.m[i], 5, false) + "\t10\n";
        Run r;
        QString err;
        check(readTextData(f, "c", &r, &err), "tab read");
        near(r.temp[50], p.T[50], 1e-3, "kelvin to °C, sample temperature chosen");
        near(r.time[50], p.t[50], 1e-6, "seconds");
        check(r.hasMass() && !r.hasHeatFlow(), "tab columns");
    }
    {   // (d) whitespace, names apart by two spaces, DSC in W/g; heating, hold, cooling without a segment column
        QByteArray f = "Exo Up\nSample mass 5.1 mg\nTime (min)  Temperature (°C)  Heat Flow (W/g)\n";
        double t = 0;
        auto row = [&](double T) {
            f += loc(t / 60, 4, false) + "   " + loc(T, 3, false) + "   " + loc(-0.2, 4, false) + "\n";
            t += 1;
        };
        for (int i = 0; i < 900; ++i) row(25 + i / 6.0);   // 10 K/min to 175 °C
        for (int i = 0; i < 300; ++i) row(175);             // 5 min hold
        for (int i = 0; i < 900; ++i) row(175 - i / 6.0);
        Run r;
        QString err;
        check(readTextData(f, "d", &r, &err), "whitespace read");
        check(r.exoUp == Stated::Yes, "exo up stated");
        near(r.sampleMass, 5.1, 1e-9, "whitespace sample mass");
        check(r.heatFlowPerGram, "W/g");
        check(r.segments.size() == 3 && r.segments[0].type == SegmentType::Heating && r.segments[1].type == SegmentType::Isothermal &&
                  r.segments[2].type == SegmentType::Cooling,
              "heat / hold / cool split", r.segments.size());
        if (r.segments.size() == 3) near(r.segments[2].rate, -10, 0.1, "cooling rate");
    }
    {   // (e) two blocks with repeated headers (one per segment), mass change in %
        QByteArray f = "Temperature [°C];Time [s];Mass change [%]\n";
        for (int i = 0; i < 100; ++i) f += loc(30 + i, 1, false) + ";" + loc(i * 6, 0, false) + ";" + loc(-i * 0.01, 3, false) + "\n";
        f += "\nSegment 2\nTemperature [°C];Time [s];Mass change [%]\n";
        for (int i = 0; i < 100; ++i) f += loc(130, 1, false) + ";" + loc(600 + i * 6, 0, false) + ";-1.0\n";
        Run r;
        QString err;
        check(readTextData(f, "e", &r, &err), "blocks read");
        near(r.mass[0], 100, 1e-9, "mass change + 100 %");
        check(r.segments.size() == 2 && r.segments[1].type == SegmentType::Isothermal, "blocks as segments", r.segments.size());
    }
    {   // not a thermal export
        Run r;
        QString err;
        check(!readTextData("a,b\n1,2\n3,4\n5,6\n7,8\n9,10\n", "x", &r, &err), "unknown columns rejected");
    }
}

// two melting and two crystallisation peaks close together, on a sloping baseline
Run twoPeaks(unsigned seed = 1) {
    const double kPi = 3.14159265358979323846;
    const auto gauss = [&](double T, double c, double s) { return std::exp(-0.5 * (T - c) * (T - c) / (s * s)) / (s * std::sqrt(2 * kPi)); };
    Run r;
    r.name = QStringLiteral("Two peaks");
    r.format = QStringLiteral("simulated");
    r.sampleMass = 5.0;
    r.exoUp = Stated::Yes;
    r.blankCorrected = Stated::Yes;
    std::mt19937 rng(seed);
    const Normal noise{0, 0.002}, tNoise{0, 0.01};
    const double beta = 10.0 / 60, hold = 120, T0 = 25, T1 = 200;
    const double ramp = (T1 - T0) / beta;
    const QVector<SimPeak> melt = QVector<SimPeak>{{135, 60}, {165, 40}};
    const double meltSigma[] = {3.0, 2.5};
    const SimPeak cryst[] = {{110, 55}, {124, 36}};   // on cooling, exothermic
    const double crystSigma[] = {2.0, 1.8};
    for (double t = 0; t <= hold + 2 * ramp + 1e-9; t += 0.5) {
        double T, b;   // temperature, signed rate (K/s)
        if (t < hold) T = T0, b = 0;
        else if (t < hold + ramp) T = T0 + (t - hold) * beta, b = beta;
        else T = T1 - (t - hold - ramp) * beta, b = -beta;
        const double cp = 1.8 + 0.004 * (T - 25);   // J/(g K), smooth
        double endo = cp * b;                        // W/g, endothermic positive
        if (b > 0)
            for (int k = 0; k < 2; ++k) endo += melt[k].enthalpy * beta * gauss(T, melt[k].centre, meltSigma[k]);
        if (b < 0)
            for (int k = 0; k < 2; ++k) endo -= cryst[k].enthalpy * beta * gauss(T, cryst[k].centre, crystSigma[k]);
        r.time << t;
        r.temp << T + tNoise(rng);
        r.heatFlow << -endo * r.sampleMass + noise(rng);   // mW, exo up
    }
    r.notes << QStringLiteral("Simulated run: illustrative values, not measured data.");
    detectSegments(&r);
    for (Segment &g : r.segments) g.atmosphere = Atmosphere::Inert;
    return r;
}

void testTga() {
    Settings s;
    const Run air = simulateTga(Atmosphere::Air);
    Analysis a = analyse(air, &s);
    check(a.tga.ok, "tga ok");
    const QVector<SimStep> truth = simulatedTgaSteps(Atmosphere::Air);
    check(a.tga.steps.size() == truth.size(), "three steps in air", a.tga.steps.size(), truth.size());
    double left = 100;
    for (int k = 0; k < std::min(a.tga.steps.size(), truth.size()); ++k) {
        const Step &st = a.tga.steps[k];
        near(st.peakT, truth[k].centre, 3, "DTG peak temperature");
        near(st.lossPct, truth[k].lossPct, 0.015 * truth[k].lossPct, "mass loss (1.5 % of it: the logistic steps have long tails)");
        check(st.onset < st.peakT && st.peakT < st.endset, "onset < peak < endset", st.onset, st.endset);
        // a logistic step of width w: tangent onset at centre - 2w
        left -= truth[k].lossPct;
    }
    near(a.tga.residuePct, left, 0.05, "residue");
    if (a.tga.steps.size() >= 2) near(a.tga.steps[1].onset, 480 - 2 * 8, 3, "tangent onset");
    check(a.tga.window >= 5 && a.tga.window % 2 == 1, "odd SG window");
    check(!blocks(a.findings), "simulated TGA reportable");
    check(!hasFinding(a.findings, Finding::Warning, "blank"), "blank stated in simulation");
    const QString rep = reportText(air, s, a);
    check(rep.contains("Step 1") && rep.contains("Savitzky"), "report text");

    Settings si;
    const Analysis b = analyse(simulateTga(Atmosphere::Inert), &si);
    check(b.tga.steps.size() == 3, "three steps in inert gas", b.tga.steps.size());

    Settings sr;
    sr.tga.refAtTemperature = true, sr.tga.refTemp = 300;
    const Analysis c = analyse(air, &sr);
    if (c.tga.steps.size() == 3) near(c.tga.steps[1].lossPct, 19.17 / 0.8767, 0.33, "loss relative to the mass at 300 °C");

    // Savitzky–Golay derivative of a parabola is exact, also at the ends
    QVector<double> y;
    for (int i = 0; i < 50; ++i) y << 3 + 2 * i + 0.5 * i * i;
    const QVector<double> d = savitzkyGolay(y, 7, 2, 1);
    near(d[0], 2, 1e-9, "SG derivative at the start");
    near(d[25], 27, 1e-9, "SG derivative inside");
    near(d[49], 51, 1e-9, "SG derivative at the end");
}

Run dscPeakRun(double H, double c, double sigma, bool sloped) {
    Run r;
    r.sampleMass = 4;
    r.heatFlowPerGram = true;
    r.exoUp = Stated::No;   // endo up: the signal is endothermic positive
    const double beta = 10.0 / 60;
    for (double t = 0; t <= 1200; t += 0.5) {
        const double T = 50 + beta * t;
        const double base = sloped ? 0.1 + 0.002 * (T - 50) : 0.1;
        r.time << t, r.temp << T;
        r.heatFlow << base + H * beta * std::exp(-0.5 * (T - c) * (T - c) / (sigma * sigma)) / (sigma * std::sqrt(2 * kPi));
    }
    detectSegments(&r);
    return r;
}

void testDsc() {
    const Run r = dscPeakRun(80, 150, 4, true);
    DscSettings s;
    s.exoUp = false;
    const DscPeak p = analysePeak(r, Window{0, 120, 180}, s);
    check(p.ok && p.endothermic, "dsc peak found");
    near(p.enthalpy, 80, 0.8, "enthalpy, linear baseline (1 %)");
    near(p.peakT, 150, 0.3, "dsc peak temperature");
    near(p.onset, 150 - 2 * 4, 0.6, "dsc onset (Gaussian: centre - 2 sigma)");
    near(p.endset, 150 + 2 * 4, 0.6, "dsc endset");
    s.baseline = BaselineKind::Sigmoidal;
    const DscPeak q = analysePeak(r, Window{0, 120, 180}, s);
    near(q.enthalpy, 80, 1.6, "enthalpy, sigmoidal baseline (2 %)");
    // the same signal read as exo up: an exothermic peak of -80 J/g
    s.exoUp = true, s.baseline = BaselineKind::Linear;
    const DscPeak x = analysePeak(r, Window{0, 120, 180}, s);
    check(!x.endothermic, "exo up flips the sign");
    near(x.enthalpy, -80, 0.8, "exothermic enthalpy");

    // glass transition: a step of dCp = 0.3 J/(g K) at 100 °C on a sloped line
    Run g;
    g.heatFlowPerGram = true;
    g.exoUp = Stated::No;
    const double beta = 10.0 / 60;
    for (double t = 0; t <= 900; t += 0.5) {
        const double T = 30 + beta * t;
        g.time << t, g.temp << T, g.heatFlow << 0.05 + 0.0005 * T + 0.3 * beta * logistic(T, 100, 1.5);
    }
    detectSegments(&g);
    DscSettings gs;
    gs.exoUp = false;
    const GlassTransition tg = analyseGlass(g, Window{0, 70, 130}, gs);
    check(tg.ok, "glass transition found");
    near(tg.midpoint, 100, 0.5, "Tg midpoint");
    near(tg.deltaCp, 0.3, 0.015, "dCp (5 %)");
    check(tg.onset < tg.midpoint && tg.midpoint < tg.endset, "Tg onset < midpoint < endset");

    // two melting peaks on heating, found and integrated
    Settings ss;
    const Run sep = twoPeaks();
    const Analysis a = analyse(sep, &ss);
    QVector<DscPeak> heating;
    for (const DscPeak &pk : a.peaks)
        if (pk.ok && sep.segments[pk.window.segment].type == SegmentType::Heating) heating << pk;
    const QVector<SimPeak> truth = QVector<SimPeak>{{135, 60}, {165, 40}};
    check(heating.size() == truth.size(), "two melting peaks", heating.size());
    for (int k = 0; k < std::min(heating.size(), truth.size()); ++k) {
        near(heating[k].peakT, truth[k].centre, 1, "melting peak temperature");
        near(heating[k].enthalpy, truth[k].enthalpy, 0.05 * truth[k].enthalpy, "melting enthalpy (5 %)");
        check(heating[k].endothermic, "melting is endothermic");
    }
    check(ss.dsc.exoUp, "exo up taken from the file");

    // the program's simulated run: indium and tin
    Settings st;
    const Run metals = simulateDsc();
    QVector<DscPeak> melted;
    for (const DscPeak &pk : analyse(metals, &st).peaks)
        if (pk.ok && metals.segments[pk.window.segment].type == SegmentType::Heating) melted << pk;
    const QVector<SimPeak> standards = simulatedDscHeatingPeaks();
    check(melted.size() == 2, "indium and tin melt", melted.size());
    for (int k = 0; k < std::min(melted.size(), standards.size()); ++k) near(melted[k].peakT, standards[k].centre, 1, "melting point of the standard"), near(melted[k].enthalpy, standards[k].enthalpy, 0.05 * standards[k].enthalpy, "its enthalpy (5 %)");
}

const Answer *answerOf(const Assessment &a, const char *name, bool dsc = false) {
    for (const Answer &x : a.answers)
        if (x.dsc == dsc && x.name == QLatin1String(name)) return &x;
    return nullptr;
}
bool says(const Assessment &a, const char *name, Level l, const char *text, const char *todo = "", bool dsc = false) {
    const Answer *x = answerOf(a, name, dsc);
    const bool ok = x && x->level == l && x->text.contains(QString::fromUtf8(text)) && x->todo.contains(QString::fromUtf8(todo)) && x->todo.isEmpty() == (l == Level::Ok);
    if (!ok && x) std::printf("  %s: %s | %s\n", qPrintable(answerWords(x->level)), qPrintable(x->text), qPrintable(x->todo));
    return ok;
}
// the mark on this row about this topic concerns exactly these numbers and says this
bool marks(const Assessment &a, Mark::Row row, int k, const char *topic, int what, const char *text) {
    for (const Mark *m : a.at(row, k))
        if (m->topic == QLatin1String(topic) && m->what == what && m->text.contains(QString::fromUtf8(text))) return true;
    for (const Mark *m : a.at(row, k)) std::printf("  %s %d: %s\n", qPrintable(m->topic), m->what, qPrintable(m->text));
    return false;
}
int marksAbout(const Assessment &a, const char *topic) {
    int n = 0;
    for (const Mark &m : a.marks) n += m.topic == QLatin1String(topic);
    return n;
}

// which finding goes to which answer and number, and the words that name the step or peak
void testAssessment() {
    auto runOf = [](const Prog &p, Stated blank = Stated::Yes) {
        Run r;
        r.time = p.t, r.temp = p.T, r.mass = p.m, r.sampleMass = p.m.first(), r.blankCorrected = blank;
        detectSegments(&r);
        for (Segment &g : r.segments) g.atmosphere = Atmosphere::Inert;
        return r;
    };
    auto of = [](const Run &r) {
        Settings s;
        return analyse(r, &s);
    };
    {   // all well: said, with what was checked
        const Assessment a = of(simulateTga()).assessment;
        check(says(a, "Mass losses", Level::Ok, "3 mass losses and the residue") && says(a, "Temperatures", Level::Ok, "3 steps at 10.0 K/min"), "good TGA: both answers");
        check(std::all_of(a.marks.begin(), a.marks.end(), [](const Mark &m) { return m.topic == "volatile"; }) && a.checkedTga.startsWith(QLatin1String("Checked: DTG noise")), "good TGA: no mark");
        const Assessment d = of(twoPeaks()).assessment;
        check(says(d, "Heat", Level::Ok, "ΔH of 4 peaks", "", true) && says(d, "Temperatures", Level::Ok, "4 events", "", true) && d.marks.isEmpty(), "good DSC: both answers");
    }
    {   // the blank is told where it matters only: 10 mg and large numbers, then a residue near zero
        const Assessment big = of(runOf(tgaProgramme(0, 30, 700, 10, [](double T) { return 10 * (1 - 0.3 * logistic(T, 400, 10)); }), Stated::Unknown)).assessment;
        check(says(big, "Mass losses", Level::Ok, "1 mass loss") && big.marks.isEmpty(), "10 mg without a blank: no mark");
        check(big.checkedTga.contains(QLatin1String("Not stated: blank")) && detailsText(big).contains(QLatin1String("No blank (buoyancy) correction stated")), "... but said below and in Details");
        const Assessment low = of(runOf(tgaProgramme(0, 30, 700, 10, [](double T) { return 2 * (1 - 0.99 * logistic(T, 400, 4)); }), Stated::No)).assessment;
        check(says(low, "Mass losses", Level::Check, "Without a blank run, the residue is uncertain by about 2.0 % of the initial mass.", "Subtract a blank run."), "2 mg: the residue");
        check(marks(low, Mark::RampResidue, 0, "blank", Mark::Residue, "Residue below its uncertainty (2.0 % of the initial mass)") && marks(low, Mark::Step, 0, "blank", Mark::Residue, "Residue below its uncertainty") && marksAbout(low, "blank") == 2, "2 mg: mark on the residue in both rows");
        check(says(low, "Temperatures", Level::Ok, "1 step"), "the blank does not touch the temperatures");
        near(blankShiftMg(30, 700), 0.040, 0.001, "estimated effect of a blank");
        Run r = runOf(tgaProgramme(0, 30, 700, 10, [](double T) { return 10 * (1 - 0.3 * logistic(T, 400, 10)); }), Stated::Unknown);
        for (double &m : r.mass) m *= 10;
        r.massPercent = true, r.sampleMass = NAN;
        check(of(r).assessment.checkedTga.contains(QLatin1String("Not checked: effect of a blank")), "mass not known: blank not checked");
    }
    {   // overlap: a small step beside a large one; only the small one is uncertain
        const Assessment a = of(runOf(tgaProgramme(0, 30, 600, 10, [](double T) { return 10 * (1 - 0.05 * logistic(T, 300, 8) - 0.05 * logistic(T, 350, 8)); }))).assessment;
        const Answer *x = answerOf(a, "Mass losses");
        check(x && (x->level == Level::Ok || x->text.contains(QLatin1String("teps 1 and 2 overlap"))), "overlap named by its steps");
        const Assessment b = of(runOf(tgaProgramme(0, 30, 600, 10, [](double T) { return 10 * (1 - 0.5 * logistic(T, 300, 10) - 0.05 * logistic(T, 370, 10)); }))).assessment;
        check(says(b, "Mass losses", Level::Check, "Steps 1 and 2 overlap, so the loss of step 2 is uncertain.", "Report steps 1 and 2 together: 5"), "small step in the tail of a large one");
        check(marks(b, Mark::Step, 1, "overlap", Mark::Loss, "Overlaps step 1, together 5") && marksAbout(b, "overlap") == 1, "overlap mark on step 2 only");
    }
    {   // a step that began before the ramp
        const Assessment a = of(runOf(tgaProgramme(0, 30, 600, 10, [](double T) { return 10 * (1 - 0.06 * logistic(T, 30, 8) - 0.4 * logistic(T, 400, 10)); }))).assessment;
        check(says(a, "Temperatures", Level::Check, "Step 1 began before the ramp, so its temperatures are only those of the start.", "Start the run at a lower temperature."), "began before the ramp: temperatures");
        check(says(a, "Mass losses", Level::Check, "Step 1 began before the ramp, so its loss is at least 2.", "Start the run at a lower temperature."), "began before the ramp: loss");
        check(marks(a, Mark::Step, 0, "start", Mark::Temps, "Do not use the temperatures: began before the ramp"), "began before the ramp: mark");
        check(rowText(a.at(Mark::Step, 0)).startsWith(QLatin1String("Do not use the temperatures: began before the ramp. Loss: at least 2.")), "... two marks, one note");
    }
    {   // noise and drift
        std::mt19937 rng(3);
        const Normal noise{0, 0.008};
        const Assessment a = of(runOf(tgaProgramme(0, 30, 700, 10, [&](double T) { return 10 * (1 - 0.01 * logistic(T, 400, 15)) + noise(rng); }, 1))).assessment;
        check(says(a, "Mass losses", Level::Check, "may be noise", "more sample") && says(a, "Temperatures", Level::Check, "may be noise", "more sample"), "noise: both answers");
        const Assessment d = of(runOf(tgaProgramme(0, 30, 600, 10, [](double T) { return 10 * (1 + 0.0002 * (T - 30) - 0.05 * logistic(T, 450, 10)); }))).assessment;
        check(marks(d, Mark::Step, 0, "drift", Mark::Loss, "% gained just before") && marksAbout(d, "drift") == 1, "drift: the small step, not the residue of 95 %");
    }
    {   // the heating rate matters only at a step
        auto change = [&](double at) {
            Prog p;
            for (double t = 0, T = 30; T < 600; t += 2) {
                p.t << t, p.T << T, p.m << 10 * (1 - 0.05 * logistic(T, 450, 10));
                T += (T < at ? 10.0 : 5.0) / 60 * 2;
            }
            return of(runOf(p));
        };
        const Analysis a = change(300);
        check(says(a.assessment, "Temperatures", Level::Check, "The heating rate at step 1 was 5.0 K/min, not ", "Give this rate"), "rate at the step");
        check(says(a.assessment, "Mass losses", Level::Ok, "1 mass loss"), "the rate does not touch the losses");
        const Analysis b = change(560);
        check(hasFinding(b.findings, Finding::Warning, "heating rate not constant") && marksAbout(b.assessment, "rate") == 0 && detailsText(b.assessment).contains(QLatin1String("Heating rate not constant")),
              "rate changed after the step: in Details only");
    }
    {   // DSC: sign, unit, mass
        Run r = twoPeaks();
        Settings s;
        s.dsc.exoUp = false;
        Analysis a = analyse(r, &s, false);
        check(says(a.assessment, "Heat", Level::Check, "The file says exo up, but exo down is set", "Set the exothermic direction to exo up", true) && marks(a.assessment, Mark::Peak, 0, "sign", Mark::Heat | Mark::Direction, "Sign of ΔH and type may be wrong"), "sign swapped");
        r.exoUp = Stated::Unknown;
        a = of(r);
        check(says(a.assessment, "Heat", Level::Ok, "does not say which way is exothermic; up is used", "", true), "sign not stated: said, not amber");
        r.sampleMass = NAN;
        a = of(r);
        check(says(a.assessment, "Heat", Level::No, "No ΔH per gram: the sample mass is not known.", "Enter the sample mass.", true) && says(a.assessment, "Temperatures", Level::Ok, "events", "", true), "no mass: no heat, temperatures stay");
        r = twoPeaks();
        r.heatFlowArbitrary = true;
        check(says(of(r).assessment, "Heat", Level::No, "not calibrated", "Export the calibrated", true), "not calibrated");
        r = twoPeaks();
        r.sampleMass = 0.25;
        check(marks(of(r).assessment, Mark::Peak, 1, "mass", Mark::Heat, "ΔH ± 8 % of its value from weighing"), "very small DSC sample");
    }
    {   // two faults: the answer and the row tell the larger one, Details both
        auto runWith = [&](double drift, double residue) {
            const Assessment a = of(runOf(tgaProgramme(0, 30, 600, 10, [&](double T) { return 2 * (1 + drift * (T - 30) - (1 - residue) * logistic(T, 450, 6)); }), Stated::No)).assessment;
            for (const Answer &x : a.answers) check(x.text.count(QLatin1Char('.')) - x.text.count(QRegularExpression(QStringLiteral("\\d\\.\\d"))) <= 2, "at most two sentences", x.text.size());
            return a;
        };
        const Assessment a = runWith(0.000025, 0.004);   // drift about 0.9 %, blank 1.9 %
        check(says(a, "Mass losses", Level::Check, "Without a blank run, the residue is", "Subtract a blank run.") && marks(a, Mark::RampResidue, 0, "blank", Mark::Residue, "below its uncertainty"), "blank larger than drift");
        check(marksAbout(a, "drift") == 0 && detailsText(a).contains(QLatin1String("Before the first step")), "... the drift in Details");
        const Assessment b = runWith(0.0002, 0.05);     // drift about 8 %
        check(says(b, "Mass losses", Level::Check, "was gained before step 1, so the residue may be off by as much.", "Let the balance settle") && marks(b, Mark::RampResidue, 0, "drift", Mark::Residue, "Residue uncertain"), "drift larger than blank");
    }
    {   // a glass-transition window without a result fails alone
        Settings s;
        const Run r = twoPeaks();
        const Analysis before = analyse(r, &s);
        s.glassWindows << Window{before.peaks[0].window.segment, 100, 100.01};
        const Analysis a = analyse(r, &s);
        check(!a.glass[0].ok && !blocks(a.findings) && a.peaks.size() == before.peaks.size(), "failed window blocks nothing");
        check(says(a.assessment, "Heat", Level::Ok, "ΔH of 4 peaks.", "", true) && says(a.assessment, "Temperatures", Level::Ok, "4 events", "", true), "the answers for the peaks stay");
        check(marks(a.assessment, Mark::Glass, 0, "glass", Mark::Temps | Mark::Heat, "No result: too few points") && a.assessment.marks.size() == 1, "marked at its row");
        const QString report = reportText(r, s, a);
        check(report.contains(QStringLiteral("ΔH 39.8")) && report.contains(QStringLiteral("Glass transition, window 100.0 to 100.0 °C:\n    No result: too few points")), "report: peaks, and the window that failed");
        const QJsonObject j = QJsonDocument::fromJson(runToJson(r, s, a)).object()["results"].toObject();
        check(j["peaks"].toArray().size() == 4 && j["glassTransitions"].toArray().size() == 1 && !j["glassTransitions"].toArray()[0].toObject()["error"].toString().isEmpty(), "run file: the same");
        Run flat = r;   // nothing else found: then the answers say so
        for (int i = 0; i < flat.size(); ++i) flat.heatFlow[i] = 1;
        const Analysis f = analyse(flat, &s);
        check(f.peaks.isEmpty() && says(f.assessment, "Heat", Level::No, "The glass-transition window gave no result.", "Choose a window", true), "only a failed window");
        s.glassWindows[0].segment = 99;
        check(reportText(r, s, analyse(r, &s)).contains(QLatin1String("no such segment")), "window in a segment that is not there");
    }
    {   // overlap: each step has its own share, so a larger blank effect is still told at the other step; one fault per number
        Run r = runOf(tgaProgramme(0, 30, 600, 10, [](double T) { return 1 * (1 - 0.5 * logistic(T, 300, 10) - 0.05 * logistic(T, 370, 10)); }), Stated::No);
        const Assessment a = of(r).assessment;
        for (int k = 0; k < 2; ++k) {
            int seen = 0;
            for (const Mark *m : a.at(Mark::Step, k)) check(!(seen & m->what), "one fault per number"), seen |= m->what;
        }
        check(marksAbout(a, "overlap") == 1, "overlap at the small step only", marksAbout(a, "overlap"));
    }
    {   // glass transition where the rate is twice as high as elsewhere: ΔCp is calculated with the mean rate
        Run g;
        g.heatFlowPerGram = true, g.sampleMass = 5, g.exoUp = Stated::No;
        for (double t = 0, T = 30; T < 300; t += 0.5) {
            const double beta = (T > 80 && T < 120 ? 14 : 10) / 60.0;
            g.time << t, g.temp << T, g.heatFlow << 0.05 + beta * 0.3 * logistic(T, 100, 1.5);
            T += beta * 0.5;
        }
        detectSegments(&g);
        Settings s;
        s.autoPeaks = false;
        s.glassWindows << Window{0, 85, 115};
        const Assessment a = analyse(g, &s).assessment;
        check(says(a, "Heat", Level::Check, "% too high, because it is calculated with the mean heating rate.", "constant rate", true) && marks(a, Mark::Glass, 0, "rate", Mark::Heat, "ΔCp about "), "rate at the glass transition: ΔCp");
        s.dsc.exoUp = true;
        const Assessment b = analyse(g, &s, false).assessment;
        check(says(b, "Heat", Level::Check, "all signs are swapped", "Set the exothermic direction to exo down", true) && marks(b, Mark::Glass, 0, "sign", Mark::Heat, "Sign of ΔCp may be wrong"), "sign: ΔCp too");
    }
    {   // no enthalpy, but the type of the peak still depends on the sign that is set
        Run r = twoPeaks();
        r.sampleMass = NAN;
        Settings s;
        s.dsc.exoUp = false;
        check(marks(analyse(r, &s, false).assessment, Mark::Peak, 0, "sign", Mark::Direction, "Type may be wrong: exo down is set"), "sign swapped without a sample mass");
        r.sampleMass = 0.4;
        check(marks(of(r).assessment, Mark::Peak, 0, "mass", Mark::Heat, "ΔH ± 5 %"), "0.4 mg: the limit is included");
    }
    {   // assess() on results given directly: steps that run into each other on both sides, drift against a step residue
        Run r = runOf(tgaProgramme(0, 30, 600, 10, [](double T) { return 10 * (1 - 0.9 * logistic(T, 300, 10)); }));
        Settings s;
        TgaResult t = analyse(r, &s).tga;
        t.steps = {t.steps[0], t.steps[0], t.steps[0]};
        for (int k = 0; k < 3; ++k) t.steps[k].overlapsPrevious = k > 0, t.steps[k].onset = 300, t.steps[k].endset = 320;
        check(marks(assess(r, t, {}, {}, {}, s.tga, s.dsc), Mark::Step, 1, "overlap", Mark::Temps, "Onset and endset hidden under steps 1 and 3"), "middle step: both ends");
        t.steps.resize(1);
        t.steps[0].overlapsPrevious = false, t.driftPct = -0.6, t.steps[0].lossPct = 95, t.steps[0].residuePct = 5, t.residuePct = 10;
        const Assessment d = assess(r, t, {}, {}, {Finding{Finding::Warning, {}, {}, QStringLiteral("drift")}}, s.tga, s.dsc);
        check(says(d, "Mass losses", Level::Check, "so the residue after step 1 may be off", "settle") && marks(d, Mark::Step, 0, "drift", Mark::Residue, "Residue uncertain"), "drift: step residue in row and answer");
    }
    {   // a Stop: every answer says why, in the report too; the same words in the run file
        Run r;
        for (int i = 0; i < 200; ++i) r.time << i * 6, r.temp << 600 - i, r.mass << 10;
        detectSegments(&r);
        Settings s;
        const Analysis a = analyse(r, &s);
        check(says(a.assessment, "Mass losses", Level::No, "The run has no heating segment. No numbers are shown.", "heating ramp") && says(a.assessment, "Temperatures", Level::No, "no heating segment", "heating ramp"), "Stop: both answers");
        const QString report = reportText(r, s, a);
        const QJsonArray j = toJson(a.assessment)["answers"].toArray();
        check(j.size() == a.assessment.answers.size(), "answers in the run file");
        for (const QJsonValue &v : j) check(report.contains(v["text"].toString()) && report.contains(v["todo"].toString()), "same words in the report and the run file");
    }
}

void testChecks() {
    {   // blank not stated, small sample
        Run r = simulateTga();
        r.blankCorrected = Stated::Unknown;
        r.sampleMass = 1.0;
        Settings s;
        const Analysis a = analyse(r, &s);
        check(hasFinding(a.findings, Finding::Warning, "blank"), "blank warning");
        check(hasFinding(a.findings, Finding::Warning, "sample mass"), "sample mass warning");
    }
    auto runOf = [](const Prog &p) {
        Run r;
        r.time = p.t, r.temp = p.T, r.mass = p.m, r.sampleMass = p.m.first(), r.blankCorrected = Stated::Yes;
        detectSegments(&r);
        for (Segment &g : r.segments) g.atmosphere = Atmosphere::Inert;
        return r;
    };
    {   // drift before the first step
        const Run r = runOf(tgaProgramme(0, 30, 600, 10, [](double T) { return 10 * (1 + 0.0002 * (T - 30) - 0.05 * logistic(T, 450, 10)); }));
        Settings s;
        const Analysis a = analyse(r, &s);
        check(hasFinding(a.findings, Finding::Warning, "before the first step"), "drift warning");
    }
    {   // overlapping steps
        const Run r = runOf(tgaProgramme(0, 30, 600, 10, [](double T) {
            return 10 * (1 - 0.05 * logistic(T, 300, 8) - 0.05 * logistic(T, 350, 8));
        }));
        Settings s;
        const Analysis a = analyse(r, &s);
        check(a.tga.steps.size() == 2, "two overlapping steps found", a.tga.steps.size());
        check(hasFinding(a.findings, Finding::Warning, "overlap"), "overlap warning");
        if (a.tga.steps.size() == 2) near(a.tga.steps[0].lossPct + a.tga.steps[1].lossPct, 10, 0.2, "overlapping steps add up");
    }
    {   // heating rate not constant: 10 K/min, then 5 K/min
        Prog p;
        for (double t = 0, T = 30; T < 600; t += 2) {
            p.t << t, p.T << T, p.m << 10 * (1 - 0.05 * logistic(T, 450, 10));
            T += (T < 300 ? 10.0 : 5.0) / 60 * 2;
        }
        const Run r = runOf(p);
        Settings s;
        const Analysis a = analyse(r, &s);
        check(hasFinding(a.findings, Finding::Warning, "heating rate not constant"), "rate warning");
    }
    {   // DTG noise comparable to the step
        std::mt19937 rng(3);
        const Normal noise{0, 0.008};
        const Run r = runOf(tgaProgramme(0, 30, 700, 10, [&](double T) { return 10 * (1 - 0.01 * logistic(T, 400, 15)) + noise(rng); }, 1));
        Settings s;
        const Analysis a = analyse(r, &s);
        check(hasFinding(a.findings, Finding::Warning, "DTG noise"), "DTG noise warning", a.tga.steps.size());
    }
    {   // no heating: a Stop blocks the result
        Run r;
        for (int i = 0; i < 200; ++i) r.time << i * 6, r.temp << 600 - i, r.mass << 10;
        detectSegments(&r);
        Settings s;
        const Analysis a = analyse(r, &s);
        check(blocks(a.findings), "cooling only: not reportable");
    }
}

void testJson() {
    QTemporaryDir dir;
    for (int kind = 0; kind < 2; ++kind) {
        const Run r = kind == 0 ? simulateTga() : twoPeaks();
        Settings s;
        s.tga.dtgWindowK = 7;
        s.dsc.baseline = BaselineKind::Sigmoidal;
        if (kind == 1) s.glassWindows << Window{1, 40, 80};
        const Analysis a = analyse(r, &s);
        const QString path = dir.filePath(kind == 0 ? "tga.json" : "dsc.json");
        QString err;
        check(writeRunFile(path, r, s, a, &err), "write run file");
        check(isRunFile(path), "run file recognised");
        Run r2;
        Settings s2;
        check(readRunFile(path, &r2, &s2, &err), "read run file");
        check(r2.size() == r.size() && r2.temp == r.temp && r2.mass == r.mass && r2.heatFlow == r.heatFlow && r2.time == r.time,
              "data round trip");
        check(r2.sampleMass == r.sampleMass && r2.blankCorrected == r.blankCorrected && r2.exoUp == r.exoUp, "metadata round trip");
        check(r2.segments.size() == r.segments.size(), "segments round trip");
        for (int k = 0; k < std::min(r.segments.size(), r2.segments.size()); ++k)
            check(r2.segments[k].begin == r.segments[k].begin && r2.segments[k].type == r.segments[k].type &&
                      r2.segments[k].atmosphere == r.segments[k].atmosphere, "segment round trip");
        check(s2.tga.dtgWindowK == 7 && s2.dsc.baseline == BaselineKind::Sigmoidal && s2.glassWindows.size() == s.glassWindows.size() &&
                  s2.peakWindows.size() == s.peakWindows.size(), "settings round trip");
        const Analysis a2 = analyse(r2, &s2);
        check(a2.tga.steps.size() == a.tga.steps.size() && a2.peaks.size() == a.peaks.size(), "results again");
        for (int k = 0; k < std::min(a.tga.steps.size(), a2.tga.steps.size()); ++k)
            near(a2.tga.steps[k].lossPct, a.tga.steps[k].lossPct, 1e-9, "same step after reading");
        for (int k = 0; k < std::min(a.peaks.size(), a2.peaks.size()); ++k)
            near(a2.peaks[k].enthalpy, a.peaks[k].enthalpy, 1e-9, "same enthalpy after reading");
    }
    Run r;
    Settings s;
    QString err;
    check(!runFromJson("{\"format\":\"other\"}", &r, &s, &err), "foreign JSON rejected");
}

// review fixes (2026-12-21): units, mass columns, sign convention, cooling scans, sigmoidal baseline
QByteArray dscExport(const char *hfHeader, double scale, double mass = 5) {
    // endothermic peak of 80 J/g at 150 °C, 10 K/min; heat flow in W/g times `scale` (× mass for absolute units)
    QByteArray f = "Sample mass: " + QByteArray::number(mass) + " mg\nExo Down\nTime (s),Temperature (°C)," + hfHeader + "\n";
    const double beta = 10.0 / 60;
    for (double t = 0; t <= 1200; t += 0.5) {
        const double T = 50 + beta * t;
        const double q = 0.1 + 80 * beta * std::exp(-0.5 * (T - 150) * (T - 150) / 16) / (4 * std::sqrt(2 * kPi));
        f += loc(t, 1, false) + "," + loc(T, 4, false) + "," + QByteArray::number(q * scale, 'g', 10) + "\n";
    }
    return f;
}

void testFixes() {
    {   // heat-flow units: all normalised; enthalpy 80 J/g whichever unit
        const struct { const char *head; double scale; bool perGram; } cases[] = {
            {"Heat Flow (mW)", 5, false}, {"Heat Flow (W)", 5e-3, false}, {"Heat Flow (mW/mg)", 1, true},
            {"Heat Flow (mW/g)", 1000, true}, {"Heat Flow (W/g)", 1, true}};
        for (const auto &c : cases) {
            Run r;
            QString err;
            check(readTextData(dscExport(c.head, c.scale), "u", &r, &err), c.head);
            check(r.heatFlowPerGram == c.perGram && !r.heatFlowArbitrary && r.heatFlowUnknownUnit.isEmpty(), c.head);
            DscSettings s;
            s.exoUp = false;
            const DscPeak p = analysePeak(r, Window{0, 120, 180}, s);
            near(p.enthalpy, 80, 0.8, c.head);
        }
        Run uv, odd;
        QString err;
        check(readTextData(dscExport("DSC (µV)", 100), "uv", &uv, &err) && uv.heatFlowArbitrary && uv.heatFlowUnknownUnit.isEmpty(), "µV uncalibrated");
        check(readTextData(dscExport("Heat Flow (cal/s)", 1), "odd", &odd, &err) && odd.heatFlowArbitrary && odd.heatFlowUnknownUnit == "cal/s",
              "unknown heat-flow unit kept");
        Settings s;
        const Analysis a = analyse(odd, &s);
        check(hasFinding(a.findings, Finding::Warning, "not known"), "unknown unit: a warning");
        for (const DscPeak &p : a.peaks) check(!std::isfinite(p.enthalpy), "unknown unit: no enthalpy");
    }
    {   // mass loss counts up (100 − loss); mass change is signed (100 + change)
        for (const char *head : {"Mass Loss (%)", "Mass Change (%)"}) {
            const bool loss = QByteArray(head).contains("Loss");
            QByteArray f = QByteArray("Time (s),Temperature (°C),") + head + "\n";
            for (int i = 0; i < 300; ++i) f += loc(i * 6, 0, false) + "," + loc(30 + i, 1, false) + "," + loc((loss ? 1 : -1) * i * 0.01, 3, false) + "\n";
            Run r;
            QString err;
            check(readTextData(f, "m", &r, &err) && r.massPercent, head);
            near(r.mass.first(), 100, 1e-9, head);
            near(r.mass.last(), 100 - 2.99, 1e-9, head);
        }
    }
    {   // a humidity column in % never becomes the mass
        for (const char *massHead : {"Mass (%)", "Weight (mg)", "TG (%)"}) {
            QByteArray f = QByteArray("Time (s),Temperature (°C),Humidity (%),Purge (%),") + massHead + "\n";
            for (int i = 0; i < 300; ++i) f += loc(i * 6, 0, false) + "," + loc(30 + i, 1, false) + ",45.0,50.0," + loc(10 - i * 0.001, 4, false) + "\n";
            Run r;
            QString err;
            check(readTextData(f, "h", &r, &err) && r.hasMass(), massHead);
            near(r.mass.first(), 10, 1e-9, "mass column, not humidity");
        }
        QByteArray f = "Time (s),Temperature (°C),Humidity (%),Heat Flow (mW)\n";
        for (int i = 0; i < 300; ++i) f += loc(i * 6, 0, false) + "," + loc(30 + i, 1, false) + ",45.0,0.5\n";
        Run r;
        QString err;
        check(readTextData(f, "h2", &r, &err) && !r.hasMass() && r.hasHeatFlow(), "humidity alone is no mass");
    }
    {   // the user's sign convention stays on reanalysis; the mismatch is a warning
        Run r = twoPeaks();   // states exo up
        Settings s;
        s.dsc.exoUp = false;
        const Analysis a = analyse(r, &s, false);
        check(!s.dsc.exoUp, "user's exo down kept");
        check(hasFinding(a.findings, Finding::Warning, "swapped"), "convention mismatch warned");
    }
    {   // a cooling-only DSC scan: no Stop; crystallisation Tg in scan order (onset above endset)
        Run g;
        g.heatFlowPerGram = true;
        g.sampleMass = 5;
        g.exoUp = Stated::No;
        const double beta = 10.0 / 60;
        for (double t = 0; t <= 900; t += 0.5) {
            const double T = 160 - beta * t;
            g.time << t, g.temp << T, g.heatFlow << -(0.05 + 0.0005 * T + 0.3 * beta * logistic(T, 100, 1.5));
        }
        detectSegments(&g);
        check(g.segments.size() == 1 && g.segments[0].type == SegmentType::Cooling, "cooling-only run");
        check(!hasFinding(checkRun(g, 2), Finding::Stop, "segment"), "cooling DSC: no Stop");
        DscSettings gs;
        gs.exoUp = false;
        const GlassTransition tg = analyseGlass(g, Window{0, 70, 130}, gs);
        check(tg.ok, "cooling Tg found");
        near(tg.midpoint, 100, 0.5, "cooling Tg midpoint");
        check(tg.onset > tg.midpoint && tg.midpoint > tg.endset, "cooling Tg: onset (first in scan) above endset", tg.onset, tg.endset);
        Run tgaCool = g;
        tgaCool.mass = QVector<double>(g.size(), 10.0);
        check(hasFinding(checkRun(tgaCool, 2), Finding::Stop, "heating"), "TGA still needs heating");
    }
    {   // sigmoidal baseline over time: uneven sampling gives the same enthalpy
        auto run = [](bool uneven) {
            Run r;
            r.heatFlowPerGram = true;
            const double beta = 10.0 / 60;
            for (double t = 0; t <= 1200;) {
                const double T = 50 + beta * t;
                const double step = 0.2 * 0.5 * std::erfc(-(T - 150) / (4 * std::sqrt(2.0)));   // baseline shift ∝ area passed
                r.time << t, r.temp << T;
                r.heatFlow << 0.1 + step + 80 * beta * std::exp(-0.5 * (T - 150) * (T - 150) / 16) / (4 * std::sqrt(2 * kPi));
                t += uneven && T < 150 ? 0.25 : uneven ? 2 : 0.5;
            }
            detectSegments(&r);
            return r;
        };
        DscSettings s;
        s.exoUp = false, s.baseline = BaselineKind::Sigmoidal;
        const DscPeak even = analysePeak(run(false), Window{0, 120, 180}, s), odd = analysePeak(run(true), Window{0, 120, 180}, s);
        near(even.enthalpy, 80, 1.2, "sigmoidal baseline on a stepped baseline");
        near(odd.enthalpy, 80, 1.2, "sigmoidal baseline, uneven sampling");
    }
    {   // two peaks close together: the tangent beside one lies on the flank of the other (0.1.3: -85 and -54 J/g instead of -55 and -36)
        for (unsigned seed = 1; seed <= 20; ++seed) {
            const Run r = twoPeaks(seed);
            DscSettings s;
            s.baseline = BaselineKind::Sigmoidal;
            int found = 0;
            for (int g = 0; g < r.segments.size(); ++g)
                for (const Window &w : suggestPeaks(r, g)) {
                    const DscPeak p = analysePeak(r, w, s);
                    const double at = std::abs(p.peakT - 135) < 3 ? 60 : std::abs(p.peakT - 165) < 3 ? 40 : std::abs(p.peakT - 110) < 3 ? -55 : std::abs(p.peakT - 124) < 3 ? -36 : NAN;
                    near(p.enthalpy, at, 0.03 * std::abs(at), "sigmoidal baseline beside another peak (3 %)");
                    ++found;
                }
            check(found == 4, "four peaks");
        }
    }
}

// second review (2026-12-21): local step detection, Tg midpoint, unit annotations, metadata, short ramps, columns
void testReview2() {
    auto runOf = [](const Prog &p) {
        Run r;
        r.time = p.t, r.temp = p.T, r.mass = p.m, r.sampleMass = p.m.first(), r.blankCorrected = Stated::Yes;
        detectSegments(&r);
        for (Segment &g : r.segments) g.atmosphere = Atmosphere::Inert;
        return r;
    };
    for (double noiseMg : {0.0, 0.0015}) {   // a 1.5 % water step beside a sharp 50 % decomposition
        std::mt19937 rng(5);
        const Normal noise{0, 1};
        const Run r = runOf(tgaProgramme(0, 30, 700, 10, [&](double T) {
            return 10 * (1 - 0.015 * logistic(T, 100, 12) - 0.5 * logistic(T, 400, 6)) + noiseMg * noise(rng);
        }, 1));
        Settings s;
        const Analysis a = analyse(r, &s);
        check(a.tga.steps.size() == 2, "water step beside a large one found", a.tga.steps.size());
        if (a.tga.steps.size() == 2) {
            near(a.tga.steps[0].lossPct, 1.5, 0.05, "small step loss not cut");
            near(a.tga.steps[0].peakT, 100, 2, "small step peak");
            near(a.tga.steps[1].lossPct, 50, 0.5, "large step loss");
            check(!a.tga.steps[1].overlapsPrevious, "separate steps, no overlap");
        }
        check(!hasFinding(a.findings, Finding::Warning, "drift"), "water step not taken as drift");
    }
    {   // the simulated run in air: three separate steps, no false overlap
        Settings s;
        const Analysis a = analyse(simulateTga(Atmosphere::Air), &s);
        check(a.tga.steps.size() == 3 && !hasFinding(a.findings, Finding::Warning, "overlap"), "three steps, no overlap", a.tga.steps.size());
    }
    {   // Tg where the glass and liquid lines cross inside the window (at 60 °C): the midpoint is the real one
        Run g;
        g.heatFlowPerGram = true;
        g.sampleMass = 5;
        const double beta = 10.0 / 60;
        for (double t = 0; t <= 900; t += 0.5) {
            const double T = 40 + beta * t;
            const double pre = 0.05 + 0.002 * T, post = 0.05 + 0.002 * T + beta * (0.2 + 0.005 * (T - 100));
            const double f = logistic(T, 100, 1.5);
            g.time << t, g.temp << T, g.heatFlow << (1 - f) * pre + f * post;
        }
        detectSegments(&g);
        DscSettings gs;
        gs.exoUp = false;
        const GlassTransition tg = analyseGlass(g, Window{0, 50, 150}, gs);
        check(tg.ok, "Tg with crossing lines found");
        near(tg.midpoint, 100, 1, "Tg midpoint near the inflection, not the line crossing");
        near(tg.deltaCp, 0.2, 0.03, "dCp at the midpoint");
        // no step at all: refused
        Run flat = g;
        for (int i = 0; i < flat.size(); ++i) flat.heatFlow[i] = 0.05 + 0.002 * flat.temp[i] + 1e-4 * std::sin(i * 0.7);
        const GlassTransition none = analyseGlass(flat, Window{0, 50, 150}, gs);
        check(!none.ok, "no step: no glass transition");
    }
    {   // unit annotations after the unit
        const struct { const char *head; bool perGram; bool exoUp; } hf[] = {
            {"Heat Flow (mW) (exo up)", false, true}, {"\"Heat Flow (W/g, exo up)\"", true, true}};   // quoted: a comma inside
        for (const auto &c : hf) {
            QByteArray f = QByteArray("Time (min) (elapsed),Temperature (°C),Mass (%) (corrected),") + c.head + "\n";
            for (int i = 0; i < 300; ++i) f += loc(i / 10.0, 2, false) + "," + loc(30 + i, 1, false) + "," + loc(100 - i * 0.001, 4, false) + ",0.5\n";
            Run r;
            QString err;
            check(readTextData(f, "ann", &r, &err), c.head);
            check(!r.heatFlowArbitrary && r.heatFlowPerGram == c.perGram && r.heatFlowUnknownUnit.isEmpty(), "calibrated unit despite annotation");
            check(r.exoUp == Stated::Yes, "exo up from the annotation");
            check(r.massPercent, "mass % despite annotation");
            if (r.time.size() > 10) near(r.time[10], 60, 1e-9, "minutes despite annotation");
        }
    }
    {   // metadata: pan size, column header, numeric correction values
        QByteArray f = "Pan size: 40 uL\nStep size: 0.5 K\nBaseline: 0.05 mW\nTemperature correction: 0.2 K\n"
                       "Sample Mass (mg),T1 (°C),Time (s)\n";
        for (int i = 0; i < 300; ++i) f += loc(10 - i * 0.001, 4, false) + "," + loc(30 + i, 1, false) + "," + loc(i * 6, 0, false) + "\n";
        Run r;
        QString err;
        check(readTextData(f, "meta", &r, &err), "metadata read");
        near(r.sampleMass, 10, 1e-9, "sample mass from the first point, not from size or header");
        check(r.blankCorrected == Stated::Unknown, "numbers say nothing about the blank");
        QByteArray g = "Sample weight: 7.5\nBuoyancy correction: yes\nTime (s),Temperature (°C),Mass (mg)\n";
        for (int i = 0; i < 300; ++i) g += loc(i * 6, 0, false) + "," + loc(30 + i, 1, false) + "," + loc(7.5, 4, false) + "\n";
        Run q;
        check(readTextData(g, "meta2", &q, &err) && q.blankCorrected == Stated::Yes, "explicit yes");
        check(q.notes.join(" ").contains("first mass"), "sample mass without a unit not taken");
    }
    {   // short fast ramps are segments of their own
        Run r;
        double t = 0, T = 25;
        auto add = [&](double dur, double rate) {   // rate K/min, 0.5 s steps
            for (double s = 0; s < dur; s += 0.5, t += 0.5) r.time << t, r.temp << T, r.heatFlow << 0.1, T += rate / 120;
        };
        add(15, 0);      // hold
        add(50, 100);    // 100 K/min ramp, 83 K in 50 s
        add(15, 0);
        add(50, -100);   // fast cooling
        detectSegments(&r);
        int heat = 0, cool = 0;
        for (const Segment &g : r.segments) heat += g.type == SegmentType::Heating, cool += g.type == SegmentType::Cooling;
        check(heat == 1 && cool == 1, "fast short ramps kept", r.segments.size());
        check(mainHeating(r) >= 0, "a heating segment found");
    }
    {   // column choice: whole words, absolute mass first, calibrated heat flow first
        QByteArray f = "Sample mass: 10 mg\nTime (s),Temperature (°C),Heater Power (%),DSC,Calibrated Heat Flow (mW),Mass Loss (mg),Mass (%)\n";
        for (int i = 0; i < 300; ++i)
            f += loc(i * 6, 0, false) + "," + loc(30 + i, 1, false) + ",40,123,0.5," + loc(i * 0.001, 4, false) + "," + loc(100 - i * 0.01, 4, false) + "\n";
        Run r;
        QString err;
        check(readTextData(f, "cols", &r, &err), "columns read");
        check(r.massPercent, "Mass (%) before Mass Loss (mg)");
        near(r.mass.first(), 100, 1e-9, "absolute mass column");
        check(!r.heatFlowArbitrary && !r.heatFlow.isEmpty(), "calibrated heat flow chosen");
        if (!r.heatFlow.isEmpty()) near(r.heatFlow.first(), 0.5, 1e-9, "the mW column, not DSC or heater power");
        QByteArray g = "Sample mass: 10 mg\nTime (s),Temperature (°C),Mass Loss (mg)\n";
        for (int i = 0; i < 300; ++i) g += loc(i * 6, 0, false) + "," + loc(30 + i, 1, false) + "," + loc(i * 0.001, 4, false) + "\n";
        Run q;
        check(readTextData(g, "loss-mg", &q, &err) && q.hasMass(), "mass loss in mg read");
        if (q.hasMass()) near(q.mass.last(), 10 - 0.299, 1e-9, "mass = sample mass - loss");
    }
}

// ---- TA Instruments Q series files, written here (docs/ta-q-series.md) ----
struct TaFile {
    QByteArray state = "CLOSED", version = "2.0";
    QStringList header, sigs;
    int nsig = -1, columnByte = -1;   // -1: the number of signals
    QVector<QVector<float>> rows;
    bool endRow = true;
    int steps = 3;

    static void put(QByteArray *b, const void *p, int n) { b->append(static_cast<const char *>(p), n); }   // little-endian hosts
    static QByteArray wide(const QString &s) {
        QByteArray b;
        for (QChar c : s) b.append(char(c.unicode() & 0xff)).append(char(c.unicode() >> 8));
        return b;
    }
    QByteArray headerBytes() const {
        QStringList l{QString::fromLatin1(state), QStringLiteral("VERSION ") + QString::fromLatin1(version), QStringLiteral("Language English")};
        l << header << QStringLiteral("Nsig %1").arg(nsig < 0 ? int(sigs.size()) : nsig);
        for (int k = 0; k < sigs.size(); ++k) l << QStringLiteral("Sig%1 %2").arg(k + 1).arg(sigs[k]);
        return QByteArray("\xff\xfe", 2) + wide(l.join(QStringLiteral("\r\n")) + QStringLiteral("\r\n\f"));
    }
    QByteArray bytes() const {
        QByteArray b = headerBytes();
        b.append(char(columnByte < 0 ? int(sigs.size()) : columnByte));
        for (const auto &r : rows)
            for (float v : r) put(&b, &v, 4);
        if (endRow)
            for (int c = 0; c < sigs.size(); ++c) {
                const float v = c == 0 ? -100.f : c == 1 ? 20.f : 0.f;
                put(&b, &v, 4);
            }
        b.append(QByteArray(20 * steps, '\1'));
        return b;
    }
};

// like a file of a simultaneous TGA + DSC instrument (SDT Q600)
TaFile taSdt() {
    TaFile f;
    f.header = QStringList{QStringLiteral("Instrument SDT Q600 V0.0 Build 0"), QStringLiteral("Operator nobody"), QStringLiteral("Sample test sample"),
                           QStringLiteral("Size 10.100 mg"), QStringLiteral("Method Ramp"), QStringLiteral("Xcomment Gas1: Nitrogen 100.0 ml/min"),
                           QStringLiteral("Xcomment Gas2: Air 0.0 ml/min"), QStringLiteral("Exotherm Up"), QStringLiteral("Controls Gas 1  Event OFF  Sampling 1.0 sec/pt"),
                           QStringLiteral("Date 2000-01-02"), QStringLiteral("Time 03:04:05"), QStringLiteral("OrgMethod 1: Select gas 1"),
                           QStringLiteral("OrgMethod 2: Ramp 10.00 °C/min to 600.00 °C")};
    f.sigs = QStringList{QStringLiteral("Time (min)"), QStringLiteral("Temperature (°C)"), QStringLiteral("Weight (mg)"), QStringLiteral("Heat Flow (mW)"),
                         QStringLiteral("Temperature Difference (°C)"), QStringLiteral("Temperature Difference (µV)"), QStringLiteral("Sample Purge Flow (mL/min)")};
    for (int i = 0; i <= 3420; ++i) {
        const double t = i / 60.0, T = 30 + 10 * t;
        f.rows << QVector<float>{float(t), float(T), float(10 * (1 - 0.4 * logistic(T, 400, 8))), float(5 - 3 * std::exp(-std::pow((T - 220) / 5, 2))), 9.f, 50.f, 100.f};
    }
    return f;
}

// TGA only, like a TGA Q500. This layout is INFERRED: no such file has been seen, only a text export of one, whose
// signals and marker rows (-3: gas selected, -1: storage off) are used here.
TaFile taTga() {
    TaFile f;
    f.header = QStringList{QStringLiteral("Mode TGA 1000 °C"), QStringLiteral("Instrument TGA Q500 V0.0 Build 0"), QStringLiteral("Module TGA"), QStringLiteral("Sample test sample"),
                           QStringLiteral("Size 20.0000 mg"), QStringLiteral("Xcomment Gas1: Nitrogen"), QStringLiteral("Xcomment Gas2: Air"),
                           QStringLiteral("Xcomment Balance Gas: Nitrogen 10.0 ml/min"), QStringLiteral("Controls Gas 2  Event Off  Sampling 0.5"),
                           QStringLiteral("OrgMethod 1: Select gas 1"), QStringLiteral("OrgMethod 2: Ramp 20.00 °C/min to 630.00 °C")};
    f.sigs = QStringList{QStringLiteral("Time (min)"), QStringLiteral("Temperature (°C)"), QStringLiteral("Weight (mg)"),
                         QStringLiteral("Balance Purge Flow (mL/min)"), QStringLiteral("Sample Purge Flow (mL/min)")};
    f.rows << QVector<float>{-3, 1, 0, 0, 0};
    for (int i = 0; i <= 1800; ++i) {
        const double t = i / 60.0, T = 30 + 20 * t;
        f.rows << QVector<float>{float(t), float(T), float(20 * (1 - 0.9 * logistic(T, 430, 8))), 10.f, 90.f};
    }
    f.rows << QVector<float>{-1, 630, 0, 0, 0};
    return f;
}

void testTa() {
    Run r;
    QString err;
    auto refused = [&](const QByteArray &b, const char *word, const char *what) {
        err.clear();
        const bool ok = readTaQSeries(b, "x", &r, &err);
        check(!ok && err.contains(QLatin1String(word)) && err.count(u'\n') == 0 && r.size() == 0, what);
        if (!ok && !err.contains(QLatin1String(word))) std::printf("  said: %s\n", qUtf8Printable(err));
    };
    {   // TGA + DSC, through a file, whatever its name
        QTemporaryDir d;
        const QString path = d.filePath("run.dat");
        QFile f(path);
        check(f.open(QIODevice::WriteOnly) && f.write(taSdt().bytes()) > 0, "write TA file");
        f.close();
        check(readText(path, &r, &err), "TA file found by content");
        check(r.size() == 3421 && r.kindName() == "TGA + DSC", "TA points", r.size());
        near(r.time.last(), 3420, 1e-2, "TA time in s");
        near(r.temp.last(), 600, 1e-3, "TA temperature");
        near(r.mass.last(), 6, 1e-3, "TA weight");
        near(r.heatFlow.first(), 5, 1e-6, "TA heat flow, not a temperature difference");
        near(r.sampleMass, 10.1, 1e-9, "TA size, not the first weight");
        check(!r.notes.join(' ').contains("sample mass of"), "a small difference is not mentioned");
        check(!r.massPercent && !r.heatFlowPerGram && !r.heatFlowArbitrary && r.exoUp == Stated::Yes, "TA units and sign");
        check(r.sample == "test sample" && r.instrument.startsWith("SDT Q600") && r.measured == "2000-01-02 03:04:05" && r.purgeGas.startsWith("Nitrogen"), "TA header");
        check(r.method.contains("Ramp 10.00 °C/min"), "TA method");
        check(r.segments.size() == 1 && r.segments[0].atmosphere == Atmosphere::Inert, "TA segment and atmosphere", r.segments.size());
        near(r.segments[0].rate, 10, 0.01, "TA rate");
        Settings s;
        const Analysis a = analyse(r, &s);
        check(a.tga.steps.size() == 1, "TA one step", a.tga.steps.size());
        if (!a.tga.steps.isEmpty()) near(a.tga.steps[0].lossPct, 40, 0.5, "TA step");
        const QString rep = reportText(r, s, a);
        check(rep.contains("Purge gas: Nitrogen") && !rep.contains("nobody"), "report: gas, no operator");
        Run q;
        Settings qs;
        check(runFromJson(runToJson(r, s, a), &q, &qs, &err) && q.sample == r.sample && q.method == r.method && q.purgeGas == r.purgeGas &&
                  q.instrument == r.instrument && q.measured == r.measured, "TA header kept in the run file");
    }
    {   // TGA only
        check(readTaQSeries(taTga().bytes(), "x", &r, &err), "TGA-only file");
        check(r.size() == 1801 && r.kindName() == "TGA", "marker rows are no points", r.size());
        near(r.mass.first(), 20, 1e-3, "TGA-only weight");
        near(r.mass.last(), 2, 1e-3, "TGA-only residue");
        check(r.segments.size() == 1 && r.segments[0].atmosphere == Atmosphere::Inert, "gas selected by the method, not Controls");
        check(r.notes.join(' ').contains("2 rows that mark an event"), "marker rows mentioned");
    }
    {   // purge gas: changed in the run, not named, not given at all
        TaFile f = taTga();
        f.header << "OrgMethod 3: Select gas 2";
        check(readTaQSeries(f.bytes(), "x", &r, &err) && r.segments[0].atmosphere == Atmosphere::Unknown && r.purgeGas == "Nitrogen and Air", "gas change: not assumed");
        f = taTga();
        f.header.removeAll(QStringLiteral("OrgMethod 1: Select gas 1"));
        f.header.replaceInStrings("Controls Gas 2", "Controls Gas 1");
        f.rows.insert(900, QVector<float>{-3, 2, 0, 0, 0});
        check(readTaQSeries(f.bytes(), "x", &r, &err) && r.segments[0].atmosphere == Atmosphere::Unknown && r.notes.join(' ').contains("Nitrogen and Air"), "gas change only in the data");
        f = taTga();
        f.header.removeAll(QStringLiteral("Xcomment Gas1: Nitrogen"));
        check(readTaQSeries(f.bytes(), "x", &r, &err) && r.segments[0].atmosphere == Atmosphere::Unknown, "gas without a name");
        f.header = QStringList{"Sample x", "Comment nitrogen"};
        check(readTaQSeries(f.bytes(), "x", &r, &err) && r.segments[0].atmosphere == Atmosphere::Unknown && r.purgeGas == "gas 1 (not named)", "no gas in the header, the comment is not used");
        near(r.sampleMass, 20, 1e-3, "no size: first weight");
    }
    {   // other units and order of the columns
        TaFile f;
        f.header = QStringList{"Size 11000 µg", "Exotherm Down"};
        f.sigs = QStringList{"Time (s)", "Heat Flow (µW)", "Weight (µg)", "Temperature (°F)"};
        for (int i = 0; i < 100; ++i) f.rows << QVector<float>{float(i), 2000, 10000, float(212 + i)};
        // the end row's second column is this file's heat flow; the reader looks at the first column and the zeros
        check(readTaQSeries(f.bytes(), "x", &r, &err), "other units read");
        if (r.size()) {
            near(r.time.last(), 99, 1e-6, "s");
            near(r.heatFlow.first(), 2, 1e-6, "µW");
            near(r.mass.first(), 10, 1e-6, "µg");
            near(r.temp.first(), 100, 1e-6, "°F");
            near(r.sampleMass, 11, 1e-6, "size in µg");
            check(r.notes.join(' ').contains("sample mass of 11.000 mg, the first weight is 10.000 mg"), "10 % difference mentioned");
        }
        check(r.exoUp == Stated::Unknown, "Exotherm Down not trusted");
        TaFile g = f;
        g.sigs[1] = "Heat Flow (MW)";
        check(readTaQSeries(g.bytes(), "x", &r, &err) && !r.hasHeatFlow() && r.notes.join(' ').contains("Heat Flow (MW)"), "MW is not mW");
        g.sigs[2] = "Weight (Mg)";
        refused(g.bytes(), "not known", "Mg is not mg");
        f.sigs[3] = "Temperature (furlong)";
        refused(f.bytes(), "furlong", "unknown temperature unit");
        f.sigs[3] = "Temperature (°C)", f.sigs[2] = "Weight (stone)", f.sigs[1] = "Pressure (kPa)";
        refused(f.bytes(), "stone", "unknown weight unit");
    }
    {   // damaged, truncated, unknown
        const TaFile good = taSdt();
        const QByteArray b = good.bytes();
        const int head = int(good.headerBytes().size());
        refused(b.left(head / 2), "ends inside the header", "cut in the header");
        refused(b.left(head), "no data", "cut after the header");
        refused(b.left(head + 1 + 28 * 1000), "end of the data is missing", "cut between rows");
        refused(b.left(head + 1 + 28 * 1000 + 13), "end of the data is missing", "cut in a row");
        refused(b.left(b.size() - 7), "method steps", "cut in the step records");
        for (int n = 0; n < b.size(); n += n < head + 200 ? 1 : 997)
            if (n % 20 != b.size() % 20 || n < b.size() - 60) check(!readTaQSeries(b.left(n), "x", &r, &err) && r.size() == 0, "any cut is refused", n);
        TaFile f = good;
        f.sigs.removeLast();
        f.columnByte = 6;
        refused(f.bytes(), "", "rows wider than the header says");
        f.columnByte = 7;
        refused(f.bytes(), "lists 6 signals, the data have 7", "column count differs");
        f = good, f.nsig = 5;
        refused(f.bytes(), "announces 5 signals but names 7", "Nsig wrong");
        f = good, f.nsig = 2000000000;
        refused(f.bytes(), "number of signals", "Nsig absurd");
        f = good, f.version = "3.1";
        refused(f.bytes(), "version", "unknown version");
        f = good, f.state = "OPEN";
        refused(f.bytes(), "not closed", "not closed");
        f = good, f.rows[100][2] = NAN;
        refused(f.bytes(), "not a number", "NaN");
        f = good, f.rows[100][0] = 0;
        refused(f.bytes(), "back in time", "time goes back");
        f = good, f.rows[100][0] = -2;
        refused(f.bytes(), "negative time", "a measured row is no marker");
        f = good, f.rows[100][1] = 1e20f;
        refused(f.bytes(), "impossible temperature", "temperature");
        f = taTga(), f.rows.insert(900, QVector<float>{-100, 630, 0, 0, 0});
        refused(f.bytes(), "unknown way", "an end row inside the data");
        refused("CLOSED\r\nVERSION 1.0\r\nRun 1\r\n", "not UTF-16", "8-bit header");
        QByteArray table = "CLOSED\nVERSION 2.0\nTime (min),Temperature (°C),Weight (mg)\n";
        for (int i = 0; i < 20; ++i) table += QByteArray::number(i) + "," + QByteArray::number(30 + 10 * i) + ",5.0\n";
        table += "\f\n";   // printer output may end with a form feed
        QTemporaryDir d;
        QFile tf(d.filePath("table.csv"));
        check(tf.open(QIODevice::WriteOnly) && tf.write(table) > 0, "write table");
        tf.close();
        check(readText(tf.fileName(), &r, &err) && err.isEmpty() && r.size() == 20 && r.format == "text", "a table in text stays text");
        QFile cut(d.filePath("cut.001"));
        check(cut.open(QIODevice::WriteOnly) && cut.write(b.left(head / 2)) > 0, "write cut file");
        cut.close();
        err.clear();
        check(!readText(cut.fileName(), &r, &err) && err.contains("ends inside the header") && r.size() == 0, "a cut header keeps its reason");
        // an end row like the real one, inside the data of a file whose rows are as long as a step record
        f = taTga(), f.rows.insert(900, QVector<float>{-100, 20, 0, 0, 0});
        refused(f.bytes(), "before the list of method steps", "a full end row inside the data");
        f = taTga(), f.header.replaceInStrings("OrgMethod 1: Select gas 1", "OrgMethod 1: Data storage Off"), f.header << "OrgMethod 3: Data storage On";
        f.header.insert(f.header.indexOf("OrgMethod 1: Data storage Off") + 1, "OrgMethod 2: Select gas 1");
        check(readTaQSeries(f.bytes(), "x", &r, &err) && r.purgeGas == "Nitrogen", "gas selected before the run starts replaces Controls");
        TaFile big = taTga();
        big.header[4] = "Size " + QString(400000, '9') + " a b";
        check(readTaQSeries(big.bytes(), "x", &r, &err), "a very long header line");
        // the software's text export is not this format
        check(!isTaQSeries("CLOSED\nVersion\t2.0\nNsig\t3\nStartOfData\n0\t1\t2\n"), "text export is not binary");
        TaFile exported = taTga();
        exported.header << "StartOfData";
        check(!isTaQSeries(exported.bytes()), "StartOfData in UTF-16");
        check(!isTaQSeries("Time,Temp\n1,2\n") && !isTaQSeries(QByteArray()) && !isTaQSeries(QByteArray("\xff\xfe", 2)), "others are not TA");
    }
}
}  // namespace

// A TRIOS file made here, with the layout of docs/ta-trios.md: a ramp and a hold.
struct TriFile {
    struct S {
        QString name;
        double start = 0;
        QVector<QVector<float>> arrays;
    };
    int version = 14, stepVersion = 6, swapIdsInStep = -1;
    double sampleMass = 10e-6;   // kg
    QString signalNames = QStringLiteral("Time; Temperature; Weight; Sample Purge; Channel A Flow; Channel A Flow"),
            method = QStringLiteral("Balance Flow 10 mL/min; Blend Channel B (N2) at 50% with Channel A (N2); Mass Flow  100,00 mL/min; Ramp 20,00 °C/min to 600,0000 °C; Isothermal 5,0 min");
    QVector<S> steps;

    static QByteArray le(quint64 v, int n) {
        QByteArray b;
        for (int i = 0; i < n; ++i) b.append(char(v >> (8 * i)));
        return b;
    }
    static QByteArray f64(double v) { quint64 u; std::memcpy(&u, &v, 8); return le(u, 8); }
    static QByteArray chunk(int tag, int ver, const QByteArray &body) { return le(tag, 2) + le(ver, 1) + le(body.size(), 4) + body + QByteArray("\1\0", 2); }
    static QByteArray text(const QString &s) {
        const QByteArray u = s.toUtf8();
        QByteArray b;
        quint32 n = quint32(u.size());
        for (; n >= 0x80; n >>= 7) b.append(char(n | 0x80));
        return b + char(n) + u;
    }
    static QByteArray property(const char *id, int type, const QByteArray &value) {
        return chunk(0x2002, 4, QByteArray::fromHex(id) + QByteArray(32, '\0') + '\1' + chunk(0x2007, 1, QByteArray(1, '\0') + chunk(0x2006, 1, le(type, 4) + le(1, 4) + value)));
    }
    static QByteArray properties(const QList<QByteArray> &l) { return chunk(0x2011, 2, chunk(0x2010, 1, QByteArray(16, 'p') + le(l.size(), 4) + l.join())); }
    static QByteArray info(int tag) { return chunk(tag, 1, QByteArray(4, '\0')); }
    static QByteArray signal(int id, const QVector<float> *v, quint32 count, bool place, bool calculated = false) {
        QByteArray b = QByteArray(16, char(id)) + le(1, 4) + '\1' + le(place ? 0x280 : 0, 4) + info(0x21f2) + le(count, 4);
        const QByteArray tail = QByteArray(1, calculated ? '\1' : '\0') + QByteArray(2, '\0');
        if (!v) return chunk(0x2100, 6, b + '\0' + tail);
        b += '\1' + info(0x2110) + le(count, 4);
        for (float x : *v) { quint32 u; std::memcpy(&u, &x, 4); b += le(u, 4); }
        return chunk(0x2100, 6, b + tail);
    }
    QByteArray bytes() const {
        QByteArray list = le(3, 4);
        for (const QString &s : {QStringLiteral("instrumenttype"), QStringLiteral("TGA test"), QStringLiteral("proceduresegments"), method, QStringLiteral("proceduresignals"), signalNames}) list += text(s);
        QByteArray stepBytes = le(steps.size(), 4);
        for (const S &s : steps) {
            const bool swap = &s - steps.constData() == swapIdsInStep;
            QList<QByteArray> props{property("caab67d4c226fa4a8ce723e95909709d", 4, text(s.name)), property("00112233445566778899aabbccddeeff", 7, le(1, 4)),
                                    property("a460953bb92a0c4ea7a9260d925b0417", 2, f64(s.start))};
            if (sampleMass > 0) props << property("b96e4b2ca7fdaa4f802e465430223da1", 2, f64(sampleMass));
            QByteArray set = QByteArray(16, 's') + QByteArray(16, '\0') + le(s.arrays.size() + 2, 4);
            const quint32 n = quint32(s.arrays[0].size());
            for (int i = 0; i < s.arrays.size(); ++i) set += signal(swap && i < 2 ? 2 - i : i + 1, s.arrays[i].isEmpty() ? nullptr : &s.arrays[i], quint32(s.arrays[i].size()), false);
            set += signal(99, nullptr, n, true) + signal(98, s.arrays[2].isEmpty() ? nullptr : &s.arrays[2], quint32(s.arrays[2].size()), false, true) + info(0x2109) + "rest";
            stepBytes += chunk(0x2103, stepVersion, QByteArray(16, 'i') + QByteArray(16, '\0') + info(0x21f2) + properties(props) + info(0x21f3) + chunk(0x2104, 4, set) + QByteArray(6, '\0'));
        }
        const QByteArray data = chunk(0x2102, 3, QByteArray(16, 'd') + info(0x21f2) + properties({}) + info(0x21f3) + '\1' + chunk(0x3050, 1, "x") + QByteArray(3, '\0') + chunk(0x2108, 1, stepBytes) + QByteArray(3, '\0'));
        const QByteArray body = chunk(0x2508, 2, chunk(0x2014, 1, list) + "picture") + '\1' + chunk(0x35f1, 6, data + "settings");
        return chunk(0x2500, version, body) + QByteArray(16, 'e');
    }
};

TriFile triTga() {
    TriFile f;
    TriFile::S a{QStringLiteral("Ramp 20,00 °C/min to 600,0000 °C"), 0.5, {}}, b{QStringLiteral("Isothermal 5,0 min"), 1711, {}}, c{QStringLiteral("Ramp 500,00 °C/min to 200,0000 °C"), 0, {}};
    a.arrays.resize(6), b.arrays.resize(6), c.arrays.resize(6);
    for (int i = 0; i <= 2010; ++i) {
        TriFile::S &s = i <= 1710 ? a : b;
        const double t = i + (i <= 1710 ? 0.5 : 0.0), T = i <= 1710 ? 30 + t / 3 : 600.2 - std::exp(-(t - 1710) / 60);   // the hold still settles
        const float v[6] = {float(t), float(T), float(10e-6 * (1 - 0.9 * logistic(T, 430, 8))), 1.7e-3f, 8e-4f, 50.f};
        for (int k = 0; k < 6; ++k) s.arrays[k] << v[k];
    }
    f.steps = {a, b, c};
    return f;
}

void testTrios() {
    Run r;
    QString err;
    auto refused = [&](const QByteArray &b, const char *word, const char *what) {
        err.clear();
        const bool ok = readTaTrios(b, "x", &r, &err);
        check(!ok && err.contains(QLatin1String(word)) && err.count(u'\n') == 0 && r.size() == 0, what);
        if (!ok && !err.contains(QLatin1String(word))) std::printf("  said: %s\n", qUtf8Printable(err));
    };
    const TriFile good = triTga();
    const QByteArray b = good.bytes();
    check(isTaTrios(b) && !isTaQSeries(b), "TRIOS recognised");
    check(!isTaTrios(QByteArray()) && !isTaTrios("Time,Temp\n1,2\n1,2\n1,2\n1,2\n") && !isTaTrios(taSdt().bytes()), "others are not TRIOS");
    check(readTaTrios(b, "x", &r, &err), "TRIOS file read");
    if (!err.isEmpty()) std::printf("  said: %s\n", qUtf8Printable(err));
    check(r.size() == 2011 && r.hasMass() && !r.hasHeatFlow(), "TRIOS points", r.size());
    if (r.size() == 2011) {
        near(r.time[0], 0.5, 1e-6, "TRIOS time");
        near(r.temp[300], 30 + 300.5 / 3, 1e-3, "TRIOS temperature");
        near(r.mass[0], 10, 1e-3, "TRIOS mg");
        near(r.mass.last(), 1, 1e-2, "TRIOS residue");
    }
    near(r.sampleMass, 10, 1e-9, "TRIOS sample mass");
    check(r.segments.size() == 2 && r.segments[0].type == SegmentType::Heating && r.segments[1].type == SegmentType::Isothermal, "TRIOS segments are the method steps", r.segments.size());
    check(!r.segments.isEmpty() && r.segments[0].atmosphere == Atmosphere::Inert && r.purgeGas == "N2" && r.notes.isEmpty(), "one gas on both channels");

    QTemporaryDir dir;
    const QString path = dir.filePath("run.dat");
    {
        QFile f(path);
        check(f.open(QIODevice::WriteOnly) && f.write(b) == b.size(), "write");
    }
    check(readText(path, &r, &err) && r.format.contains("TRIOS"), "by content, not by name");

    TriFile f = good;
    f.method.replace("Channel A (N2)", "Channel A (Air)");
    check(readTaTrios(f.bytes(), "x", &r, &err) && r.segments[0].atmosphere == Atmosphere::Unknown && r.purgeGas == "N2 and Air" && !r.notes.isEmpty(), "a blend of two gases: not stated");
    f = good, f.method += QStringLiteral("; Select Gas 2");
    check(readTaTrios(f.bytes(), "x", &r, &err) && r.segments[0].atmosphere == Atmosphere::Unknown, "an unnamed gas later: not stated");
    f = good, f.method = QStringLiteral("Ramp 20,00 °C/min to 600,0000 °C");
    check(readTaTrios(f.bytes(), "x", &r, &err) && r.segments[0].atmosphere == Atmosphere::Unknown && r.purgeGas.isEmpty(), "no gas named");
    f = good, f.sampleMass = 0;
    check(readTaTrios(f.bytes(), "x", &r, &err) && std::abs(r.sampleMass - 10) < 1e-3 && r.notes.size() == 1, "no sample mass");

    // cut anywhere: always refused; a damaged byte never does harm
    for (qsizetype n = 21; n < b.size(); n += n < 3000 ? 1 : 997) check(!readTaTrios(b.left(n), "x", &r, &err) && r.size() == 0, "any cut is refused", n);
    refused(b.left(b.size() / 2), "incomplete", "cut");
    refused(b + "x", "longer", "bytes after the end");
    for (qsizetype i = 0; i < b.size(); i += i < 6000 ? 1 : 499) {
        QByteArray d = b;
        d[i] = char(d[i] ^ 0xff);
        readTaTrios(d, "x", &r, &err);
    }

    // unknown layouts, and contents that do not fit what the file says
    f = good, f.version = 15;
    refused(f.bytes(), "version", "another file version");
    f = good, f.stepVersion = 7;
    refused(f.bytes(), "unknown layout", "another step version");
    f = good, f.signalNames = "Time; Temperature; Weight";
    refused(f.bytes(), "names 3 signals", "signal names and arrays differ");
    f = good, f.signalNames.replace("Weight", "Heat Flow");
    refused(f.bytes(), "no weight", "DSC");
    f = good, f.signalNames = "Temperature; Time; Weight; a; b; c";
    refused(f.bytes(), "stated start", "names in another order");
    f = good, f.swapIdsInStep = 1;
    refused(f.bytes(), "step 2 are in another order", "signals of a later step in another order");
    f = good, f.signalNames = "Time; Temperature; Weight; Weight; b; c";
    refused(f.bytes(), "more than one signal", "two weights");
    f = good, f.signalNames += QString(20000, u';');
    refused(f.bytes(), "impossibly long", "long signal text");
    f = good, f.method += QString(2000000, u';');
    refused(f.bytes(), "impossibly long", "long method text");
    f = good, f.steps[0].arrays[0][100] = 1;
    refused(f.bytes(), "back in time", "time goes back");
    f = good, f.steps[0].arrays[2][100] = NAN;
    refused(f.bytes(), "not a number", "NaN");
    f = good, f.steps[0].arrays[2].removeLast();
    refused(f.bytes(), "different lengths", "lengths");
    f = good, f.steps[0].start = 60;
    refused(f.bytes(), "stated start", "start of a step");
    f = good, f.steps[0].name.replace("20,00", "10,00");
    refused(f.bytes(), "not by the stated", "rate against the method");
    f = good;
    for (float &T : f.steps[0].arrays[1]) T += 273.15f;
    refused(f.bytes(), "beyond", "kelvin");
    // the same as a cooling ramp from 600 to 30 °C
    f = good, f.method = QStringLiteral("Ramp 20,00 °C/min to 30,0000 °C"), f.steps.resize(1), f.steps[0].name = f.method;
    for (float &T : f.steps[0].arrays[1]) T = 630 - T;
    check(readTaTrios(f.bytes(), "x", &r, &err) && r.segments[0].type == SegmentType::Cooling && r.notes.size() == 1 && r.notes[0].contains("could not confirm"), "cooling ramp from a hot start: unit not checked");
    TriFile g = f;
    for (float &T : g.steps[0].arrays[1]) T += 273.15f;
    refused(g.bytes(), "as if the unit were kelvin", "cooling ramp in kelvin");
    for (float &T : f.steps[0].arrays[1]) T += 150;   // stopped early
    check(readTaTrios(f.bytes(), "x", &r, &err) && r.notes.size() == 1 && r.notes[0].contains("could not confirm"), "no ramp reaches its end: unit not checked");
    f = good, f.steps[1].name = QStringLiteral("Ramp 20,00 °C/min to 30,0000 °C");   // after a ramp that confirms the unit
    for (int i = 0; i < f.steps[1].arrays[1].size(); ++i) f.steps[1].arrays[1][i] = float(303.15 + 297 * std::exp(-i / 30.0));   // slows, stopped at 303 °C
    check(readTaTrios(f.bytes(), "x", &r, &err) && r.notes.isEmpty() && r.segments[1].type == SegmentType::Cooling, "slow cooling, stopped early");
    f = good, f.steps[0].name = QStringLiteral("Ramp 20,00 K/min to 873,15 K");
    check(readTaTrios(f.bytes(), "x", &r, &err) && r.notes.isEmpty(), "ramp stated in kelvin");
    f = good, f.steps[0].name = QStringLiteral("Ramp 36,00 °F/min to 1112,0 °F");
    check(readTaTrios(f.bytes(), "x", &r, &err) && r.notes.isEmpty(), "ramp stated in fahrenheit");
    f = good, f.steps[1].start -= 5;
    refused(f.bytes(), "stated start", "start 5 s off, a point each second");
    f = good;   // a point every 5 s, the first one 4.5 s after the start of the step
    for (QVector<float> &v : f.steps[0].arrays) {
        QVector<float> few;
        for (int i = 4; i < v.size(); i += 5) few << v[i];
        v = few;
    }
    f.steps[0].start = 0;
    check(readTaTrios(f.bytes(), "x", &r, &err) && r.notes.isEmpty(), "slow sampling");
    f = good, f.sampleMass *= 1000;   // all weights in g
    for (TriFile::S &s : f.steps) for (float &m : s.arrays[2]) m *= 1000;
    refused(f.bytes(), "impossible weight", "10 mg in g");
    f = good, f.sampleMass *= 50;
    for (TriFile::S &s : f.steps) for (float &m : s.arrays[2]) m *= 50;
    check(readTaTrios(f.bytes(), "x", &r, &err) && r.notes.size() == 1 && r.notes[0].contains("kg is assumed"), "500 mg: said");
    f = good, f.method.replace("Channel A (N2)", "Gas 2");
    check(readTaTrios(f.bytes(), "x", &r, &err) && r.segments[0].atmosphere == Atmosphere::Unknown, "a named and an unnamed gas: not stated");
    f = good, f.method.replace("(N2)", "(5% H2 in N2)");
    check(readTaTrios(f.bytes(), "x", &r, &err) && r.segments[0].atmosphere == Atmosphere::Unknown && r.purgeGas == "5% H2 in N2", "hydrogen in nitrogen is not inert");
    check(atmosphereFromName("N2") == Atmosphere::Inert && atmosphereFromName("20% O2 in N2") == Atmosphere::Air && atmosphereFromName("CO2") == Atmosphere::Unknown && atmosphereFromName("5% CO in N2") == Atmosphere::Unknown && atmosphereFromName("Nitrogen (Linde Co.)") == Atmosphere::Inert && atmosphereFromName("N2, CO2-free") == Atmosphere::Inert, "gas names");
    f = good, f.sampleMass = 10e-3;
    refused(f.bytes(), "sample mass", "weight against the sample mass");
    f = good, f.steps = {good.steps[2]};
    refused(f.bytes(), "fewer than five", "no data");
}

// An Excel workbook made here: BIFF8 records in an OLE compound file. Texts in the shared table, which is cut into
// records of 40 bytes; numbers in turn as float64, short number, row of numbers and result of a formula.
struct XlsFile {
    struct Sheet {
        QString name;
        QVector<QVector<QVariant>> rows;
    };
    QVector<Sheet> sheets;
    int version = 0x0600;
    bool filePass = false;
    QString stream = QStringLiteral("Workbook");

    static QByteArray le(quint64 v, int n) { return TriFile::le(v, n); }
    static QByteArray f64(double v) { return TriFile::f64(v); }
    static QByteArray rec(int type, const QByteArray &b) { return le(type, 2) + le(b.size(), 2) + b; }
    static QByteArray wide(const QString &s) {
        QByteArray b;
        for (QChar c : s) b += le(c.unicode(), 2);
        return b;
    }
    static QByteArray place(int r, int c) { return le(r, 2) + le(c, 2) + le(15, 2); }
    static quint32 rk(double hundredths) { return quint32(qint32(hundredths) * 4) | 3; }   // an integer, times 1/100

    // the table of texts, a new record each time 40 bytes are full
    static QByteArray sst(const QStringList &texts) {
        QByteArray all, part = le(texts.size(), 4) + le(texts.size(), 4);
        int type = 0xfc;
        auto flush = [&] { all += rec(type, part), part.clear(), type = 0x3c; };
        for (const QString &s : texts) {
            const bool two = std::any_of(s.begin(), s.end(), [](QChar c) { return c.unicode() > 255; }), rich = s.size() % 5 == 0;
            if (part.size() > 36) flush();
            part += le(s.size(), 2) + le((two ? 1 : 0) | (rich ? 8 : 0), 1) + (rich ? le(1, 2) : QByteArray());
            for (QChar c : s) {
                if (part.size() + (two ? 2 : 1) > 40) flush(), part += char(two);
                part += le(c.unicode(), two ? 2 : 1);
            }
            if (rich) part += le(0, 4);
        }
        flush();
        return all;
    }
    QByteArray sheetBytes(const Sheet &s, QStringList *texts) const {
        QByteArray b = rec(0x809, le(version, 2) + le(0x10, 2) + QByteArray(12, '\0'));
        b += rec(0x809, le(version, 2) + le(0x20, 2) + QByteArray(12, '\0')) + rec(0x203, place(0, 0) + f64(99)) + rec(0x0a, {});   // a chart: its cells do not count
        for (int r = 0; r < s.rows.size(); ++r)
            for (int c = 0; c < s.rows[r].size(); ++c) {
                const QVariant &v = s.rows[r][c];
                if (!v.isValid()) continue;
                if (v.typeId() == QMetaType::QString) {
                    if (r == 0) {   // in the cell itself
                        b += rec(0x204, place(r, c) + le(v.toString().size(), 2) + '\1' + wide(v.toString()));
                    } else {
                        if (!texts->contains(v.toString())) *texts << v.toString();
                        b += rec(0xfd, place(r, c) + le(texts->indexOf(v.toString()), 4));
                    }
                    continue;
                }
                const double x = v.toDouble(), h = std::round(x * 100);
                if (r % 2 == 0 && c + 2 == s.rows[r].size() && h / 100 == x && s.rows[r][c + 1] == QVariant(20.0)) {   // two cells in one record, the second a floating number
                    b += rec(0xbd, le(r, 2) + le(c, 2) + le(15, 2) + le(rk(h), 4) + le(15, 2) + le(0x40340000, 4) + le(c + 1, 2));
                    break;
                }
                if (h / 100 == x && std::abs(h) < 1e8) {
                    if (r % 2) b += rec(0x27e, place(r, c) + le(rk(h), 4));
                    else b += rec(0xbd, le(r, 2) + le(c, 2) + le(15, 2) + le(rk(h), 4) + le(c, 2));
                } else if (r % 3) {
                    b += rec(0x203, place(r, c) + f64(x));
                } else {
                    b += rec(0x06, place(r, c) + f64(x) + QByteArray(8, '\0'));
                }
            }
        return b + rec(0x0a, {});
    }
    QByteArray book() const {
        QStringList texts{QStringLiteral("a text that is longer than one record of the table, with µ and Ω")};
        QList<QByteArray> parts;
        for (const Sheet &s : sheets) parts << sheetBytes(s, &texts);
        const QByteArray head = rec(0x809, le(version, 2) + le(5, 2) + QByteArray(12, '\0')) + (filePass ? rec(0x2f, le(1, 2) + QByteArray(52, 'k')) : QByteArray());
        const QByteArray tail = sst(texts) + rec(0x0a, {});
        qsizetype at = head.size() + tail.size();
        for (const Sheet &s : sheets) at += 4 + 8 + 2 * s.name.size();
        QByteArray list;
        for (int i = 0; i < sheets.size(); ++i) {
            list += rec(0x85, le(at, 4) + le(0, 2) + le(sheets[i].name.size(), 1) + '\1' + wide(sheets[i].name));
            at += parts[i].size();
        }
        return head + list + tail + parts.join();
    }
    static QByteArray entry(const QString &name, int type, quint32 child, quint32 start, quint32 size) {
        QByteArray b = wide(name);
        b += QByteArray(64 - b.size(), '\0') + le(2 * name.size() + 2, 2) + char(type) + '\1' + le(0xffffffff, 4) + le(0xffffffff, 4) + le(child, 4);
        return b + QByteArray(36, '\0') + le(start, 4) + le(size, 4) + le(0, 4);
    }
    // sectors: directory, workbook, table; the workbook begins at sector 1
    QByteArray bytes() const {
        QByteArray w = book();
        const qsizetype size = std::max<qsizetype>(w.size(), 4096);
        w += QByteArray((size + 511) / 512 * 512 - w.size(), '\0');
        const int n = int(w.size() / 512);
        int fats = 1;
        while (fats * 128 < 1 + n + fats) ++fats;
        QByteArray fat = le(0xfffffffe, 4);
        for (int i = 1; i <= n; ++i) fat += le(i == n ? 0xfffffffeu : quint32(i + 1), 4);
        for (int i = 0; i < fats; ++i) fat += le(0xfffffffd, 4);
        fat += QByteArray(fats * 512 - fat.size(), '\xff');
        QByteArray h = QByteArray::fromHex("d0cf11e0a1b11ae1") + QByteArray(16, '\0') + le(62, 2) + le(3, 2) + le(0xfffe, 2) + le(9, 2) + le(6, 2) + QByteArray(10, '\0');
        h += le(fats, 4) + le(0, 4) + le(0, 4) + le(4096, 4) + le(0xfffffffe, 4) + le(0, 4) + le(0xfffffffe, 4) + le(0, 4);
        for (int i = 0; i < 109; ++i) h += le(i < fats ? quint32(1 + n + i) : 0xffffffffu, 4);
        const QByteArray dir = entry(QStringLiteral("Root Entry"), 5, 1, 0xfffffffe, 0) + entry(stream, 2, 0xffffffff, 1, quint32(size)) + QByteArray(256, '\0');
        return h + dir + w + fat;
    }
};

// A ramp in N2, four points while the gas is switched, a hold in air; the merged table holds other weights, to tell them apart.
XlsFile xlsTga() {
    XlsFile f;
    XlsFile::Sheet d{QStringLiteral("Details"), {{"Filename", "x"}, {"Operator", "secret person"}, {"Sample name", 7.0},
        {"proceduresegments", "Balance Flow 10 mL/min; Blend Channel B (N2) at 0% with Channel A (N2); Ramp 20,00 °C/min to 600,0000 °C; Blend Channel B (Air) at 100% with Channel A (N2); Isothermal 5,0 min; Data Off "},
        {"[File Parameters]"}, {"Run date", 46000.5}, {"Trios version", "5.1.1"}, {"[Procedure]"}, {"Sample Mass", "10,000 mg"}, {"[Configuration]"}, {"Instrument Type", "TGA test"}}};
    auto table = [](const char *name, const char *title) {
        return XlsFile::Sheet{QString::fromUtf8(name), {{QString::fromUtf8(title)}, {"Time", "Weight", "Weight", "Temperature", "Ramp Rate"}, {"min", "mg", "%", "°C", "°C/min"}}};
    };
    XlsFile::Sheet a = table("Ramp 20,00 °Cmin to 600,0000 °C", "Ramp 20,00 °C/min to 600,0000 °C"), g = table("ir) at 100% with Channel A (N2)", "Blend Channel B (Air) at 100% with Channel A (N2)"),
                   h = table("Isothermal 5,0 min", "Isothermal 5,0 min"), m = table("Merged 1", "Merged 1");
    for (int i = 0; i <= 2010; ++i) {
        const double T = i <= 1710 ? 30 + i / 3.0 : 600.2, w = 9.8 * (1 - 0.7 * logistic(T, 430, 8)) - (i > 1715 ? 2 * (1 - std::exp(-(i - 1715) / 30.0)) : 0);
        XlsFile::Sheet &s = i <= 1706 ? a : i <= 1710 ? g : h;
        QVector<QVariant> row{i / 60.0, w, w / 10 * 100, T};
        if (i <= 1710) row << 20.0;   // no rate during the hold
        s.rows << row;
        row[1] = 5.0;
        m.rows << row;
    }
    f.sheets = {d, h, a, g, m};   // not in the order of time
    return f;
}

void testTriosXls() {
    Run r;
    QString err;
    auto refused = [&](const QByteArray &b, const char *word, const char *what) {
        err.clear();
        const bool ok = readTaTriosXls(b, "x", &r, &err);
        check(!ok && err.contains(QLatin1String(word)) && err.count(u'\n') == 0 && r.size() == 0, what);
        if (!ok && !err.contains(QLatin1String(word))) std::printf("  said: %s\n", qUtf8Printable(err));
    };
    auto notes = [&](const char *word) { return r.notes.join(u' ').contains(QLatin1String(word)); };
    const XlsFile good = xlsTga();
    const QByteArray b = good.bytes();
    check(isXls(b) && !isTaTrios(b) && !isTaQSeries(b), "xls recognised");
    check(!isXls(QByteArray()) && !isXls("Time,Temp\n1,2\n") && !isXls("\tTime\tTemp\n") && !isXls(triTga().bytes()) && !isXls(taSdt().bytes()), "others are not xls");
    QTemporaryDir dir;
    const QString path = dir.filePath("run.dat");
    {
        QFile f(path);
        check(f.open(QIODevice::WriteOnly) && f.write(b) == b.size(), "write");
    }
    err.clear();
    check(readText(path, &r, &err) && r.format.contains("Excel"), "xls export read, by content");
    if (!err.isEmpty()) std::printf("  said: %s\n", qUtf8Printable(err));
    check(r.size() == 2011 && r.hasMass() && !r.massPercent && !r.hasHeatFlow(), "xls points, the merged table not added", r.size());
    if (r.size() == 2011) {
        double worst = 0;
        for (int i = 0; i < 2011; ++i) worst = std::max({worst, std::abs(r.time[i] - i), i <= 1710 ? std::abs(r.temp[i] - 30 - i / 3.0) : 0.0});
        near(worst, 0, 1e-9, "xls numbers of all kinds");
        near(r.mass[0], 9.8, 1e-9, "xls weight of the steps, not of the merged table");
    }
    near(r.sampleMass, 10, 1e-9, "xls sample mass");
    check(r.sample == "7" && r.instrument == "TGA test" && r.measured == "2025-12-09 12:00:00" && r.method.contains("20,00 °C/min"), "xls parameters");
    check(!(r.notes.join(' ') + r.sample + r.method + r.instrument).contains("secret"), "the operator is not read");
    check(r.segments.size() == 2 && r.segments[0].type == SegmentType::Heating && r.segments[1].type == SegmentType::Isothermal && r.segments[1].begin == 1707, "xls segments", r.segments.size());
    check(r.segments.size() == 2 && r.segments[0].atmosphere == Atmosphere::Inert && r.segments[1].atmosphere == Atmosphere::Air && r.purgeGas == "N2, then Air", "inert, then air");
    check(r.notes.size() == 2 && notes("refers to 10.000 mg and is 0.980 times") && notes("switches the gas to Air"), "reference of the weight % and the change of gas said", r.notes.size());

    const auto with = [&](const char *from, const char *to) {
        XlsFile f = good;
        for (auto &s : f.sheets)
            for (auto &row : s.rows)
                for (QVariant &v : row)
                    if (v.typeId() == QMetaType::QString) v = v.toString().replace(QString::fromUtf8(from), QString::fromUtf8(to));
        return f;
    };
    auto read = [&](const XlsFile &f) { return readTaTriosXls(f.bytes(), "x", &r, &err) && !r.segments.isEmpty(); };
    check(read(with("(Air) at 100%", "(Air) at 50%")) && r.segments[0].atmosphere == Atmosphere::Inert && r.segments.last().atmosphere == Atmosphere::Unknown && r.purgeGas == "N2, then Air and N2", "a blend of two kinds: not stated");
    check(read(with("(Air)", "(N2)")) && r.segments[0].atmosphere == Atmosphere::Inert && r.segments.last().atmosphere == Atmosphere::Inert && r.purgeGas == "N2", "the same gas throughout");
    check(read(with("Data Off", "Repeat segment 3 for 2 times")) && r.segments[0].atmosphere == Atmosphere::Unknown && r.purgeGas.isEmpty() && notes("does not show clearly where"), "a loop: the place of the change is not known");
    check(read(with("proceduresegments", "other")) && r.segments[0].atmosphere == Atmosphere::Unknown, "without the method the first gas is not known");
    XlsFile f = good;
    f.sheets = {good.sheets[0], good.sheets[4]};
    check(read(f) && r.mass[0] == 5 && r.segments[0].atmosphere == Atmosphere::Unknown && notes("does not show clearly where"), "only the merged table");
    f = good, f.sheets.removeAt(1);
    check(read(f) && r.size() == 1711 && notes("the merged table 2011"), "a step is missing: said");
    check(read(with("10,000 mg", "Not Available")) && std::abs(r.sampleMass - 9.8) < 1e-9 && notes("Sample mass not in the file"), "xls without a sample mass");
    f = good, f.sheets[0].rows[5][1] = QStringLiteral("12/09/2025 12:00:00");
    check(read(f) && r.measured == "12/09/2025 12:00:00", "a date as text is kept as it is");
    check(read(with("10,000 mg", "0,01 g")) && std::abs(r.sampleMass - 10) < 1e-9, "sample mass in g");
    f = good, f.sheets << XlsFile::Sheet{QStringLiteral("My plot"), {{"note"}, {"a", "b"}}};
    check(read(f) && r.size() == 2011 && notes("My plot"), "a sheet of the user is left out");

    {
        QVector<XlsSheet> sheets;
        check(readXls(b, &sheets, &err) && sheets.size() == 5, "workbook read");
        bool rates = sheets.size() == 5;
        for (int i = 3; rates && i < sheets[2].rows; ++i) rates = sheets[2].cell(i, 4) && sheets[2].cell(i, 4)->number == 20;
        check(rates, "two numbers in one record");
    }
    f = good, f.sheets.removeAt(4), f.sheets.removeAt(3), f.sheets.removeAt(1);
    f.sheets[0].rows[3][1] = f.sheets[0].rows[3][1].toString().replace("Isothermal 5,0 min", f.sheets[1].rows[0][0].toString());
    check(read(f) && r.segments[0].atmosphere == Atmosphere::Unknown && notes("does not show clearly where"), "a table that fits two steps with different gases");
    f = good, f.sheets = {good.sheets[0], good.sheets[4]}, f.sheets[1].rows[0][0] = good.sheets[2].rows[0][0];
    check(read(f) && r.segments[0].atmosphere == Atmosphere::Unknown, "a merged table with the title of the first step");
    f = good, f.sheets = {good.sheets[0], good.sheets[4]}, f.sheets[0].rows[3][1] = "Ramp 20,00 °C/min to 600,0000 °C; Blend Channel B (Air) at 100% with Channel A (N2); Isothermal 5,0 min";
    check(read(f) && r.segments[0].atmosphere == Atmosphere::Unknown, "a gas named only after the ramp");
    f = good, f.sheets[2].rows[0][0] = "Isothermal 5,0 min";
    check(read(f) && r.segments[0].type == SegmentType::Heating, "a ramp named isothermal");
    f = good;   // the gas is changed in two steps, each with a few points
    f.sheets[0].rows[3][1] = f.sheets[0].rows[3][1].toString().replace("; Isothermal", "; Blend Channel B (Air) at 100% with Channel A (Ar); Isothermal");
    XlsFile::Sheet g2 = f.sheets[3];
    g2.name = "gas 2", g2.rows[0][0] = "Blend Channel B (Air) at 100% with Channel A (Ar)", g2.rows.remove(3, 2), f.sheets[3].rows.resize(5);
    f.sheets << g2;
    check(read(f) && r.segments.size() == 2 && r.segments[1].begin == 1707 && r.segments[1].atmosphere == Atmosphere::Air, "two changes of gas belong to the hold", r.segments.size());
    Settings hs;
    const Analysis ha = analyse(r, &hs);
    check(r.segmentsFromFile && ha.tga.holds.size() == 1 && ha.tga.holds[0].gasToAir && ha.tga.holds[0].earlyPct == 0, "xls: loss in air, from the file's limit of the hold");
    if (ha.tga.holds.size() == 1) near(ha.tga.holds[0].lossPct, 200 / 9.8, 0.1, "xls: size of the loss in air");
    f = good, f.sheets[2].rows[3][0] = QVariant();
    refused(f.bytes(), "number is missing", "no first time");

    refused(with("Trios version", "Version").bytes(), "not an export of TA Instruments TRIOS", "foreign workbook with a sheet Details");
    f = XlsFile{}, f.sheets = {{QStringLiteral("Sheet1"), {{"Time", "Weight"}, {1.0, 2.0}}}};
    refused(f.bytes(), "not an export of TA Instruments TRIOS", "foreign workbook");
    refused(with("mg", "lb").bytes(), "unknown unit", "unknown unit");
    refused(with("Ramp Rate", "Temperature").bytes(), "occurs twice", "two temperatures");
    refused(with("10,000 mg", "2,000 mg").bytes(), "does not fit", "sample mass that does not fit");
    f = good, f.sheets[2].rows[500][1] = QVariant();
    refused(f.bytes(), "number is missing", "a gap in the weight");
    f = good, f.sheets[2].rows[500][0] = 0.01;
    refused(f.bytes(), "time goes back", "time goes back");
    f = good, f.filePass = true;
    refused(f.bytes(), "encrypted", "encrypted");
    f = good, f.stream = QStringLiteral("EncryptedPackage");
    refused(f.bytes(), "encrypted", "encrypted package");
    f = good, f.stream = QStringLiteral("Book");
    refused(f.bytes(), "older version", "Excel 5");
    f = good, f.version = 0x0500;
    refused(f.bytes(), "older version", "BIFF5");
    refused(QByteArray::fromHex("0900040000001000") + QByteArray(100, '\0'), "older version", "Excel 2");
    f = good, f.stream = QStringLiteral("WordDocument");
    refused(f.bytes(), "not an Excel workbook", "another compound file");

    // cut anywhere; the tables of sectors are at the end
    for (qsizetype n = 8; n < b.size(); n += n < 2000 ? 7 : 4999) check(!readTaTriosXls(b.left(n), "x", &r, &err) && r.size() == 0, "any cut is refused", n);
    refused(b.left(b.size() / 2), "incomplete", "cut in half");
    // loops: the sector after the third is the second; then the directory
    const qsizetype fat = 512 + 512 * qsizetype(qFromLittleEndian<quint32>(b.constData() + 76));
    QByteArray d = b;
    d.replace(fat + 4 * 3, 4, XlsFile::le(2, 4));
    refused(d, "loop", "sector loop in the workbook");
    d = b, d.replace(fat, 4, XlsFile::le(0, 4));
    refused(d, "loop", "sector loop in the directory");
    d = b, d.replace(512 + 128 + 68, 4, XlsFile::le(1, 4));
    refused(d, "directory", "directory loop");
    // a list of tables that never ends
    d = b, d.replace(44, 4, XlsFile::le(200, 4)), d.replace(68, 4, XlsFile::le(3, 4));
    check(!readTaTriosXls(d, "x", &r, &err), "wrong number of tables");
    // any wrong byte: no crash, and nothing half read
    quint32 seed = 1;
    for (int i = 0; i < 400; ++i) {
        d = b;
        for (int k = 0; k < 3; ++k) {
            seed = seed * 1664525 + 1013904223;
            const qsizetype span = i % 2 ? qsizetype(6000) : b.size();
            d[qsizetype(seed >> 4) % span] = char(seed >> 24);
        }
        const bool ok = readTaTriosXls(d, "x", &r, &err);
        if (!ok && r.size() != 0) check(false, "damaged file left data", i);
    }
}

// a ramp of 10 K/min from 30 to 700 °C (a loss of 80 % near 350 °C), then a hold of 10 min; mass in mg, 5 mg at the start
Run rampThenHold(Atmosphere inRamp, Atmosphere inHold, double lossInHoldPct, double noiseMg = 0.0005) {
    Run r;
    r.sampleMass = 5, r.blankCorrected = Stated::Yes;
    std::mt19937 rng(3);
    const Normal noise{0, noiseMg};
    for (int t = 0; t < 4020 + 600; t += 2) {
        const double T = std::min(700.0, 30 + t / 6.0), burn = t < 4020 ? 0 : 1 - std::exp(-(t - 4020) / 60.0);
        r.time << t, r.temp << T;
        r.mass << 5 * (1 - 0.8 * logistic(T, 350, 8) - lossInHoldPct / 100 * burn) + noise(rng);
    }
    detectSegments(&r);
    if (r.segments.size() == 2) r.segments[0].atmosphere = inRamp, r.segments[1].atmosphere = inHold;
    return r;
}

void testHoldLoss() {
    const auto A = Atmosphere::Air, N = Atmosphere::Inert;
    Settings s;
    const Run r = rampThenHold(N, A, 12);
    const Analysis a = analyse(r, &s);
    check(r.segments.size() == 2 && a.tga.ok && a.tga.steps.size() == 1, "ramp and hold", r.segments.size(), a.tga.steps.size());
    check(a.tga.holds.size() == 1, "loss in air: one row", a.tga.holds.size());
    if (a.tga.holds.size() == 1) {
        const HoldLoss &h = a.tga.holds[0];
        near(h.lossPct, 12, 0.6, "loss in air, from its beginning");
        near(h.residuePct, 8, 0.1, "residue after air");
        near(a.tga.residuePct + h.earlyPct - h.lossPct, h.residuePct, 0.1, "the rows add up");
        check(h.earlyPct > 1 && hasFinding(a.findings, Finding::Note, "last points of the ramp"), "the part counted to the ramp is said", h.earlyPct);
        near(h.temp, 700, 0.1, "temperature of the hold");
        check(h.gasToAir && h.segment == 1 && h.atmosphere == A, "gas changed at the hold");
    }
    check(hasFinding(a.findings, Finding::Note, "mostly carbon") && !hasFinding(a.findings, Finding::Warning, "carbon"), "carbon note");
    check(marks(a.assessment, Mark::Hold, 0, "carbon", 0, "Mostly C, burnt in air"), "carbon: a remark at the hold, no warning");
    const QString report = reportText(r, s, a);
    check(report.contains(QStringLiteral("Hold at 700 °C: mass loss 1")), "hold in the report");
    const QByteArray json = runToJson(r, s, a);
    check(json.contains("\"holds\"") && json.contains("\"changedFromInertToAir\": true"), "hold in the run file");
    Run back;
    Settings s2;
    QString err;
    check(runFromJson(json, &back, &s2, &err), "run file with a hold read");
    const Analysis b = analyse(back, &s2);
    check(b.tga.holds.size() == 1 && a.tga.holds.size() == 1 && std::abs(b.tga.holds[0].lossPct - a.tga.holds[0].lossPct) < 1e-9, "the same row again");

    // the ramp's results do not depend on the hold
    const Analysis none = analyse(rampThenHold(N, A, 0), &s);
    check(none.tga.holds.isEmpty() && !hasFinding(none.findings, Finding::Note, "change to air"), "no loss: no row, no note");
    check(none.tga.steps.size() == 1 && a.tga.steps.size() == 1 && none.tga.steps[0].lossPct == a.tga.steps[0].lossPct && none.tga.steps[0].onset == a.tga.steps[0].onset, "steps unchanged");
    const Analysis gain = analyse(rampThenHold(N, A, -5), &s);
    check(gain.tga.ok && gain.tga.holds.isEmpty(), "mass gain in air: no row");
    const Analysis inert = analyse(rampThenHold(N, N, 3), &s);
    check(inert.tga.holds.size() == 1 && !inert.tga.holds[0].gasToAir && !hasFinding(inert.findings, Finding::Note, "carbon"), "hold in nitrogen: a row, no note");
    {   // ramp in air, cooling in inert gas, hold in air: not after an inert ramp
        Run c = rampThenHold(A, A, 3);
        const int from = c.segments[1].begin, mid = from + 40;
        Segment cool = c.segments[1];
        cool.end = mid, cool.type = SegmentType::Cooling, cool.atmosphere = N, c.segments[1].begin = mid;
        c.segments.insert(1, cool);
        const Analysis x = analyse(c, &s);
        check(x.tga.holds.size() == 1 && !x.tga.holds[0].gasToAir, "ramp in air, then inert, then air: no carbon note");
    }
    const Analysis air = analyse(rampThenHold(A, A, 3), &s);
    check(air.tga.holds.size() == 1 && !hasFinding(air.findings, Finding::Note, "carbon"), "air throughout: a row, no note");
    s.tga.minStepPct = 5;
    check(analyse(rampThenHold(N, A, 3), &s).tga.holds.isEmpty(), "below the smallest step: no row");
    s.tga.minStepPct = 0.2;
    const Analysis small = analyse(rampThenHold(N, A, 0.35, 0.0001), &s);   // 0.0175 mg
    check(small.tga.holds.size() == 1 && hasFinding(small.findings, Finding::Note, "too small") && !hasFinding(small.findings, Finding::Note, "mostly carbon"), "small loss is not read as carbon");
    check(marks(small.assessment, Mark::Hold, 0, "gas", Mark::Loss, "Too small to be read as C") && says(small.assessment, "Mass losses", Level::Check, "too small to be read as C", "Use more sample."), "small loss in air: marked at the hold");
    check(analyse(rampThenHold(N, A, 0, 0.02), &s).tga.holds.isEmpty(), "scatter is not a loss");
    s = Settings{};

    // the gas is changed while the ramp goes on (two heating segments): no hold, no such row
    Run two = rampThenHold(N, A, 0);
    two.segments.clear();
    for (int i = 0; i < two.size(); ++i) two.temp[i] = 30 + two.time[i] / 6, two.mass[i] = 5 * (1 - 0.8 * logistic(two.temp[i], 350, 8) - 0.1 * logistic(two.temp[i], 720, 5));
    QVector<int> ids;
    for (double T : two.temp) ids << (T < 690);
    detectSegments(&two, ids);
    check(two.segments.size() == 2 && two.segments[1].type == SegmentType::Heating, "two heating segments", two.segments.size());
    if (two.segments.size() == 2) two.segments[0].atmosphere = N, two.segments[1].atmosphere = A;
    const Analysis t = analyse(two, &s);
    check(t.tga.ok && t.tga.steps.size() == 1 && t.tga.holds.isEmpty() && !hasFinding(t.findings, Finding::Note, "carbon"), "gas changed in the ramp: no hold row");
}

// Peaks with known values that were reported wrong up to 0.1.5. Everything runs over x, the programme temperature along the scan.
struct Curve {
    double rate = 10, from = 50, to = 250, dt = 0.5, dtFar = 0;   // dtFar: sampling away from the peak, 0: the same
    std::function<double(double)> flow = {};                       // endothermic positive, W/g
    std::function<double(double)> lag = {};                        // what the sample's temperature stays behind
    double dense0 = 0, dense1 = 0;                                 // where dt holds
};
Run curveRun(const Curve &c) {
    Run r;
    r.heatFlowPerGram = true, r.exoUp = Stated::No;
    double x = c.from;
    for (double t = 0; x <= c.to;) {
        r.time << t, r.temp << x - (c.lag ? c.lag(x) : 0), r.heatFlow << c.flow(x);
        const double d = c.dtFar > 0 && (x < c.dense0 || x > c.dense1) ? c.dtFar : c.dt;
        t += d, x += d * c.rate / 60;
    }
    detectSegments(&r);
    return r;
}
double bell(double x, double c, double s) { return std::exp(-0.5 * (x - c) * (x - c) / s / s) / (s * std::sqrt(2 * kPi)); }
double area(double x, double c, double s) { return 0.5 * std::erfc(-(x - c) / (s * std::sqrt(2.0))); }
DscSettings endoUp(BaselineKind b) {
    DscSettings s;
    s.exoUp = false, s.baseline = b;
    return s;
}

void testNumbers() {
    const double beta = 10.0 / 60;
    {   // sampled densely in the peak, sparsely beside it: the 5 K beside the window were 40 K, with another peak in them
        Curve c;
        c.dt = 0.25, c.dtFar = 4, c.dense0 = 130, c.dense1 = 170;
        c.flow = [&](double x) { return 0.2 + 0.0005 * x + beta * (50 * bell(x, 150, 3) + 60 * bell(x, 95, 4)); };
        const DscPeak p = analysePeak(curveRun(c), Window{0, 132, 168}, endoUp(BaselineKind::Sigmoidal));
        near(p.enthalpy, 50, 0.5, "uneven sampling: enthalpy (1 %)");
        check(!p.tangentLeftOut, "uneven sampling: the straight baseline beside the peak is used");
        // the sampling changes on the flank
        c.dense0 = 147.5, c.dense1 = 153, c.dt = 0.5, c.dtFar = 5;
        c.flow = [&](double x) { return beta * 50 * bell(x, 150, 3); };
        near(analysePeak(curveRun(c), Window{0, 132, 168}, endoUp(BaselineKind::Linear)).onset, 144, 0.3, "uneven sampling: onset");
    }
    // a narrow peak, as of a pure metal: a straight rise from 156.6 °C, then a decay; 2 K of smoothing put the onset too low
    for (double rise : {0.6, 1.0, 1.5}) {
        Curve c;
        c.dt = 0.2, c.from = 120, c.to = 190;
        const double on = 156.6, top = 156.6 + rise, tau = 0.4 * rise, high = 28.5 / (rise / 2 + tau) * beta;
        c.flow = [=](double x) { return x < on ? 0 : x < top ? high * (x - on) / rise : high * std::exp(-(x - top) / tau); };
        const DscPeak p = analysePeak(curveRun(c), Window{0, 150, 165}, endoUp(BaselineKind::Linear));
        near(p.enthalpy, 28.5, 0.3, "narrow peak: enthalpy");
        near(p.onset, on, 0.05, "narrow peak: onset");
        // the same on a sample whose temperature turns back while it melts
        c.lag = [=](double x) { return x < on ? 0.0 : x < top ? 1.8 * (x - on) : 1.8 * rise * std::exp(-(x - top) / rise); };
        near(analysePeak(curveRun(c), Window{0, 150, 165}, endoUp(BaselineKind::Linear)).onset, on, 0.15, "temperature turning back: onset");
    }
    {   // the window begins on the tail of an event of the other sign: no first peak
        Curve c;
        c.dt = 0.1;
        c.flow = [=](double x) { return 0.2 + beta * 20 * bell(x, 150, 4.8) - 0.055 * std::exp(-0.5 * std::pow((x - 120) / 2, 2)); };
        const DscPeak p = analysePeak(curveRun(c), Window{0, 121, 178}, endoUp(BaselineKind::Linear));
        check(!p.overlapping, "a tail at the window's end is no peak");
        near(p.onset, 140.4, 2, "a tail at the window's end: onset");
    }
    for (double second : {50.0, 40.0}) {   // two peaks of about the same height: the outer flanks are the steepest, still said
        Curve c;
        c.flow = [=](double x) { return 0.2 + beta * (50 * bell(x, 150, 2) + second * bell(x, 156, 2)); };
        check(analysePeak(curveRun(c), Window{0, 135, 170}, endoUp(BaselineKind::Linear)).overlapping, "two peaks of about the same height: said", second);
    }
    // a second peak on either side in the same window: the onset was that of the largest peak, the endset, too
    for (double other : {130.0, 170.0}) {
        Curve c;
        c.flow = [=](double x) { return 0.2 + beta * (60 * bell(x, 150, 4) + 20 * bell(x, other, 4)); };
        const DscPeak p = analysePeak(curveRun(c), Window{0, other < 150 ? 105.0 : 125.0, other < 150 ? 175.0 : 195.0}, endoUp(BaselineKind::Linear));
        near(p.enthalpy, 80, 0.4, "two peaks in the window: enthalpy of both");
        near(p.peakT, 150, 0.2, "two peaks in the window: peak");
        near(p.onset, std::min(other, 150.0) - 8, 0.4, "two peaks in the window: onset of the first");
        near(p.endset, std::max(other, 150.0) + 8, 0.4, "two peaks in the window: endset of the last");
#ifndef OLDCORE
        check(p.overlapping, "two peaks in the window: said");
        Settings s;
        s.dsc.exoUp = false, s.autoPeaks = false, s.peakWindows = {p.window};
        check(marks(analyse(curveRun(c), &s).assessment, Mark::Peak, 0, "overlap", 0, "onset of the first"), "two peaks in the window: at the number");
        for (const Window &one : {Window{0, 125, 175}, Window{0, 142, 160}}) {
            c.flow = [=](double x) { return 0.2 + beta * 60 * bell(x, 150, 4); };
            check(!analysePeak(curveRun(c), one, endoUp(BaselineKind::Linear)).overlapping, "one peak is one peak");
        }
#endif
    }
    // sigmoidal baseline: a steep heat flow with a step in Cp under the peak. Both lines beside the window are good, both were refused
    for (double slope : {0.01, -0.01}) {
        const double high = beta * 60 * bell(150, 150, 4);
        Curve c;
        c.flow = [=](double x) { return 2 + high * slope * x + 0.08 * high * area(x, 150, 4) + beta * 60 * bell(x, 150, 4); };
        const DscPeak p = analysePeak(curveRun(c), Window{0, 135, 175}, endoUp(BaselineKind::Sigmoidal));
        near(p.enthalpy, 60, 0.6, "steep baseline with a step: enthalpy (1 %)");
        near(p.onset, 142, 0.2, "steep baseline with a step: onset");
        check(!p.tangentLeftOut, "steep baseline with a step: its lines are used");
        // the window reaches to the start of the segment: no line before the peak, so the slope of the one after it
        c.from = 135.1;
        near(analysePeak(curveRun(c), Window{0, 135, 175}, endoUp(BaselineKind::Sigmoidal)).enthalpy, 60, 1.2, "nothing before the window: enthalpy (2 %)");
    }
    {   // a small bump just before the window lifts the line fitted there: the baseline left the signal at the window's end
        Curve c;
        const double high = beta * 60 * bell(150, 150, 4);
        c.flow = [=](double x) { return 0.2 + beta * 60 * bell(x, 150, 4) + 0.12 * high * std::exp(-0.5 * (x - 132.5) * (x - 132.5) / 0.64); };
        near(analysePeak(curveRun(c), Window{0, 135, 175}, endoUp(BaselineKind::Sigmoidal)).enthalpy, 60, 1.2, "bump beside the window: enthalpy (2 %)");
        // a slope beside the window that happens to be that of the line between its ends
        const double wide = 30, step = 0.25 * high;
        c.flow = [=](double x) { return 0.2 + beta * 60 * bell(x, 150, 4) + step * area(x, 150, 4) + (x < 135 ? step / wide * (x - 135) : 0); };
        const DscPeak p = analysePeak(curveRun(c), Window{0, 135, 165}, endoUp(BaselineKind::Sigmoidal));
        near(p.enthalpy, 60, 1.2, "slope like the chord beside the window: enthalpy (2 %)");
#ifndef OLDCORE
        // a curved baseline: the curve cannot tell the area, and the program says so at the number
        c.flow = [=](double x) { return 0.2 + beta * 60 * bell(x, 150, 4) + 0.05 * high * (x - 150) * (x - 150) / 400; };
        Settings s;
        s.dsc.exoUp = false, s.autoPeaks = false, s.peakWindows = {Window{0, 130, 170}};
        check(marks(analyse(curveRun(c), &s).assessment, Mark::Peak, 0, "baseline", Mark::Heat, "uncertain by about"), "curved baseline: said at the enthalpy");
#endif
    }
    // the step in Cp is above minus below the transition on heating and on cooling; enthalpy on cooling without a time column
    for (bool cool : {false, true}) {
        const double sg = cool ? -1 : 1;
        Run r;
        r.heatFlowPerGram = true, r.exoUp = Stated::No;
        for (double t = 0; t <= 600; t += 0.5) {
            const double T = 100 + sg * (t - 300) * beta;
            r.time << t, r.temp << T, r.heatFlow << sg * beta * (1.2 + 0.3 * logistic(T, 100, 1.5));
        }
        detectSegments(&r);
        near(analyseGlass(r, Window{0, 70, 130}, endoUp(BaselineKind::Linear)).deltaCp, 0.3, 0.015, cool ? "dCp on cooling" : "dCp on heating");
        for (int i = 0; i < r.size(); ++i) r.heatFlow[i] = sg * beta * 40 * bell(r.temp[i], 100, 3);
        r.time.clear();
        near(analysePeak(r, Window{0, 80, 120}, endoUp(BaselineKind::Linear)).enthalpy, sg * 40, 0.4, "no time column: sign and size of the enthalpy");
    }
}

// polystyrene and PVC on silica: amounts, a missing polymer, the basis, hints from the name, shoulders
void testCompose() {
    SimMixture ps, pvc, m, odd, none;
    ps.wt[0] = 100, pvc.wt[1] = 100, m.wt[0] = 3, m.wt[1] = 2, m.rate = odd.rate = none.rate = 5;
    odd.extraPct = 3, odd.extraC = 500, odd.extraWidth = 9;
    const QVector<Reference> refs{{"Polystyrene", simulateMixture("Polystyrene", ps, 2)}, {"PVC", simulateMixture("PVC", pvc, 3)}};
    const Run blend = simulateMixture("blend", m, 4);
    const Composition q = compose(blend, refs), z = compose(simulateMixture("filler", none, 5), refs);
    check(q.ok && z.ok, "composition: both answered");
    near(q.parts[0].wt, 3, 0.3, "polystyrene, 5 against 10 K/min");
    near(q.parts[1].wt, 2, 0.3, "PVC, two steps and its residue counted");
    check(q.parts[0].found && q.parts[1].found && !z.parts[0].found && !z.parts[1].found, "found where it is, not in the filler alone");
    check(amountText(z, 0).startsWith("below") && composeText({q, z}).contains("filler") && toJson({q, z})["samples"].toArray().size() == 2, "several samples: one composition each");
    // a material that decomposes over twice the range of its reference: no limit below what is there
    for (double broad : {1.5, 2.0, 2.5})
        for (unsigned seed = 1; seed <= 6; ++seed) {
            SimMixture wide = m;
            wide.energyFactor = 1 / broad, wide.matrixShiftK = 6. * seed - 21;
            const Composition w = compose(simulateMixture("wide", wide, seed), refs);
            for (int k = 0; k < 2; ++k) check(w.ok && (w.parts[k].found || w.parts[k].ceiling > wide.wt[k]), "broader than the reference: the limit holds");
        }
    const Composition o = compose(simulateMixture("odd", odd, 6), refs);
    check(o.ok && !o.spans && !o.parts[0].found && !o.parts[1].found, "a loss of another kind: limits only");
    const Composition twice = compose(blend, {refs[0], refs[0]});
    check(!twice.ok || !twice.alike.isEmpty(), "the same reference twice cannot be told apart");
    if (twice.ok) for (int k = 0; k < 2; ++k) check(!twice.parts[k].found && twice.parts[k].shared && twice.parts[k].ceiling > 3 && amountText(twice, k).startsWith("0–"), "neither of the two has an amount of its own, only the sum");
    check(!compose(blend, {}).ok, "no references: no result");
    TgaSettings b;
    check(setBasis("final", &b) && b.basisName() == "the final mass" && !setBasis("wet", &b), "basis words");
    near(analyseTga(blend, b).residuePct, 100, 0.1, "final mass: 100 % at the end");
    Run n = blend;
    n.name = "blend dried in air - 5Kpermin N2";
    for (Segment &g : n.segments) g.atmosphere = Atmosphere::Unknown;
    check(nameHint(n).gas == Atmosphere::Inert && nameHint(n).gasWord == "N2" && analyseTga(n).steps[0].atmosphere == Atmosphere::Unknown, "gas offered from the name, not used");
    SimMixture two;
    two.wt[0] = 4, two.wt[2] = 0, two.extraPct = 2, two.extraC = 370, two.extraWidth = 10;
    int inner = 0;
    for (const Step &s : analyseTga(simulateMixture("two", two, 7)).steps) inner += 1 + int(s.inner.size());
    check(inner >= 2, "a double loss is listed as such", inner);
    for (int k : {0, 3}) {
        SimMixture one;
        one.wt[k] = 5;
        for (const Step &s : analyseTga(simulateMixture("one", one, 8 + k)).steps) check(s.inner.isEmpty(), "one reaction has no shoulder", k);
    }
}

// losses as steps {%, °C, width K} at 10 K/min; with drying: 30 to 150 °C, 30 min there, cooled, then the main heating
struct Loss { double pct, T, w; };
Run lossRun(const char *name, const QVector<Loss> &losses, double water = 0, bool drying = false) {
    Run r;
    r.name = name, r.format = "simulated", r.sampleMass = 10;
    std::mt19937 rng(7);
    double t = 0, wet = 1;
    const auto put = [&](double T, double dt) {
        double m = 100 - (drying ? water * (1 - wet) : 0);
        for (const Loss &l : losses) m -= l.pct / (1 + std::exp(-(T - l.T) / l.w));
        r.time << t, r.temp << T, r.mass << (m + 0.02 * (double(rng()) / 4294967296. - 0.5)) / 10;
        t += dt;
    };
    if (drying) {
        for (double T = 30; T < 150; T += 0.2) put(T, 1.2);
        for (int i = 0; i < 900; ++i) wet *= 0.99, put(150, 2);
        for (double T = 150; T > 60; T -= 0.4) put(T, 1.2);
    }
    for (double T = drying ? 60 : 30; T <= 760; T += 0.2) put(T, 1.2);
    detectSegments(&r);
    for (Segment &g : r.segments) g.atmosphere = Atmosphere::Inert;
    return r;
}

void testComposeSteps() {
    const Reference pvc{"PVC", lossRun("PVC", {{58, 290, 7}, {25, 460, 10}})}, eva{"EVA", lossRun("EVA", {{38, 350, 7}, {61, 470, 7}})};
    {   // two steps, less sharp in the sample: the limit counts both
        const Composition c = compose(lossRun("wide", {{5.8, 285, 17}, {2.5, 455, 25}, {3.8, 360, 17}, {6.1, 470, 17}}), {pvc, eva});
        for (int k = 0; k < 2; ++k) {
            check(c.ok && (c.parts[k].found || c.parts[k].ceiling >= 10), "two steps: the limit holds", c.ok ? c.parts[k].ceiling : -1);
            check(c.ok && c.parts[k].fromT < (k ? 330 : 270) && c.parts[k].toT > 480, "two steps: the range holds both", c.ok ? c.parts[k].toT : -1);
        }
        const Composition alone = compose(lossRun("alone", {{5.8, 290, 7}, {2.5, 460, 10}}), {pvc});
        check(alone.ok && alone.toT > 520 && alone.parts[0].found, "two steps alone: the fit runs over both", alone.toT);
        if (alone.ok) near(alone.parts[0].wt, 10, 0.6, "two steps: the amount");
        Run ends = lossRun("ends", {{5.8, 290, 7}, {2.5, 460, 10}});   // the run stops between the steps
        const int n = int(std::lower_bound(ends.temp.begin(), ends.temp.end(), 400) - ends.temp.begin());
        ends.time.resize(n), ends.temp.resize(n), ends.mass.resize(n), ends.segments.clear();
        detectSegments(&ends);
        const Composition e = compose(ends, {pvc});
        check(e.ok && (e.parts[0].found ? std::abs(e.parts[0].wt - 10) < 1 : e.parts[0].ceiling >= 10), "the first step is enough for an amount", e.ok ? e.parts[0].wt : -1);
    }
    {   // a dominating polymer without a reference: what it gives to one reference is not taken from the limit of another
        const Reference a{"A", lossRun("A", {{99, 390, 7}})}, b{"B", lossRun("B", {{99, 440, 7}})};
        for (double at : {400., 405., 410., 415., 420.})
            for (double w : {8., 11., 14.}) {
                const Composition c = compose(lossRun("unknown", {{70, at, w}, {9.9, 440, 10}}), {a, b});
                check(c.ok && (c.parts[1].found || c.parts[1].ceiling >= 10), "a dominating unknown: the limit of the other holds", c.ok ? c.parts[1].ceiling : -1);
                if (c.ok && !c.parts[0].found && !c.parts[1].found) check(c.parts[1].ceiling > 40, "nothing found: nothing is taken from the limit", c.parts[1].ceiling);
            }
    }
    {   // the loss that a reference takes only for a moment (then: a reference is missing) counts in the limit of the one like it
        const Reference b{"B", lossRun("B", {{99, 440, 7}})}, like{"C", lossRun("C", {{99, 460, 8}})};
        for (double w : {14., 18.})
            for (const auto &refs : {QVector<Reference>{b, like}, QVector<Reference>{like, b}}) {
                const Composition c = compose(lossRun("unknown beside", {{w < 16 ? 35. : 25., 550, w}, {9.9, 440, 9}}), refs);
                for (int k = 0; k < 2; ++k) check(c.ok && !c.parts[k].found && c.parts[k].ceiling >= (refs[k].name == "B" ? 10 : 0), "a reference is missing: the limits of both alike hold", c.ok ? c.parts[k].ceiling : -1);
            }
    }
    {   // alike in shape, another residue: the loss is known, the amount only as a range
        const Reference pure{"PS", lossRun("PS", {{99.5, 455, 7}})}, filled{"PS filled", lossRun("PS filled", {{69.7, 455, 7}})};
        for (const auto &refs : {QVector<Reference>{pure, filled}, QVector<Reference>{filled, pure}}) {
            const Composition c = compose(lossRun("30 % filled", {{20.9, 455, 7}}), refs);
            check(c.ok && c.alike.size() == 1, "alike with another residue: only the sum");
            if (!c.ok || c.alike.isEmpty()) continue;
            const Alike &x = c.alike[0];
            near(x.lossPct, 20.9, 0.5, "their loss together");
            check(x.lossSd < 1.5 && x.wtFrom <= 21 && x.wtFrom > 18 && x.wtTo >= 30 && x.wtTo < 34, "the range of the amount holds both ends", x.wtTo);
            for (const Amount &p : c.parts) check(p.ceiling <= x.wtTo + 1.5, "the limits in the table fit the range", p.ceiling);
        }
    }
    {   // dried first, then heated: the dry mass is that of the main heating
        const Reference pa{"PA", lossRun("PA", {{97, 440, 8}})};
        TgaSettings dry, at120;
        setBasis("dry", &dry), setBasis("120", &at120);
        const Run wet = lossRun("dried first", {{38.8, 440, 8}}, 8, true);   // 40 of the 92 that stay
        for (double T : {110., 130., 145.}) {   // the flattest place, inside the range of the drying step
            Run flat = wet;
            for (int i = flat.segments[mainHeating(flat)].begin; i < flat.size(); ++i) flat.mass[i] += 1e-4 * std::abs(flat.temp[i] - T);
            near(analyseTga(flat, dry).refMass, 9.2, 0.015, "dry mass after the drying step");
        }
        near(analyseTga(wet, at120).refMass, 9.2, 0.01, "mass at 120 °C: of the main heating");
        ComposeSettings s;
        s.basis = dry;
        const Composition c = compose(wet, {pa}, s);
        check(c.ok && c.parts[0].found, "dried first: found");
        if (c.ok) near(c.parts[0].wt, 40 / 0.92, 1, "wt% of the dry mass");
    }
}

// what a second review found: limits that could fall below what is there
void testComposeReview() {
    {   // 1: two alike, part of one decomposes as a shoulder beyond its reference: the limit is not cut to their fitted sum
        const Reference a{"A", lossRun("A", {{99, 455, 7}})}, b{"B", lossRun("B", {{99, 458, 8}})};
        const Composition c = compose(lossRun("shoulder", {{10, 455, 7}, {8, 500, 6}}), {a, b});
        check(c.ok && (c.parts[0].found ? std::abs(c.parts[0].wt - 18) < 2 * c.parts[0].sd : c.parts[0].ceiling >= 18), "alike: the limit holds the shoulder", c.ok ? c.parts[0].ceiling : -1);
        for (const Alike &x : c.alike)
            if (x.sum) for (const Amount &p : c.parts) check(p.ceiling <= x.wtTo + 1e-9, "alike: the sum's range holds the limits", x.wtTo);
    }
    {   // 2: the range starts after the main step of a reference: no amount from the tail
        const Reference ath{"ATH", lossRun("ATH", {{32, 280, 8}, {3, 430, 25}})}, poly{"PS", lossRun("PS", {{99, 465, 7}})};
        ComposeSettings s;
        s.from = 350;
        const Composition c = compose(lossRun("late start", {{20, 465, 7}, {1, 430, 25}}), {ath, poly}, s);
        check(!c.ok || !c.parts[0].found, "range after the main step: no amount from the tail", c.ok ? c.parts[0].wt : -1);
    }
    {   // 3: a sharp reference, the fit pulled to one end of its shift by a shoulder: the window reaches the other end
        const Reference k{"K", lossRun("K", {{99, 565, 2}})};
        const Composition c = compose(lossRun("pulled", {{3, 545, 2}, {5, 585, 12}}), {k});
        check(c.ok && c.parts[0].toT >= 600 && c.parts[0].ceiling >= 5, "the limit window covers the whole shift range", c.ok ? c.parts[0].toT : -1);
    }
    {   // 4: in % without the sample mass and without a blank: the drift allowance of a small sample, and said so
        const Reference poly{"PS", lossRun("PS", {{99, 465, 7}})};
        Run r = lossRun("percent", {{0.2, 465, 7}, {-0.12, 470, 15}});   // a gain within what 5 mg can show without a blank
        for (double &m : r.mass) m *= 10;
        r.massPercent = true, r.sampleMass = NAN;
        const Composition c = compose(r, {poly});
        const Amount *p = c.ok ? &c.parts[0] : nullptr;
        check(p && (p->found ? 0.2 <= p->wt + 2 * p->sd : p->ceiling >= 0.2), "no sample mass: the drift still counts", p ? p->ceiling : -1);
        check(c.remarks.join(' ').contains("sample mass is not known"), "no sample mass: said");
    }
}

// Calculations against published formulas and a standard compound (synthetic, noise-free where the exact value is known)
bool kCalcPrint = false;   // true: every value printed beside the expected one
void calc(const char *what, double program, double expected, double tol) {
    if (kCalcPrint) std::printf("FAIL CALC %s: program %.6g, expected %.6g\n", what, program, expected);
    near(program, expected, tol, what);
}
void testCalcCheck() {
    // Savitzky and Golay (1964), 5 points, quadratic: smoothing (-3, 12, 17, 12, -3)/35, first derivative (-2, -1, 0, 1, 2)/10
    QVector<double> imp(21, 0.0);
    imp[10] = 1;
    const QVector<double> s0 = savitzkyGolay(imp, 5, 2, 0), s1 = savitzkyGolay(imp, 5, 2, 1);
    calc("SG smoothing weight 0", s0[10], 17. / 35, 1e-12);
    calc("SG smoothing weight 1", s0[11], 12. / 35, 1e-12);
    calc("SG smoothing weight 2", s0[12], -3. / 35, 1e-12);
    calc("SG derivative weight -1", s1[11], -1. / 10, 1e-12);
    calc("SG derivative weight -2", s1[12], -2. / 10, 1e-12);

    // calcium oxalate monohydrate, noise-free logistic steps: losses 12.33, 19.17, 30.12 %, CaO 38.38 %
    {
        const double L[] = {12.33, 19.17, 30.12}, C[] = {170, 500, 760}, W[] = {5, 8, 14};
        Run r;
        r.sampleMass = 10;
        for (double t = 0; t <= 6000; t += 1) {
            const double T = 30 + t / 6;
            double f = 1;
            for (int k = 0; k < 3; ++k) f -= L[k] / 100 * logistic(T, C[k], W[k]);
            r.time << t, r.temp << T, r.mass << 10 * f;
        }
        detectSegments(&r);
        const TgaResult g = analyseTga(r);
        check(g.ok && g.steps.size() == 3, "oxalate: three steps", g.steps.size());
        for (int k = 0; k < std::min<int>(3, g.steps.size()); ++k) {
            calc("oxalate loss, plateau to plateau", g.steps[k].lossPct, L[k], 0.002 * L[k]);
            calc("oxalate onset (logistic: c - 2w)", g.steps[k].onset, C[k] - 2 * W[k], 1);
            calc("oxalate endset (c + 2w)", g.steps[k].endset, C[k] + 2 * W[k], 1);
            calc("oxalate DTG peak T", g.steps[k].peakT, C[k], 0.5);
            // a narrow step is smoothed over a third of its width: -0.603 for -0.617 %/K at w = 5 K (-2 %; 0.1.9: -0.587)
            calc("oxalate DTG peak (-L/4w)", g.steps[k].dtgPeak, -L[k] / (4 * W[k]), 0.03 * L[k] / (4 * W[k]));
            double left = 100;
            for (int j = 0; j <= k; ++j) left -= L[j];
            calc("oxalate residue after the step", g.steps[k].residuePct, left, 0.05);
        }
        calc("oxalate drift before the first step (none)", g.driftPct, 0, 0.01);
        calc("oxalate residue", g.residuePct, 100 - 12.33 - 19.17 - 30.12, 0.05);
    }
    {   // the program's simulated run, with noise
        const TgaResult g = analyseTga(simulateTga(Atmosphere::Inert));
        const double L[] = {12.33, 19.17, 30.12};
        for (int k = 0; k < std::min<int>(3, g.steps.size()); ++k) calc("simulated oxalate loss", g.steps[k].lossPct, L[k], 0.01 * L[k]);
        calc("simulated oxalate residue", g.residuePct, 38.38, 0.05);
        // the DTG of a narrow step is smoothed less (0.1.10); the steps and losses are those of 0.1.9 to the last digit
        const double L19[] = {12.2860223571, 19.1895919122, 30.0918668418};
        check(g.steps.size() == 3, "simulated oxalate: three steps", g.steps.size());
        for (int k = 0; k < std::min<int>(3, g.steps.size()); ++k) near(g.steps[k].lossPct, L19[k], 1e-9, "simulated oxalate loss as in 0.1.9");
        near(g.driftPct, 0.00738250833793, 1e-12, "simulated oxalate drift as in 0.1.9");
    }
    {   // a narrow step: logistic, 12.33 % over w = 3 and 5 K at 170 °C; its DTG peak is -L/(4w). With the 10 K window
        // of 0.1.9: -0.905 for -1.028 (-12 %) and -0.587 for -0.617 %/K (-5 %); smoothed over a third of its width: -2.3 %
        std::mt19937 rng(11);
        const Normal nd{0, 0.01};
        for (const double W : {3.0, 5.0}) {
            for (const bool noisy : {false, true}) {
                Run r;
                for (double t = 0; t <= 3000; t += 1) {
                    const double T = 30 + t / 6;
                    r.time << t, r.temp << T, r.mass << 10 * (1 - 0.1233 * logistic(T, 170, W) + (noisy ? nd(rng) / 100 : 0));
                }
                detectSegments(&r);
                const TgaResult g = analyseTga(r);
                check(g.ok && g.steps.size() == 1, "narrow step: one step", g.steps.size());
                if (g.steps.size() != 1) continue;
                const double peak = -12.33 / (4 * W);
                calc(noisy ? "narrow step, noisy: DTG peak (-L/4w)" : "narrow step: DTG peak (-L/4w)", g.steps[0].dtgPeak, peak, (noisy ? 0.04 : 0.03) * -peak);
                calc("narrow step: loss", g.steps[0].lossPct, 12.33, noisy ? 0.05 : 0.002 * 12.33);
                calc("narrow step: DTG drawn through its peak", g.dtg[g.steps[0].peak], g.steps[0].dtgPeak, 1e-12);
            }
        }
        {   // two sharp steps 5.6 K apart, found as one with the full window: the narrow DTG would put a valley at its peak,
            // so the step keeps the full window's DTG, and the reported peak is a peak of the curve drawn
            Run r;
            for (double t = 0; t <= 9000; t += 1) {
                const double T = 30 + t / 10;
                r.time << t * 0.6, r.temp << T, r.mass << 10 * (1 - 0.05 * logistic(T, 167.2, 0.25) - 0.05 * logistic(T, 172.8, 0.25));
            }
            detectSegments(&r);
            const TgaResult g = analyseTga(r);
            for (const Step &st : g.steps) {
                const int k = st.peak;
                check(k > 0 && k + 1 < g.dtg.size() && std::abs(g.dtg[k]) >= std::abs(g.dtg[k - 1]) && std::abs(g.dtg[k]) >= std::abs(g.dtg[k + 1]),
                      "two sharp steps: the DTG peak is a peak of the curve", st.peakT);
                check(!std::isfinite(st.onset) || !std::isfinite(st.endset) || (st.onset < st.peakT && st.peakT < st.endset),
                      "two sharp steps: onset < peak < endset", st.onset, st.endset);
            }
        }
        // a flat run with mass noise: no step, and the DTG keeps its full window everywhere
        Run r;
        for (double t = 0; t <= 6000; t += 1) r.time << t, r.temp << 30 + t / 6, r.mass << 10 * (1 + nd(rng) / 100);
        detectSegments(&r);
        const TgaResult g = analyseTga(r);
        check(g.ok && g.steps.isEmpty(), "flat noisy run: no step", g.steps.size());
    }
    {   // DTG noise: white mass noise sigma (%), 2h+1 points dT apart: sigma / sqrt(sum u^2) / dT
        std::mt19937 rng(7);
        const Normal nd{0, 0.01};
        Run r;
        for (double t = 0; t <= 6000; t += 1) r.time << t, r.temp << 30 + t / 6, r.mass << 10 * (1 + nd(rng) / 100);
        detectSegments(&r);
        const TgaResult g = analyseTga(r);
        const int h = g.window / 2;
        double su = 0;
        for (int u = -h; u <= h; ++u) su += double(u) * u;
        const double expect = 0.01 / std::sqrt(su) / (1. / 6);
        QVector<double> d;
        for (int i = 200; i < r.size() - 200; ++i) d << g.dtg[i];
        calc("DTG noise (formula)", g.dtgNoise, expect, 0.1 * expect);
        calc("DTG noise (scatter of the DTG)", robustSigma(d), expect, 0.1 * expect);
    }
    {   // DSC: a metal-like peak, indium 28.62 J/g, onset 156.6 °C (straight rise, exponential decay)
        const double beta = 10.0 / 60, on = 156.6, rise = 1.0, top = on + rise, tau = 0.4, high = 28.62 / (rise / 2 + tau) * beta;
        Curve c;
        c.dt = 0.2, c.from = 120, c.to = 190;
        c.flow = [=](double x) { return 0.05 + (x < on ? 0 : x < top ? high * (x - on) / rise : high * std::exp(-(x - top) / tau)); };
        const DscPeak p = analysePeak(curveRun(c), Window{0, 150, 165}, endoUp(BaselineKind::Linear));
        calc("indium enthalpy J/g", p.enthalpy, 28.62, 0.1);
        calc("indium onset", p.onset, on, 0.05);
        Run m = curveRun(c);   // the same in mW on a 5 mg sample: mW / mg = W/g
        m.heatFlowPerGram = false, m.sampleMass = 5;
        for (double &v : m.heatFlow) v *= 5;
        calc("indium enthalpy from mW and mg", analysePeak(m, Window{0, 150, 165}, endoUp(BaselineKind::Linear)).enthalpy, 28.62, 0.1);
    }
    {   // glass transition: dCp 0.30 J/(g K) at 100 °C, 10 K/min, sloped lines; midpoint (half step height) at 100 °C;
        // an erf step of sigma 2 K: the tangent at the inflection meets the lines sqrt(2 pi) sigma / 2 = 2.51 K from it
        const double beta = 10.0 / 60;
        Curve c;
        c.from = 40, c.to = 160, c.dt = 0.5;
        c.flow = [=](double x) { return beta * (1.2 + 0.002 * (x - 100) + 0.3 * area(x, 100, 2)); };
        const GlassTransition t = analyseGlass(curveRun(c), Window{0, 70, 130}, endoUp(BaselineKind::Linear));
        calc("Tg midpoint", t.midpoint, 100, 0.2);
        calc("dCp J/(g K)", t.deltaCp, 0.3, 0.006);
        calc("Tg onset", t.onset, 100 - std::sqrt(2 * kPi), 0.3);
        calc("Tg endset", t.endset, 100 + std::sqrt(2 * kPi), 0.3);
    }
}

void testCrystallinity() {   // (dHm - dHcc) / (dH100 w), made-up peaks: a PET-like first heating, a cooling, a second heating
    Run r;
    r.segments = {Segment{0, 100, SegmentType::Heating}, Segment{100, 200, SegmentType::Cooling}, Segment{200, 300, SegmentType::Heating}};
    auto peak = [](int seg, bool endo, double t, double h) { DscPeak p; p.ok = true; p.window.segment = seg; p.endothermic = endo; p.peakT = t; p.enthalpy = h; return p; };
    const QVector<DscPeak> pk{peak(0, true, 80, 2.0),          // a small endotherm (relaxation at the glass transition): not the melting
                              peak(0, false, 135, -25.0),      // cold crystallization
                              peak(0, true, 250, 50.0),        // melting
                              peak(0, false, 270, -1.0),       // above the melting peak: not counted
                              peak(1, false, 200, -40.0), peak(2, true, 252, 45.0)};
    CrystallinitySettings s;
    check(!crystallinity(r, pk, s).ok && crystallinity(r, pk, s).error.isEmpty(), "crystallinity off without a polymer");
    s.polymer = "PET";
    Crystallinity c = crystallinity(r, pk, s);
    check(c.ok && c.melt == 2 && c.cold == QVector<int>{1}, "melting and cold crystallization peaks", c.melt);
    near(c.dH100, 140, 1e-9, "PET dH100 (Wunderlich)");
    near(c.percent, 100 * (50.0 - 25.0) / 140, 1e-9, "PET crystallinity");
    check(crystallinityText(c).contains("17.9 %") && crystallinityText(c).contains("Wunderlich"), "crystallinity text");
    s.fraction = 0.5;   // half of the sample is polymer
    near(crystallinity(r, pk, s).percent, 2 * 100 * 25.0 / 140, 1e-9, "polymer fraction");
    s.dH100 = 166;   // another published value, entered
    c = crystallinity(r, pk, s);
    check(c.source == "entered by the user" && std::abs(c.percent - 100 * 25.0 / (166 * 0.5)) < 1e-9, "user's dH100", c.percent);
    s = {};
    s.polymer = "other";
    check(!crystallinity(r, pk, s).ok && crystallinity(r, pk, s).error.contains("Enter"), "other polymer needs dH100");
    s.dH100 = 100, s.fraction = 0;
    check(!crystallinity(r, pk, s).ok, "fraction 0 refused");
    s.fraction = 1;
    check(!crystallinity(r, {pk[4]}, s).ok && crystallinity(r, {pk[4]}, s).error.contains("No melting"), "no melting peak on heating");
    {   // the run file numbers peaks as its "peaks" list does: only those that could be measured
        QVector<DscPeak> three{DscPeak{}, pk[1], pk[2]};
        Settings st;
        st.crystal.polymer = "PET";
        Analysis an;
        an.peaks = three;
        an.crystal = crystallinity(r, three, st.crystal);
        r.temp = {25, 300}, r.heatFlow = {0, 0};
        const QJsonObject x = QJsonDocument::fromJson(runToJson(r, st, an)).object()["results"].toObject()["crystallinity"].toObject();
        const QJsonArray saved = QJsonDocument::fromJson(runToJson(r, st, an)).object()["results"].toObject()["peaks"].toArray();
        check(x["meltingPeak"].toInt() == 3 && x["coldCrystallizationPeaks"].toArray() == QJsonArray{2} && saved.size() == 2 &&
              saved[1].toObject()["number"].toInt() == 3 && x["text"].toString().contains("peak 3 melting"), "run file peak numbers", x["meltingPeak"].toInt());
        r.temp.clear(), r.heatFlow.clear();
    }
    near(polymerReferences()[0].dH100, 293, 0, "PE 293 J/g");
    near(polymerReferences()[1].dH100, 207, 0, "PP 207 J/g");
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    testReaders();
    testTga();
    testDsc();
    testChecks();
    testAssessment();
    testJson();
    testFixes();
    testReview2();
    testTa();
    testTrios();
    testTriosXls();
    testHoldLoss();
    testNumbers();
    testCompose();
    testComposeReview();
    testComposeSteps();
    testCalcCheck();
    testCrystallinity();
    if (failures) {
        std::printf("%d failures\n", failures);
        return 1;
    }
    std::printf("all tests passed\n");
    return 0;
}
