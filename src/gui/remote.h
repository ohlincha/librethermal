#pragma once
// Driving the window from outside: librethermal-cli --remote COMMAND [arguments], for people, scripts and AI agents.
// The window listens on a local socket (same user, same computer) named librethermal-<user>, or $LIBRETHERMAL_REMOTE. One JSON object per line:
//   {"cmd":"page","args":["DSC peaks"],"cwd":"/data"}  ->  {"ok":true,...}   or {"ok":false,"error":"...","choices":["..."]}
// commands() is the one list of actions. Every button, menu entry, box and table names its commands (property "commands", "|" between them);
// uncovered() lists the controls without one, and the window test fails when there are any.
#include <QJsonArray>
#include <QJsonObject>
#include <QLockFile>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>

class MainWindow;
class QLocalServer;
class QLocalSocket;

class Remote : public QObject {
    Q_OBJECT
public:
    explicit Remote(MainWindow *w);
    struct Command { QString name, args, help, example; std::function<QJsonObject(const QStringList &)> run; };
    const QVector<Command> &commands() const { return commands_; }
    bool listen(QString *why);   // false: another window has the socket
    static QString socketName();
    QJsonObject handle(const QJsonObject &request);
    QStringList uncovered() const;

private:
    void add(const QString &name, const QString &args, const QString &help, const QString &example, std::function<QJsonObject(const QStringList &)> run);
    void bind();   // names the commands of every control
    void read(QLocalSocket *s);
    void answerWaiting();
    QString path(const QString &p) const;
    QJsonObject state() const;
    bool running() const;      // a simulation is being played
    QWidget *front() const;   // the dialog in front, or the window
    QJsonObject tableNow() const;
    QJsonObject answersNow() const;
    MainWindow *w_;
    QVector<Command> commands_;
    QString cwd_;
    std::unique_ptr<QLockFile> lock_;
    QLocalServer *server_ = nullptr;
    struct Waiting { QPointer<QLocalSocket> socket; qint64 until; };
    QVector<Waiting> waiting_;
};
