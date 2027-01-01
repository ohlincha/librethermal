// The window driven from outside: every control has a command, the commands do what the window does, and a picture of every page.
// librethermal-windowtest LIBRETHERMAL-CLI PICTURE-FOLDER      (offscreen)
#include "app/theme.h"
#include "gui/mainwindow.h"
#include "gui/remote.h"

#include "core/compose.h"
#include "core/runfile.h"
#include "core/simulate.h"
#include <QtWidgets>
#include <QJsonArray>
#include <QLocalSocket>
#include <cstdio>
#ifdef Q_OS_UNIX
#include <sys/stat.h>
#include <unistd.h>
#endif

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
    {   // one window per user listens: a second one is refused and the first keeps the socket
        MainWindow w2;
        Remote r2(&w2);
        QString why2;
        check(!r2.listen(&why2) && why2.contains("opened first"), "a second window does not listen: " + why2);
    }
#ifdef Q_OS_UNIX
    {   // the socket's folder: a folder (not a link), this user's, nobody else may do anything in it
        const QString dir = QFileInfo(Remote::socketName()).absolutePath();
        struct stat st;
        check(dir.endsWith("librethermal-" + QString::number(::getuid())) && ::lstat(QFile::encodeName(dir).constData(), &st) == 0 && S_ISDIR(st.st_mode) &&
              st.st_uid == ::getuid() && (st.st_mode & 077) == 0, "the socket is in a private folder of the user: " + Remote::socketName());
        const QByteArray name = qgetenv("LIBRETHERMAL_REMOTE");
        QDir(tmp.path()).mkpath("open/sub"), QDir(tmp.path()).mkpath("private");
        QFile::setPermissions(tmp.filePath("open"), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner | QFileDevice::ReadGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther | QFileDevice::ExeOther);
        QFile::setPermissions(tmp.filePath("private"), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        check(QFile::link(tmp.filePath("open/sub"), tmp.filePath("private/link")) && QFileInfo(tmp.filePath("private/link")).isSymLink() &&
              QFileInfo(tmp.filePath("private/link")).canonicalFilePath() == QFileInfo(tmp.filePath("open/sub")).canonicalFilePath(), "the link private/link leads to open/sub");
        qputenv("LIBRETHERMAL_REMOTE", QFile::encodeName(tmp.filePath("open/sock")));
        check(Remote::socketName().isEmpty(), "an existing folder others may read is refused");
        qputenv("LIBRETHERMAL_REMOTE", QFile::encodeName(tmp.filePath("private/link/../sock")));   // checked as private/, it would be open/
        check(Remote::socketName().isEmpty(), "a link and .. out of the private folder are refused: " + Remote::socketName());
        qputenv("LIBRETHERMAL_REMOTE", QFile::encodeName(tmp.filePath("private/sock")));
        check(Remote::socketName() == QFileInfo(tmp.filePath("private")).canonicalFilePath() + "/sock", "a private folder: the socket in it " + Remote::socketName());
        qputenv("LIBRETHERMAL_REMOTE", name);
    }
#endif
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
            // only what is shown: the pages behind it have no layout yet (100 px wide)
            const auto tables = w.findChildren<QTableWidget *>();
            for (const auto *x : tables) if (x->isVisible()) check(x->horizontalScrollBar()->maximum() == 0, QString("%1: the table %3 fits its width (%2 px too wide)").arg(e).arg(x->horizontalScrollBar()->maximum()).arg(x->horizontalHeaderItem(0)->text()));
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
    refused("crystallinity PVC"), refused("crystallinity PE -3"), refused("crystallinity PE 293 0"), refused("crystallinity"), refused("crystallinity other"),
        refused("crystallinity off 200 50");
    {
        const QJsonObject c = setting("crystallinity PE", "crystallinity").toObject();
        check(c["polymer"].toString() == "PE" && c["dH100_J_g"].toDouble() == 293 && c["source"].toString().contains("Wunderlich") &&
              c["result"].toString().startsWith("Crystallinity"), "crystallinity PE");
        const QJsonObject o = setting("crystallinity other 100 50", "crystallinity").toObject();
        check(o["source"].toString() == "entered by the user" && o["polymer_percent"].toDouble() == 50, "crystallinity other");
        check(setting("crystallinity PET 166", "crystallinity").toObject()["dH100_J_g"].toDouble() == 166 &&
              setting("crystallinity PET", "crystallinity").toObject()["dH100_J_g"].toDouble() == 140, "crystallinity back to the built-in value");
        check(good("table")["text"].toString().contains("Crystallinity"), "crystallinity row");
        picture("dark-dsc-crystallinity");
        covered("crystallinity");
        check(setting("crystallinity off", "crystallinity").toObject()["polymer"].toString() == "off", "crystallinity off");
    }
    good("example tga-inert");
    check(good("table")["columns"].toArray().at(4) == "Mass loss (% of initial mass)", "the basis of the mass loss");
    check(setting("basis 120", "mass_percent_of") == "mass at 120 °C" && good("table")["columns"].toArray().at(4) == "Mass loss (% of mass at 120 °C)", "basis");
    picture("dark-basis");
    {   // the page Composition: simulated polystyrene and PVC on silica
        using namespace thermal;
        const auto file = [&](const QString &name, const SimMixture &m, unsigned seed) {
            Run r = simulateMixture(name, m, seed);
            Settings st;
            QString why;
            const QString f = QDir(pictures).filePath(name + ".json");
            const Analysis a = analyse(r, &st);
            writeRunFile(f, r, st, a, &why);
            return f;
        };
        SimMixture ps, pvc, eva, blend, second;
        ps.wt[0] = 100, pvc.wt[1] = 100, eva.wt[2] = 100, blend.wt[0] = 3, blend.wt[1] = 2, blend.extraPct = 1, blend.extraC = 540, second.wt[0] = 1.4;
        good("open " + file("blend", blend, 1));
        good("page COMPOSITION");
        good("reference " + file("polystyrene", ps, 2) + " Polystyrene");
        good("reference " + file("pvc", pvc, 3) + " PVC 100%");
        good("reference " + file("eva", eva, 5) + " EVA");
        good("basis dry");
        for (const QString &theme : {QStringLiteral("light"), QStringLiteral("dark")}) {
            good("theme " + theme);
            for (const QSize &z : {QSize(1366, 768), QSize(1536, 864)}) {
                w.resize(z);
                QApplication::processEvents(), QApplication::processEvents();   // the rows are fitted once the new width is laid out
                picture(theme + "-composition-" + QString::number(z.width()));
                for (const auto *x : w.findChildren<QTableWidget *>())
                    check(!x->isVisible() || (x->verticalScrollBar()->maximum() == 0 && x->horizontalScrollBar()->maximum() == 0), QString("composition %1: the table %2 fits its place").arg(z.width()).arg(x->horizontalHeaderItem(0)->text()));
            }
        }
        good("theme light");
        const QJsonObject q = good("composition");
        const QJsonObject one = q["samples"].toArray().at(0).toObject();
        check(q["samples"].toArray().size() == 1 && one["parts"].toArray().at(1).toObject()["found"].toBool() && !one["parts"].toArray().at(2).toObject()["found"].toBool() && !one["unexplained"].toArray().isEmpty(), "composition: PVC found, EVA not, one loss not explained");
        const QJsonObject shown = good("table");
        check(shown["columns"].toArray().size() == 6 && shown["columns"].toArray().at(0) == "Material" && shown["meaning"].toObject().size() == 6 && shown["rows"].toArray().at(0).toArray().at(0) == "Polystyrene", "table of the page Composition");
        good("range 200 700"), good("shift 10"), refused("range 300 310"), refused("range x");
        {   // as the boxes show it (whole degrees): 0.4 is 0, refused; 200.4 is 200 in both
            refused("range 0.4 auto");
            const QJsonArray r = good("range 200.4 700")["composition_range_C"].toArray();
            check(r.at(0).toDouble() == 200 && [&] { for (const auto *x : w.findChildren<QDoubleSpinBox *>()) if (x->specialValueText() == "Automatic" && x->value() == 200) return true; return false; }(), "range: rounded as the box shows it");
        }
        {   // one side automatic, as the window's From or To alone
            const QJsonArray one = good("range 250 auto")["composition_range_C"].toArray();
            check(one.at(0).toDouble() == 250 && one.at(1).isNull(), "range: from set, to automatic");
            refused("range auto x"), good("range auto 700"), good("range 200 700");
        }
        {   // the window's reference table: rename, content, remove one row
            check(good("reference name 3 EVA copy")["references"].toArray().at(2).toObject()["name"] == "EVA copy", "reference name");
            check(good("reference content 3 50")["references"].toArray().at(2).toObject()["content_wt_percent"].toDouble() == 50, "reference content");
            refused("reference content 3 0"), refused("reference name 9 x"), refused("reference name 3");
            good("reference name 3 EVA"), good("reference content 3 100");
            const auto table = [&]() -> const QTableWidget * {   // the window's reference table
                for (const auto *x : w.findChildren<QTableWidget *>()) if (x->columnCount() == 2 && x->horizontalHeaderItem(1) && x->horizontalHeaderItem(1)->text().startsWith("Content")) return x;
                return nullptr;
            };
            const QJsonArray left = good("reference remove 2")["references"].toArray();
            const QTableWidget *t = table();
            check(left.size() == 2 && left.at(0).toObject()["name"] == "Polystyrene" && left.at(1).toObject()["name"] == "EVA" && left.at(1).toObject()["number"].toInt() == 2 &&
                  t && t->rowCount() == 2 && t->item(0, 0) && t->item(0, 0)->text() == "Polystyrene" && t->item(1, 0) && t->item(1, 0)->text() == "EVA", "reference remove: PVC gone, EVA is number 2, two rows");
            refused("reference remove 3");
            good("reference " + QDir(pictures).filePath("pvc.json") + " PVC 100%");   // back, as the last one
        }
        good("save comp.json"), good("report comp.txt");
        QFile report(tmp.filePath("comp.txt"));
        check(report.open(QIODevice::ReadOnly) && report.readAll().contains("Not explained by a reference"), "the report holds the composition");
        {
            MainWindow again;   // the next start
            check(again.findChildren<QTableWidget *>().size() > 0 && [&] { for (const auto *x : again.findChildren<QTableWidget *>()) if (x->rowCount() == 3 && x->item(0, 0) && x->item(0, 0)->text() == "Polystyrene") return true; return false; }(), "references are kept between starts");
        }
        good("reference none"), good("open comp.json"), good("page COMPOSITION");
        const QJsonObject back = good("composition");
        check(back["samples"].toArray().at(0).toObject()["parts"].toArray().size() == 3 && std::abs(back["samples"].toArray().at(0).toObject()["to_C"].toDouble() - 700) < 3, "saved run: references and range come back");
        // the command-line program itself, on files
        const auto compose = [&](const QStringList &a) {
            QProcess p;
            p.start(cli, QStringList{"--compose", file("blend", blend, 1), file("second", second, 4)} + a);
            p.waitForFinished(60000);
            code = p.exitCode();
            return p.readAllStandardOutput();
        };
        const QStringList refs{"--reference", file("polystyrene", ps, 2) + "=Polystyrene", "--reference", file("pvc", pvc, 3) + "=PVC,100%"};
        const QJsonObject j = QJsonDocument::fromJson(compose(refs + QStringList{"--basis", "dry", "--json"})).object();
        const QJsonObject part = j["samples"].toArray().at(0).toObject()["parts"].toArray().at(0).toObject();
        check(code == 0 && part["name"] == "Polystyrene" && std::abs(part["wt_pct"].toDouble() - 3) < 0.4 && part["ceiling_wt_pct"].toDouble() >= 3, "--compose --json: amount and ceiling");
        const QJsonArray other = j["samples"].toArray().at(1).toObject()["parts"].toArray();
        check(j.size() == 1 && j["samples"].toArray().size() == 2 && std::abs(other.at(0).toObject()["wt_pct"].toDouble() - 1.4) < 0.3 && !other.at(1).toObject()["found"].toBool(), "--compose --json: each file has its own composition");
        check(compose(refs).contains("Polystyrene: ") && code == 0, "--compose as text");
        compose({}), check(code != 0, "--compose without a reference fails");
        good("reference none"), good("basis initial"), good("range auto"), good("shift 20");
        // two references of the same polymer (EVA), one on silica: alike, so only what both lose together is told
        SimMixture filled, some;
        filled.wt[2] = 70, some.wt[2] = 4, some.wt[1] = 2;
        good("open " + file("eva-blend", some, 6));
        good("reference " + file("eva", eva, 5) + " EVA");
        good("reference " + file("eva-silica", filled, 7) + " EVA+silica");
        good("reference " + file("pvc", pvc, 3) + " PVC");
        w.resize(1366, 768);
        for (const QString &theme : {QStringLiteral("light"), QStringLiteral("dark")}) {
            good("theme " + theme);
            QApplication::processEvents(), QApplication::processEvents();
            picture(theme + "-composition-alike-1366");
        }
        const QJsonArray al = good("composition")["samples"].toArray().at(0).toObject()["alike"].toArray();
        check(al.size() == 1 && al.at(0).toObject()["sum_wt_pct_range"].toArray().size() == 2, "composition: two alike references, the sum as a range");
        good("theme light"), good("reference none");
    }
    {   // gas and heating rate from the name: offered, used on request
        QFile f(tmp.filePath("blend 10Kpermin N2.csv"));
        if (f.open(QIODevice::WriteOnly)) {
            f.write("Temperature (C),Mass (mg)\n");
            for (int i = 0; i < 1200; ++i) f.write(QByteArray::number(30 + i * 0.5) + ',' + QByteArray::number(10 - 2 / (1 + std::exp(-(30 + i * 0.5 - 400) / 10))) + '\n');
        }
        f.close();
        good("open " + QString("blend 10Kpermin N2.csv"));
        const auto gas = [&] { return run("state")["segments"].toArray().at(0).toObject(); };
        check(gas()["gas"] != "inert gas" && gas()["rate_K_per_min"].isNull(), "the name alone sets nothing");
        covered("hint"), picture("light-hint");
        good("use-hint");
        check(gas()["rate_K_per_min"].toDouble() == 10 && gas()["gas"].toString().contains("nert"), "gas and rate from the name, on request");
        refused("use-hint");
        good("example tga-inert");
    }

    good("basis initial"), refused("basis 9999");
    check(setting("smoothing 12", "dtg_smoothing_window_K").toDouble() == 12 && setting("smallest 0.5", "smallest_mass_loss_listed_percent").toDouble() == 0.5, "TGA settings");
    check(good("blank yes")["blank_subtracted"] == "Yes" && good("gas all air")["segments"].toArray().at(0).toObject().value("gas") == good("gas 1 air")["segments"].toArray().at(0).toObject().value("gas"), "blank, gas");
    refused("gas 99 air"), refused("gas 1 neon");
    check(good("name one two")["sample_name"] == "one two", "name");
    for (const char *f : {"save s.json", "report r.txt", "export t.txt", "picture p.png"}) good(f), check(refused(f)["choices"].toArray().size() == 1, "replace is asked"), good(QString(f) + " --replace");
#ifdef Q_OS_UNIX
    check(QFile::link(tmp.filePath("r.txt"), tmp.filePath("link.txt")) && QFileInfo(tmp.filePath("link.txt")).isSymLink() &&
          QFileInfo(tmp.filePath("link.txt")).canonicalFilePath() == QFileInfo(tmp.filePath("r.txt")).canonicalFilePath(), "the link link.txt leads to r.txt");
    {   // a file replaced keeps its mode (a private one stays private); a new one gets the usual mode (0666 less the umask)
        struct stat st;
        const mode_t mask = ::umask(0);
        ::umask(mask);
        QFile::remove(tmp.filePath("new.txt"));
        check(run("report new.txt")["ok"].toBool() && ::stat(QFile::encodeName(tmp.filePath("new.txt")).constData(), &st) == 0 && (st.st_mode & 07777) == (0666 & ~mask), "a new file: the usual mode");
        ::chmod(QFile::encodeName(tmp.filePath("r.txt")).constData(), 0600);
        check(run("report r.txt --replace")["ok"].toBool() && ::stat(QFile::encodeName(tmp.filePath("r.txt")).constData(), &st) == 0 && (st.st_mode & 07777) == 0600, "a private file replaced stays private");
    }
    const QJsonObject l = run("report link.txt --replace");
    check(!l["ok"].toBool() && l["error"].toString().contains("link"), "a link is not written through");
#endif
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
    {   // the 10 s for a whole command run on over parts of it: a sender of a byte now and then is dropped all the same
        QLocalSocket slow;
        slow.connectToServer(Remote::socketName());
        QElapsedTimer st;
        st.start();
        bool at9 = false;
        for (qint64 next = 0; slow.state() == QLocalSocket::ConnectedState && st.elapsed() < 15000;) {
            if (st.elapsed() >= next) slow.write(next ? " " : "{\"cmd\":"), slow.flush(), next += 2000;
            QApplication::processEvents(QEventLoop::AllEvents, 20);
            if (st.elapsed() >= 9700 && st.elapsed() < 9950) at9 = at9 || slow.state() == QLocalSocket::ConnectedState;   // a precise timer: never early
        }
        check(at9 && slow.state() != QLocalSocket::ConnectedState && st.elapsed() < 12000, QString("a command in parts is dropped after 10 s (%1 ms)").arg(st.elapsed()));
    }
    {   // the window held up past a connection's 10 s: a command that arrives then is dropped, not carried out, whichever of
        // its readyRead and the overdue timer the event loop handles first
        QLocalSocket held;
        held.connectToServer(Remote::socketName());
        held.write("{\"cmd\":\"state\"}\n"), held.flush();
        for (int i = 0; i < 200 && !held.canReadLine(); ++i) QApplication::processEvents(QEventLoop::AllEvents, 20), held.waitForReadyRead(5);
        check(held.readLine().contains("\"ok\":true"), "a first command in time");   // answered: the connection's 10 s start again
        QThread::msleep(10200);   // the window does nothing meanwhile
        held.write("{\"cmd\":\"state\"}\n"), held.flush();
        QElapsedTimer ht;
        ht.start();
        while (held.state() == QLocalSocket::ConnectedState && ht.elapsed() < 3000) QApplication::processEvents(QEventLoop::AllEvents, 20), held.waitForReadyRead(5);
        check(!held.canReadLine() && held.state() != QLocalSocket::ConnectedState, "a command after the 10 s is dropped, not answered");
    }
    check(!good("clear")["run_open"].toBool(), "clear");
    const QByteArray mine = qgetenv("LIBRETHERMAL_REMOTE");
    qputenv("LIBRETHERMAL_REMOTE", "librethermal-test-nobody");
    shell({"state"});
    check(code == 2, "no window: exit code 2");
    qputenv("LIBRETHERMAL_REMOTE", mine);
    {   // quit while a simulation is played: asked first; --anyway stops it and closes. Meanwhile only state and help
        good("simulate tga-air");
        QElapsedTimer st;
        st.start();
        const QJsonObject wt = shell({"wait", "1"});
        check(!wt["ok"].toBool() && wt["error"].toString().contains("still being played") && st.elapsed() >= 900 && st.elapsed() < 4000,
              QString("wait 1 answers after a second (%1 ms): %2").arg(st.elapsed()).arg(wt["error"].toString()));
        const QJsonObject asked = run("quit");
        check(!asked["ok"].toBool() && asked["choices"].toArray().contains(QJsonValue("wait")) && asked["choices"].toArray().contains(QJsonValue("quit --anyway")),
              "quit during a simulation asks first: " + asked["error"].toString());
        good("help about");   // a dialog open: quit closes it, too
        const QJsonObject q = run("quit --anyway");
        check(q["closing"].toBool() && !QApplication::activeModalWidget() && !r.handle({{"cmd", "state"}})["busy"].toBool(), "quit --anyway stops the simulation");
        check(r.handle({{"cmd", "page"}, {"args", QJsonArray{"TGA"}}})["error"].toString() == "closing" && r.handle({{"cmd", "state"}})["closing"].toBool(), "closing: other commands refused");
        st.start();
        while (w.isVisible() && st.elapsed() < 3000) QApplication::processEvents(QEventLoop::AllEvents, 20);
        check(!w.isVisible(), "quit closes the window");
    }
    std::printf("%d commands, %d failed\n", int(r.commands().size()), failed);
    return failed ? 1 : 0;
}
