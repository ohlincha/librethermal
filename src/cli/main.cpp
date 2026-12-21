// librethermal-cli: the analysis without the window.
//   librethermal-cli --report FILE...         text exports (.txt/.csv) or our run files (.json)
//   librethermal-cli --report --example       the simulated TGA (LFP cathode in air)
//   librethermal-cli --report --example-dsc   the simulated DSC (PE/PP separator)
//   librethermal-cli --json OUT FILE          the analysed run as our run file
#include "core/analysis.h"
#include "core/runfile.h"
#include "core/simulate.h"

#include <QCoreApplication>
#include <QStringList>
#include <cstdio>

using namespace thermal;

static bool load(const QString &path, Run *run, Settings *s, QString *err) {
    if (isRunFile(path)) return readRunFile(path, run, s, err);
    *s = Settings{};
    return readText(path, run, err);
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QStringList args = app.arguments().mid(1);
    auto usage = [] {
        std::fprintf(stderr, "usage: librethermal-cli --report [--example | --example-dsc | FILE...]\n"
                             "       librethermal-cli --json OUT FILE\n");
        return 2;
    };
    if (args.isEmpty()) return usage();
    const QString mode = args.takeFirst();
    QVector<QPair<Run, Settings>> runs;
    QString jsonOut;
    if (mode == "--json") {
        if (args.size() != 2) return usage();
        jsonOut = args.takeFirst();
    } else if (mode != "--report") {
        return usage();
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
        runs << qMakePair(r, s);
    }
    if (runs.isEmpty()) return usage();
    for (auto &[r, s] : runs) {
        const Analysis a = analyse(r, &s);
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
