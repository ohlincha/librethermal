// librethermal-cli: the analysis without the window.
//   librethermal-cli --report FILE...         text exports (.txt/.csv), TA Instruments Q series (.001) and TRIOS (.tri, .xls) files or our run files (.json)
//   librethermal-cli --report --example       the simulated TGA (calcium oxalate in air)
//   librethermal-cli --report --example-dsc   the simulated DSC (indium and tin)
//   librethermal-cli --json OUT FILE          the analysed run as our run file
//   librethermal-cli --remote COMMAND         drives the open window (src/gui/remote.h)
#include "core/analysis.h"
#include "core/runfile.h"
#include "core/simulate.h"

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

// --remote COMMAND [arguments]: to the window that is open; its answer as JSON. 0 done, 1 refused, 2 no window
static int remote(const QStringList &args) {
    const QString user = qEnvironmentVariable("USER", qEnvironmentVariable("USERNAME", "user"));
    QLocalSocket s;
    s.connectToServer(qEnvironmentVariable("LIBRETHERMAL_REMOTE", QStringLiteral("librethermal-") + user));
    if (!s.waitForConnected(3000)) { std::fprintf(stderr, "No LibreThermal window is open.\n"); return 2; }
    const QJsonObject q{{"cmd", args.value(0, QStringLiteral("help"))}, {"args", QJsonArray::fromStringList(args.mid(1))}, {"cwd", QDir::currentPath()}};
    s.write(QJsonDocument(q).toJson(QJsonDocument::Compact) + '\n');
    QElapsedTimer t;
    t.start();
    const bool wait = args.value(0) == QLatin1String("wait");
    const qint64 most = wait ? qint64(1000 * (args.size() > 1 ? args[1].toDouble() : 600)) + 30000 : 300000;
    while (!s.canReadLine() && t.elapsed() < most && s.state() == QLocalSocket::ConnectedState) s.waitForReadyRead(1000);
    const QJsonObject a = QJsonDocument::fromJson(s.readLine()).object();
    if (a.isEmpty()) { std::fprintf(stderr, "The window gave no answer.\n"); return 2; }
    std::fputs(QJsonDocument(a).toJson().constData(), stdout);
    return a["ok"].toBool() ? 0 : 1;
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QStringList args = app.arguments().mid(1);
    auto usage = [] {
        std::fprintf(stderr, "usage: librethermal-cli --report [--example | --example-dsc | FILE...]\n"
                             "       librethermal-cli --json OUT FILE\n"
                             "       librethermal-cli --remote COMMAND [arguments]   drives the open window; --remote help lists the commands\n");
        return 2;
    };
    if (args.value(0) == QLatin1String("--remote")) return remote(args.mid(1));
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
