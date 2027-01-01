// LibreThermal: the window.  LibreThermal [FILE]
//   LIBRETHERMAL_EXAMPLE=tga|inert|dsc   show a simulated run at once
//   LIBRETHERMAL_SIMULATE=1              start the simulator
//   LIBRETHERMAL_MODE=0|1                TGA steps / DSC peaks
//   LIBRETHERMAL_DETAILS=1               open Details; LIBRETHERMAL_SHOT then shows that page
//   LIBRETHERMAL_SHOT=out.png[,SECONDS]  save a screenshot of the window and quit
#include "app/theme.h"
#include "gui/mainwindow.h"
#include "gui/remote.h"

#include <QApplication>
#include <QIcon>
#include <QListWidget>
#include <QPushButton>
#include <QStatusBar>
#include <QTimer>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("LibreThermal"));
    QApplication::setApplicationName(QStringLiteral("LibreThermal"));
    QApplication::setApplicationVersion(QStringLiteral(LIBRETHERMAL_VERSION));
    QGuiApplication::setDesktopFileName(QStringLiteral("io.github.ohlincha.librethermal"));
    Theme::apply(&app, Theme::saved("LIBRETHERMAL_THEME"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icon.png")));
    MainWindow w;
    Remote remote(&w);   // librethermal-cli --remote COMMAND: the window listens from the start (not for a screenshot run)
    if (QString why; qEnvironmentVariable("LIBRETHERMAL_SHOT").isEmpty() && !remote.listen(&why)) w.statusBar()->showMessage(why, 10000);
    w.resize(1536, 864);
    w.show();
    if (app.arguments().size() > 1) w.openFile(app.arguments().at(1));
    if (qEnvironmentVariableIsSet("LIBRETHERMAL_EXAMPLE")) {
        const QString e = qEnvironmentVariable("LIBRETHERMAL_EXAMPLE");
        w.showExample(e == QLatin1String("dsc") ? 2 : e == QLatin1String("inert") ? 1 : 0);
    }
    if (qEnvironmentVariableIsSet("LIBRETHERMAL_SIMULATE"))   // test: start the simulator (as the Simulate button)
        if (auto *b = w.findChild<QPushButton *>(QStringLiteral("measure"))) b->click();
    if (qEnvironmentVariableIsSet("LIBRETHERMAL_MODE"))
        if (auto *m = w.findChild<QListWidget *>()) m->setCurrentRow(qEnvironmentVariableIntValue("LIBRETHERMAL_MODE"));
    if (qEnvironmentVariableIsSet("LIBRETHERMAL_DETAILS")) QTimer::singleShot(300, &w, &MainWindow::showDetails);
    const QString shot = qEnvironmentVariable("LIBRETHERMAL_SHOT");
    if (!shot.isEmpty()) {
        QTimer::singleShot(int(1000 * (shot.section(',', 1, 1).isEmpty() ? 2 : shot.section(',', 1, 1).toDouble())), &w, [&w, shot] {
            QWidget *d = w.findChild<QWidget *>(QStringLiteral("details"));
            (d && d->isVisible() ? d : &w)->grab().save(shot.section(',', 0, 0));
            QApplication::quit();
        });
    }
    return app.exec();
}
