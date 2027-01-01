// librethermal-cli: the analysis without the window.
//   librethermal-cli --report FILE...         text exports (.txt/.csv), TA Instruments Q series (.001) and TRIOS (.tri, .xls) files or our run files (.json)
//   librethermal-cli --report --example       the simulated TGA (calcium oxalate in air)
//   librethermal-cli --report --example-dsc   the simulated DSC (indium and tin)
//   librethermal-cli --json OUT FILE          the analysed run as our run file
//   librethermal-cli --compose SAMPLE... --reference FILE=NAME...   which of the references is in it, and how much
//   librethermal-cli --remote COMMAND         drives the open window (src/gui/remote.h)
#include "core/analysis.h"
#include "core/compose.h"
#include "core/runfile.h"
#include "core/simulate.h"
#include "gui/remoteclient.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QStringList>
#include <cstdio>

using namespace thermal;

static bool load(const QString &path, Run *run, Settings *s, QString *err) {
    if (isRunFile(path)) return readRunFile(path, run, s, err);
    *s = Settings{};
    return readText(path, run, err);
}

// --compose SAMPLE... --reference FILE=NAME[,CONTENT%][,E=KJ] ... [--basis B] [--shift K] [--range A:B] [--gas G] [--json]
static int composeRuns(QStringList args) {
    QVector<Run> samples;
    QVector<Reference> refs;
    ComposeSettings s;
    Atmosphere gas = Atmosphere::Unknown;
    bool json = false;
    auto bad = [](const QString &why) { std::fprintf(stderr, "%s\n", qUtf8Printable(why)); return 1; };
    auto read = [&](const QString &f, Run *r, QString *err) { Settings x; return load(f, r, &x, err); };
    while (!args.isEmpty()) {
        const QString a = args.takeFirst();
        QString err;
        bool ok = true;
        if (a == "--json") { json = true; continue; }
        if (a == "--example") {
            SimMixture m, p, c;
            m.wt[0] = 3, m.wt[1] = 1.5, p.wt[0] = 100, c.wt[1] = 100;
            samples << simulateMixture(QStringLiteral("Polystyrene and PVC on silica, simulated"), m, 1);
            refs << Reference{QStringLiteral("Polystyrene"), simulateMixture(QStringLiteral("Polystyrene"), p, 2)} << Reference{QStringLiteral("PVC"), simulateMixture(QStringLiteral("PVC"), c, 3)};
            continue;
        }
        if (!a.startsWith(QLatin1String("--"))) {
            Run r;
            if (!read(a, &r, &err)) return bad(err);
            samples << r;
            continue;
        }
        if (args.isEmpty()) return bad(a + QStringLiteral(" needs a value."));
        const QString v = args.takeFirst();
        if (a == "--reference") {
            const int eq = int(v.lastIndexOf('=', v.contains(QLatin1String(",E=")) ? v.lastIndexOf(QLatin1String(",E=")) : -1));
            if (eq < 1) return bad(QStringLiteral("--reference FILE=NAME, for example --reference ps.csv=Polystyrene"));
            Reference r;
            const QStringList w = v.mid(eq + 1).split(',');
            r.name = w[0];
            for (const QString &x : w.mid(1)) {
                if (x.startsWith(QLatin1String("E="))) r.activationKJ = x.mid(2).toDouble(&ok);
                else r.contentPct = QString(x).remove('%').toDouble(&ok);
                if (!ok) return bad(QStringLiteral("Not understood in --reference: ") + x);
            }
            if (!read(v.left(eq), &r.run, &err)) return bad(err);
            refs << r;
        } else if (a == "--basis") {
            if (!setBasis(v, &s.basis)) return bad(QStringLiteral("--basis initial, dry, final or a temperature in °C"));
        } else if (a == "--shift") {
            s.maxShiftK = v.toDouble(&ok);
            if (!ok || s.maxShiftK < 0 || s.maxShiftK > 100) return bad(QStringLiteral("--shift: 0 to 100 K"));
        } else if (a == "--range") {
            bool ok2 = true;
            s.from = v.section(':', 0, 0).toDouble(&ok), s.to = v.section(':', 1).toDouble(&ok2);
            if (!ok || !ok2) return bad(QStringLiteral("--range FROM:TO in °C"));
        } else if (a == "--gas") {
            if (v != "air" && v != "inert") return bad(QStringLiteral("--gas air or inert"));
            gas = v == "air" ? Atmosphere::Air : Atmosphere::Inert;
        } else return bad(QStringLiteral("Unknown option ") + a);
    }
    if (samples.isEmpty() || refs.isEmpty()) return bad(QStringLiteral("--compose needs a sample and at least one --reference FILE=NAME"));
    for (Run &r : samples) {
        if (gas != Atmosphere::Unknown) for (Segment &g : r.segments) g.atmosphere = gas;
        if (const NameHint h = nameHint(r); h.any()) std::fprintf(stderr, "%s: %s Not used; --gas states the gas.\n", qUtf8Printable(r.name), qUtf8Printable(h.text()));
    }
    QVector<Composition> all;
    for (const Run &r : samples) all << compose(r, refs, s);
    std::printf("%s\n", json ? QJsonDocument(toJson(all)).toJson().constData() : qUtf8Printable(composeText(all)));
    return std::any_of(all.begin(), all.end(), [](const Composition &c) { return c.ok; }) ? 0 : 1;
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QStringList args = app.arguments().mid(1);
    auto usage = [] {
        std::fprintf(stderr, "usage: librethermal-cli --report [--basis initial|dry|final|TEMPERATURE] [--polymer PE|PP|PET|other [--dh100 J_PER_G] [--polymer-fraction 0..1]]\n"
                             "                        [--example | --example-dsc | FILE...]   (--polymer: DSC crystallinity)\n"
                             "       librethermal-cli --compose SAMPLE... --reference FILE=NAME[,CONTENT%][,E=KJ] ... [--basis ...] [--shift K] [--range FROM:TO] [--gas air|inert] [--json]\n"
                             "                        what each sample holds of each reference; --compose --example\n"
                             "       librethermal-cli --json OUT FILE\n"
                             "       librethermal-cli --remote COMMAND [arguments]   drives the open window; --remote help lists the commands\n");
        return 2;
    };
    if (args.value(0) == QLatin1String("--remote")) return thermalRemote(args.mid(1));
    if (args.value(0) == QLatin1String("--compose")) return composeRuns(args.mid(1));
    if (args.isEmpty()) return usage();
    const QString mode = args.takeFirst();
    QVector<QPair<Run, Settings>> runs;
    QVector<bool> saved;   // our own run files keep their saved Exo up / down choice
    QString jsonOut;
    if (mode == "--json") {
        if (args.size() != 2) return usage();
        jsonOut = args.takeFirst();
    } else if (mode != "--report") {
        return usage();
    }
    QString basis;
    if (const int at = int(args.indexOf(QStringLiteral("--basis"))); at >= 0) {
        basis = args.value(at + 1);
        TgaSettings t;
        if (!setBasis(basis, &t)) return usage();
        args.remove(at, 2);
    }
    CrystallinitySettings crystal;
    bool crystalGiven = false;
    for (const char *opt : {"--polymer", "--dh100", "--polymer-fraction"}) {
        const int at = int(args.indexOf(QLatin1String(opt)));
        if (at < 0) continue;
        const QString v = args.value(at + 1);
        bool ok = true;
        if (QLatin1String(opt) == QLatin1String("--polymer")) {
            crystal.polymer = v == "other" ? v : v.toUpper();
            ok = crystal.polymer == "other";
            for (const PolymerRef &p : polymerReferences()) ok = ok || p.key == crystal.polymer;
        } else if (QLatin1String(opt) == QLatin1String("--dh100")) {
            crystal.dH100 = v.toDouble(&ok);
            ok = ok && std::isfinite(crystal.dH100) && crystal.dH100 > 0;
        } else {
            crystal.fraction = v.toDouble(&ok);
            ok = ok && std::isfinite(crystal.fraction) && crystal.fraction > 0 && crystal.fraction <= 1;
        }
        if (!ok) {
            std::fprintf(stderr, "%s: %s\n", opt, QLatin1String(opt) == QLatin1String("--polymer") ? "PE, PP, PET or other" : QLatin1String(opt) == QLatin1String("--dh100") ? "J/g, above 0" : "above 0, at most 1");
            return 2;
        }
        crystalGiven = true;
        args.remove(at, 2);
    }
    if (crystalGiven && crystal.polymer.isEmpty()) {
        std::fprintf(stderr, "--dh100 and --polymer-fraction need --polymer\n");
        return 2;
    }
    if (crystal.polymer == "other" && !std::isfinite(crystal.dH100)) {
        std::fprintf(stderr, "--polymer other needs --dh100 J_PER_G (the melting enthalpy of the fully crystalline polymer)\n");
        return 2;
    }
    for (const QString &a : args) {
        Run r;
        Settings s;
        QString err;
        if (a == "--example") r = simulateTga();
        else if (a == "--example-dsc") r = simulateDsc();
        else if (!load(a, &r, &s, &err)) {
            std::fprintf(stderr, "%s\n", qUtf8Printable(err));
            return 1;
        }
        if (!basis.isEmpty()) setBasis(basis, &s.tga);
        if (crystalGiven) s.crystal = crystal;
        if (const NameHint h = nameHint(r); h.any()) std::fprintf(stderr, "%s: %s Not used.\n", qUtf8Printable(r.name), qUtf8Printable(h.text()));
        runs << qMakePair(r, s);
        saved << (!a.startsWith(QLatin1String("--")) && isRunFile(a));
    }
    if (runs.isEmpty()) return usage();
    for (int k = 0; k < runs.size(); ++k) {
        auto &[r, s] = runs[k];
        const Analysis a = analyse(r, &s, !saved[k]);
        if (!jsonOut.isEmpty()) {
            QString err;
            if (!writeRunFile(jsonOut, r, s, a, &err)) {
                std::fprintf(stderr, "%s\n", qUtf8Printable(err));
                return 1;
            }
            return 0;
        }
        std::printf("%s\n", qUtf8Printable(reportText(r, s, a)));
    }
    return 0;
}
