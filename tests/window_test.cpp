// The window driven from outside: every control has a command, the commands do what the window does, and a picture of every page.
// librethermal-windowtest LIBRETHERMAL-CLI PICTURE-FOLDER      (offscreen)
#include "app/theme.h"
#include "gui/mainwindow.h"
#include "gui/remote.h"

#include <QtWidgets>
#include <QJsonArray>
#include <QLocalSocket>
#include <cstdio>

static int failed = 0;
static void check(bool good, const QString &what) { if (!good) std::printf("FAIL %s\n", qPrintable(what)); failed += !good; }

int main(int argc, char **argv) {
    QTemporaryDir tmp;
    qputenv("LIBRETHERMAL_REMOTE", QByteArray("librethermal-test-") + QByteArray::number(QCoreApplication::applicationPid()));
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmp.path());
    QApplication app(argc, argv);
    QApplication::setOrganizationName("LibreThermal"), QApplication::setApplicationName("LibreThermal-test");
    Theme::apply(&app, "dark");
    const QString cli = app.arguments().value(1), pictures = app.arguments().value(2);
    QDir().mkpath(pictures);
    MainWindow w;
    w.resize(1366, 768);
    w.show();
    Remote r(&w);
    QString why;
    check(r.listen(&why), "the window listens " + why);
    const auto run = [&](const QString &line) {
        QStringList a = line.split(' ');
        const QString cmd = a.takeFirst();
        const QJsonObject o = r.handle({{"cmd", cmd}, {"args", QJsonArray::fromStringList(a)}, {"cwd", tmp.path()}});
        QApplication::processEvents(), QApplication::processEvents();
        return o;
    };
    const auto good = [&](const QString &line) { const QJsonObject o = run(line); check(o["ok"].toBool(), line + ": " + o["error"].toString()); return o; };
    const auto refused = [&](const QString &line) { const QJsonObject o = run(line); check(!o["ok"].toBool() && !o["error"].toString().isEmpty(), "refused: " + line); return o; };
    const auto setting = [&](const QString &line, const char *key) -> QJsonValue { return good(line)["settings"].toObject().value(QLatin1String(key)); };
    int code = 0;
    const auto shell = [&](const QStringList &a) {   // the real command-line program
        QProcess p;
        p.setWorkingDirectory(tmp.path());
        p.start(cli, QStringList{"--remote"} + a);
        QElapsedTimer t;
        t.start();
        while (p.state() != QProcess::NotRunning && t.elapsed() < 60000) QApplication::processEvents(QEventLoop::AllEvents, 20);
        code = p.exitCode();
        return QJsonDocument::fromJson(p.readAllStandardOutput()).object();
    };
    const auto covered = [&](const QString &where) { const QStringList u = r.uncovered(); check(u.isEmpty(), where + ": controls without a command: " + u.join("; ")); };
    const auto picture = [&](const QString &name) { good("picture " + QDir(pictures).filePath(name + ".png") + " --replace"); };
    covered("window");
    picture("dark-empty");
    for (const auto &c : r.commands()) check(!c.help.isEmpty() && c.example.startsWith(c.name), "help and example: " + c.name);
    check(good("help")["commands"].toArray().size() == r.commands().size(), "help lists all");
    for (const char *c : {"table", "answers", "details", "save x.json", "report x.txt", "mass 5", "gas all air", "glass add 1 2", "zoom 1 2", "nonsense", "open", "open none.csv", "stop", "close", "example"}) refused(c);

    for (const QString theme : {"dark", "light"}) {
        good("theme " + theme);
        for (const QString e : {"tga-air", "tga-inert", "dsc"}) {
            good("example " + e);
            covered(e);
            const QJsonObject t = good("table");
            check(!t["rows"].toArray().isEmpty() && t["meaning"].toObject().size() == t["columns"].toArray().size(), "table " + e);
            const auto tables = w.findChildren<QTableWidget *>();
            for (const auto *x : tables) check(x->horizontalScrollBar()->maximum() == 0, QString("%1: a table fits its width (%2 px too wide)").arg(e).arg(x->horizontalScrollBar()->maximum()));
            check(good("answers")["answers"].toArray().size() == 2, "answers " + e);
            picture(theme + '-' + e);
        }
    }
    good("theme dark");
    check(w.width() == 1366 && w.height() == 768, "the window keeps its size");
    refused("page TGA");   // the DSC example has no mass
    check(good("mass 5.2")["sample_mass_mg"].toDouble() == 5.2 && good("mass unknown")["sample_mass_mg"].isNull(), "mass");
    good("mass 5");
    refused("mass -1"), refused("exo left"), refused("glass add 900 950"), refused("glass remove 1"), refused("glass add 10 20 9");
    check(setting("exo down", "exothermic_direction") == "Exo down" && setting("exo up", "exothermic_direction") == "Exo up", "exo");
    check(setting("baseline sigmoidal", "baseline_under_peaks") == "Sigmoidal", "baseline");
    check(setting("glass add 40 90 2", "glass_transition_windows").toArray().size() == 1, "glass add");
    covered("glass");
    picture("dark-dsc-glass");
    check(setting("glass remove 1", "glass_transition_windows").toArray().isEmpty(), "glass remove");
    good("example tga-inert");
    check(good("table")["columns"].toArray().at(4) == "Mass loss (% of initial mass)", "the basis of the mass loss");
    check(setting("basis 120", "mass_percent_of") == "mass at 120 °C" && good("table")["columns"].toArray().at(4) == "Mass loss (% of mass at 120 °C)", "basis");
    picture("dark-basis");
    good("basis initial"), refused("basis 9999");
    check(setting("smoothing 12", "dtg_smoothing_window_K").toDouble() == 12 && setting("smallest 0.5", "smallest_mass_loss_listed_percent").toDouble() == 0.5, "TGA settings");
    check(good("blank yes")["blank_subtracted"] == "Yes" && good("gas all air")["segments"].toArray().at(0).toObject().value("gas") == good("gas 1 air")["segments"].toArray().at(0).toObject().value("gas"), "blank, gas");
    refused("gas 99 air"), refused("gas 1 neon");
    check(good("name one two")["sample_name"] == "one two", "name");
    for (const char *f : {"save s.json", "report r.txt", "export t.txt", "picture p.png"}) good(f), check(refused(f)["choices"].toArray().size() == 1, "replace is asked"), good(QString(f) + " --replace");
    good("clear");
    check(good("open s.json")["sample_name"] == "one two" && run("state")["settings"].toObject().value("dtg_smoothing_window_K").toDouble() == 12, "a saved run comes back with its settings");
    QFile bad(tmp.filePath("bad.csv"));
    if (bad.open(QIODevice::WriteOnly)) bad.write("no,numbers\nhere,either\n");
    bad.close();
    refused("open bad.csv");
    good("zoom 200 400"), good("zoom 200 400 60 100"), good("zoom reset"), refused("zoom 5");
    good("points on"), good("points off"), good("panel off"), good("panel on"), refused("panel");
    for (const char *t : {"help instructions", "help methods", "help about", "details"}) {
        check(!good(t)["text"].toString().isEmpty(), t);
        covered(t);
        check(!good("state")["dialog"].toString().isEmpty(), "state names the dialog");
        if (QString(t) != "details") refused("page TGA");
        picture(QString("dialog-") + QString(t).section(' ', -1));
        good("close");
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    check(shell({"simulate", "tga-air"})["busy"].toBool() && code == 0, "simulate answers busy");
    refused("open s.json"), covered("simulation");
    check(!shell({"wait", "0.2"})["ok"].toBool() && code == 1, "wait: not yet");
    picture("dark-simulating");
    check(shell({"wait", "60"})["answers"].toArray().size() == 2 && code == 0, "wait answers at the end");
    good("simulate dsc"), good("stop");
    QLocalSocket s;   // too long: answered once, then dropped
    s.connectToServer(Remote::socketName());
    QApplication::processEvents();
    s.write(QByteArray(3 << 20, 'x')), s.write("\n");
    QByteArray got;
    QElapsedTimer t;
    for (t.start(); t.elapsed() < 1500;) QApplication::processEvents(QEventLoop::AllEvents, 20), got += s.readAll();
    check(got.count('\n') == 1 && got.contains("too long"), "a too long command is answered once");
    s.abort();
    check(!good("clear")["run_open"].toBool(), "clear");
    qputenv("LIBRETHERMAL_REMOTE", "librethermal-test-nobody");
    shell({"state"});
    check(code == 2, "no window: exit code 2");
    std::printf("%d commands, %d failed\n", int(r.commands().size()), failed);
    return failed ? 1 : 0;
}
