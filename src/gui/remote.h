#pragma once
// Driving the window from outside: librethermal-cli --remote COMMAND [arguments], for people, scripts and AI agents.
// The window listens from the start on a local socket of this user (same computer): in a private folder of the user on Linux and
// macOS, a pipe for this user only on Windows (remotename.h); $LIBRETHERMAL_REMOTE names another. Only the window opened first listens
// (it holds a lock as long as it lives). At most 8 connections at once; a command must arrive whole within 10 s. One JSON object per line:
//   {"cmd":"page","args":["DSC peaks"],"cwd":"/data"}  ->  {"ok":true,...}   or {"ok":false,"error":"...","choices":["..."]}
// commands() is the one list of actions. Every button, menu entry, box and table names its commands (property "commands", "|" between them);
// uncovered() lists the controls without one, and the window test fails when there are any.
#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QLockFile>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QPair>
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
    ~Remote() override;
    struct Command { QString name, args, help, example; std::function<QJsonObject(const QStringList &)> run; };
    const QVector<Command> &commands() const { return commands_; }
    bool listen(QString *why);   // false: another window has the socket
    static QString socketName();   // the full name (remoteclient.h), the same for librethermal-cli
    QJsonObject handle(const QJsonObject &request);
    QStringList uncovered() const;

protected:
    bool eventFilter(QObject *o, QEvent *e) override;   // notes the modal dialogs shown (busy)

private:
    bool busy();   // a modal dialog is shown, or its window action has not returned yet
    QVector<QPair<QPointer<QWidget>, int>> modal_;   // with the event-loop level it was shown at
    QJsonObject refused(const QString &cmd, const QStringList &args);   // empty: the command may be carried out now
    int depth_ = 0;                  // a command is carried out (a nested event loop must not start another)
    int clients_ = 0;                // connections open
    bool quitting_ = false;          // quit was accepted, the window closes in a moment
    QString quitWhy_;                // why a quit that was accepted did not close the window
    // FILE [--replace]: empty when it may be written; a folder or a link is refused, an existing file is a question
    QJsonObject target(QStringList a, const QString &cmd, QString *file, bool *replace) const;
    // writes data to f, never through a link: replaced atomically with replace, else made new (never over a file that appeared meanwhile)
    static bool place(const QString &f, bool replace, const QByteArray &data, QString *why);
    QJsonObject put(const QString &cmd, const QString &f, bool replace, const QByteArray &data);   // place(), answered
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
    struct Waiting { QPointer<QLocalSocket> socket; QDeadlineTimer until; };
    QVector<Waiting> waiting_;
    QTimer waitTimer_;         // the soonest end of the waits open
    void scheduleWait();
    bool waitsOn(const QLocalSocket *s) const;
};
