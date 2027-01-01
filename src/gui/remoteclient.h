#pragma once
// The client of --remote, for librethermal-cli --remote: one command to the open window, its answer as JSON.
// 0 done, 1 refused, 2 no window. Needs a QCoreApplication.
#include <QDir>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <cmath>
#include <cstdio>

#include "gui/remotename.h"

// the full server name (remotename.h), the same for the window and its clients; empty (and why) if there is no private place
inline QString thermalSocketName(QString *error = nullptr, bool create = false) {
    return remoteSocketName(QStringLiteral("LibreThermal"), error, create);
}
inline int thermalRemote(const QStringList &args) {
    QString why;
    const QString name = thermalSocketName(&why);
    if (name.isEmpty()) { std::fprintf(stderr, "No LibreThermal window is open (%s).\n", qPrintable(why)); return 2; }
    QLocalSocket s;
    s.connectToServer(name);
    if (!s.waitForConnected(3000)) { std::fprintf(stderr, "No LibreThermal window is open.\n"); return 2; }
    const QJsonObject q{{QStringLiteral("cmd"), args.value(0, QStringLiteral("help"))}, {QStringLiteral("args"), QJsonArray::fromStringList(args.mid(1))},
                        {QStringLiteral("cwd"), QDir::currentPath()}};
    s.write(QJsonDocument(q).toJson(QJsonDocument::Compact) + '\n');
    QElapsedTimer t;
    t.start();
    // wait SECONDS: the window answers when the work is done, or after SECONDS (read as the window reads it: any case, a decimal comma)
    const bool wait = args.value(0).compare(QLatin1String("wait"), Qt::CaseInsensitive) == 0;
    bool number = false;
    double secs = args.size() > 1 ? QString(args[1]).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&number) : 600;
    if (args.size() > 1 && (!number || !std::isfinite(secs) || secs < 0 || secs > 86400)) secs = 0;   // refused by the window at once
    const qint64 most = wait ? qint64(1000 * secs) + 30000 : 300000;
    while (!s.canReadLine() && t.elapsed() < most && s.state() == QLocalSocket::ConnectedState) s.waitForReadyRead(1000);
    const QJsonObject a = QJsonDocument::fromJson(s.readLine()).object();
    if (a.isEmpty()) { std::fprintf(stderr, "The window gave no answer.\n"); return 2; }
    std::fputs(QJsonDocument(a).toJson().constData(), stdout);
    return a[QStringLiteral("ok")].toBool() ? 0 : 1;
}
