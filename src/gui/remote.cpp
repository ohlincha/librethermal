#include "gui/remote.h"

#include "app/plot.h"
#include "app/theme.h"
#include "core/simulate.h"
#include "gui/mainwindow.h"
#include "gui/remoteclient.h"

#include <QtWidgets>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QDeadlineTimer>
#include <QRandomGenerator>
#include <QThread>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <limits>
#include <string>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#ifndef Q_OS_WIN
namespace {
// the umask, read once when the program starts (before any thread): changing it later, even for a moment, would affect
// files other threads create meanwhile
const mode_t kUmask = [] { const mode_t m = ::umask(0); ::umask(m); return m; }();
}
#endif

namespace {
// a Mac shows no title on a message box and forgets it: kept as a property, too
QString titleOf(const QWidget *w) { const QString t = w->windowTitle(); return t.isEmpty() ? w->property("title").toString() : t; }
QString u(const char *t) { return QString::fromUtf8(t); }
QJsonArray list(const QStringList &l) { return QJsonArray::fromStringList(l); }
QJsonObject ok(QJsonObject o = {}) { o["ok"] = true; return o; }
QJsonObject no(const QString &why, const QStringList &choices = {}) {   // a question of the program is an answer with its choices
    QJsonObject o{{"ok", false}, {"error", why}};
    if (!choices.isEmpty()) o["choices"] = list(choices);
    return o;
}
QString plain(const QString &t) { return (Qt::mightBeRichText(t) ? QTextDocumentFragment::fromHtml(t).toPlainText() : t).trimmed(); }
int find(const QStringList &names, const QString &what) {   // the whole name first, then the only one that begins so
    int hit = -1;
    for (int i = 0; i < names.size(); ++i) if (!names[i].compare(what, Qt::CaseInsensitive)) return i;
    for (int i = 0; i < names.size(); ++i) if (!what.isEmpty() && names[i].startsWith(what, Qt::CaseInsensitive)) { if (hit >= 0) return -1; hit = i; }
    return hit;
}
bool number(const QString &t, double *v) {
    bool good = false;
    *v = QString(t).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&good);
    return good && std::isfinite(*v);
}
void name(QObject *o, const char *commands) { o->setProperty("commands", QString::fromLatin1(commands)); }
}  // namespace

QString Remote::socketName() { return thermalSocketName(); }

QJsonObject Remote::target(QStringList a, const QString &cmd, QString *file, bool *replace_) const {
    const bool replace = a.removeAll(u("--replace"));
    *replace_ = replace;
    const QString f = path(a.join(' '));
    if (f.isEmpty()) return no(u("Which file?"), {cmd + u(" FILE")});
    if (QFileInfo(f).isDir()) return no(u("This is a folder: ") + f);
    if (QFileInfo(f).isSymLink()) return no(u("This is a link to another file: ") + f + u(". Give the file itself."));
    if (!replace && QFileInfo::exists(f)) return no(u("%1 exists. Replace it?").arg(f), {cmd + QLatin1Char(' ') + f + u(" --replace")});
    *file = f;
    return {};
}

#ifndef Q_OS_WIN
static bool writeAll(int fd, const QByteArray &data) {
    for (qsizetype at = 0; at < data.size();) {
        const ssize_t n = ::write(fd, data.constData() + at, size_t(data.size() - at));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        at += n;
    }
    return ::fsync(fd) == 0;
}
#endif

// The data go into a file made new beside f (never through a link: O_EXCL | O_NOFOLLOW), written through the descriptor it
// was made with, and that file is then put at f's name. replace: rename(2), which replaces a link at f, never follows it.
// Else link(2), which fails when the name is taken (also by a link); where there are no hard links (a FAT stick) the data
// are written into f made new (O_EXCL: also refused when a link is there).
// In a folder others may write to, another program could put its own file at the temporary name before it is moved: after
// the move the file at f must be the very file written (same device and inode; on Windows same volume and file index),
// else nothing is removed and the answer says so.
bool Remote::place(const QString &f, bool replace, const QByteArray &data, QString *why) {
    const QFileInfo fi(f);
    const QString stem = fi.absolutePath() + u("/.") + fi.fileName() + QLatin1Char('.');
    const auto exists = [&] { *why = u("%1 exists. Replace it?").arg(f); return false; };
    const auto changed = [&] { *why = u("Not written: the file was changed by another program"); return false; };
#ifdef Q_OS_WIN
    // MoveFileEx puts the file made here at the name; with REPLACE_EXISTING a link there is replaced itself, not its target.
    // The file is made with our own handle (CREATE_NEW: never an existing name) and that handle is closed before the move:
    // Qt's QTemporaryFile keeps its handle open without FILE_SHARE_DELETE, and MoveFileEx then fails
    const std::wstring to = QDir::toNativeSeparators(f).toStdWString();
    std::wstring at;
    HANDLE h = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 100 && h == INVALID_HANDLE_VALUE; ++i) {
        at = QDir::toNativeSeparators(stem + QString::number(QRandomGenerator::global()->generate64(), 36)).toStdWString();
        h = CreateFileW(at.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) break;
    }
    if (h == INVALID_HANDLE_VALUE) return *why = u("Not written: ") + f, false;
    bool written = true;
    for (qsizetype done = 0; written && done < data.size();) {
        DWORD n = 0;
        const DWORD part = DWORD(std::min<qsizetype>(data.size() - done, 1 << 24));
        written = WriteFile(h, data.constData() + done, part, &n, nullptr) && n > 0;
        done += n;
    }
    written = written && FlushFileBuffers(h);
    BY_HANDLE_FILE_INFORMATION mine{};   // which file it is: compared with the one at the name after the move
    written = written && GetFileInformationByHandle(h, &mine);
    written = CloseHandle(h) && written;   // closed before the move, also when writing failed
    if (!written) { DeleteFileW(at.c_str()); return *why = u("Not written: ") + f, false; }
    if (MoveFileExW(at.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0))) {
        // the name itself (a link there is not followed), opened for its attributes only: no other program is kept out
        const HANDLE t = CreateFileW(to.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                     FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        BY_HANDLE_FILE_INFORMATION now{};
        const bool same = t != INVALID_HANDLE_VALUE && GetFileInformationByHandle(t, &now) && now.dwVolumeSerialNumber == mine.dwVolumeSerialNumber &&
                          now.nFileIndexHigh == mine.nFileIndexHigh && now.nFileIndexLow == mine.nFileIndexLow;
        if (t != INVALID_HANDLE_VALUE) CloseHandle(t);
        return same || changed();
    }
    const DWORD e = GetLastError();
    DeleteFileW(at.c_str());
    if (!replace && (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS)) return exists();
    *why = u("Not written: ") + f;
    return false;
#else
    // is the file at the name p still the one open as s (compared by device and inode; a link at p is not followed)?
    const auto same = [](const QByteArray &p, const struct stat &s) { struct stat now; return ::lstat(p.constData(), &now) == 0 && now.st_dev == s.st_dev && now.st_ino == s.st_ino; };
    QByteArray at;
    int fd = -1;
    for (int i = 0; i < 100 && fd < 0; ++i) {
        at = QFile::encodeName(stem + QString::number(QRandomGenerator::global()->generate64(), 36));
        fd = ::open(at.constData(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);   // nobody else reads it while written
        if (fd < 0 && errno != EEXIST) break;
    }
    if (fd < 0) return *why = QString::fromLocal8Bit(std::strerror(errno)), false;
    struct stat mine;   // the file written: kept open until it is known to be at f
    if (::fstat(fd, &mine) != 0) { const int e = errno; ::close(fd), ::unlink(at.constData()); return *why = QString::fromLocal8Bit(std::strerror(e)), false; }
    const QByteArray to = QFile::encodeName(f);
    // the mode it gets: that of the file replaced (a private file stays private), else the usual one (0666 less the umask)
    mode_t mode = 0;
    struct stat old;
    if (replace && ::lstat(to.constData(), &old) == 0 && S_ISREG(old.st_mode)) mode = old.st_mode & 07777;
    else mode = 0666 & ~kUmask;
    // a drive without modes (FAT, exFAT, some network drives) refuses fchmod: the file is written all the same
    const auto modeSet = [&] { return ::fchmod(fd, mode) == 0 || errno == EPERM || errno == EOPNOTSUPP || errno == ENOTSUP || errno == ENOSYS; };
    const bool written = writeAll(fd, data) && modeSet();
    bool done = false;
    int err = 0;
    if (written) {
        done = (replace ? ::rename(at.constData(), to.constData()) : ::link(at.constData(), to.constData())) == 0;
        err = errno;
    }
    if (done) {
        const bool ours = same(to, mine);
        if (!replace && same(at, mine)) ::unlink(at.constData());   // the second name, only while it is still the file written (renamed: gone already)
        ::close(fd);
        return ours || changed();   // another file at f: it is left as it is, and so is the temporary name
    }
    if (same(at, mine)) ::unlink(at.constData());   // only the file written, never one put there by another program
    ::close(fd);
    if (!written) return *why = u("Not written: ") + f, false;
    if (err == EEXIST) return exists();
    if (replace) return *why = QString::fromLocal8Bit(std::strerror(err)), false;
    // only where the drive has no hard links; any other failure of link(2) is said as it is
    if (err != EPERM && err != ENOTSUP && err != EOPNOTSUPP && err != ENOSYS && err != EXDEV && err != EMLINK) return *why = QString::fromLocal8Bit(std::strerror(err)), false;
    const int out = ::open(to.constData(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666);
    if (out < 0) return errno == EEXIST ? exists() : (*why = QString::fromLocal8Bit(std::strerror(errno)), false);
    struct stat made;
    const bool known = ::fstat(out, &made) == 0;
    done = known && writeAll(out, data);
    // a failed write: f removed only while it is still the file made here (another program may have put its own there)
    if (!done && known && same(to, made)) ::unlink(to.constData());
    const bool ours = done && same(to, made);
    ::close(out);
    if (!done) return *why = u("Not written: ") + f, false;
    return ours || changed();
#endif
}
QJsonObject Remote::put(const QString &cmd, const QString &f, bool replace, const QByteArray &data) {
    QString why;
    if (!place(f, replace, data, &why)) return why.endsWith('?') ? no(why, {cmd + QLatin1Char(' ') + f + u(" --replace")}) : no(u("Not saved: ") + why);
    return ok({{"file", f}});
}
QString Remote::path(const QString &p) const { return p.isEmpty() ? p : QDir::cleanPath(QDir(cwd_.isEmpty() ? QDir::currentPath() : cwd_).absoluteFilePath(p)); }

void Remote::add(const QString &n, const QString &args, const QString &help, const QString &example, std::function<QJsonObject(const QStringList &)> run) {
    commands_ << Command{n, args, help, example, std::move(run)};
}


Remote::Remote(MainWindow *w) : QObject(w), w_(w) {
    waitTimer_.setSingleShot(true);
    waitTimer_.setTimerType(Qt::PreciseTimer);   // a coarse timer may fire early (then set again) or up to 5 % late
    connect(&waitTimer_, &QTimer::timeout, this, &Remote::answerWaiting);
    qApp->installEventFilter(this);   // the modal dialogs shown: busy()
    using Args = const QStringList &;
    const auto nothing = [] { return no(u("No run open"), {"open FILE", "example tga-air"}); };
    const auto pick = [this](const QString &cmd, QComboBox *box, const QStringList &words, const QString &what) {   // a word for each entry of a box
        const int k = words.indexOf(what.toLower());
        if (k < 0) return no(u("Which one?"), QStringList(words).replaceInStrings(QRegularExpression("^"), cmd + ' '));
        box->setCurrentIndex(k);
        return ok(state());
    };
    const auto set = [this](const QString &cmd, QDoubleSpinBox *box, const QString &v, const QString &what) {
        double x = 0;
        if (!number(v, &x) || x < box->minimum() || x > box->maximum())
            return no(u("%1: from %2 to%3").arg(what).arg(box->minimum()).arg(u(" %1%2").arg(box->maximum()).arg(box->suffix())), {cmd});
        box->setValue(x);
        return ok(state());
    };
    add("help", "[COMMAND | instructions | methods | about]", "All commands; or a text of the Help menu, opened in the window (close it with: close)", "help zoom", [this](Args a) {
        const QString t = a.value(0).toLower();
        if (t == "instructions" || t == "methods" || t == "about") {
            if (QApplication::activeModalWidget()) return no(u("A dialog is open."), {"close"});
            t == "about" ? w_->about() : w_->help(t == "methods");
            const QWidget *d = QApplication::activeModalWidget();
            const auto *m = qobject_cast<const QMessageBox *>(d);
            const auto *b = d ? d->findChild<QTextBrowser *>("helpText") : nullptr;
            return ok({{"text", m ? plain(m->text()) : b ? b->toPlainText() : QString()}, {"next", "close"}});
        }
        QJsonArray all;
        for (const Command &c : commands_) if (t.isEmpty() || c.name == t) all << QJsonObject{{"command", c.name}, {"arguments", c.args}, {"help", c.help}, {"example", u("librethermal-cli --remote ") + c.example}};
        return all.isEmpty() ? no(u("No command ") + t, {"help"}) : ok({{"commands", all}});
    });
    add("state", "", "Run open, page, segments, all settings, answers, dialog in front, and whether a simulation is being played", "state", [this](Args) { return ok(state()); });
    add("open", "FILE", "Opens a run (instrument file, text export or saved run). It replaces the run shown", "open run.csv", [this](Args a) {
        const QString f = path(a.join(' '));
        if (f.isEmpty()) return no(u("Which file?"), {"open FILE"});
        if (!QFileInfo(f).isFile()) return no(u("No such file: ") + f);
        QString why;
        return w_->openRun(f, &why) ? ok(state()) : no(u("Not opened: ") + why);
    });
    add("example", "tga-air|tga-inert|dsc", "Shows a simulated run at once. It replaces the run shown", "example dsc", [this](Args a) {
        const int k = QStringList{"tga-air", "tga-inert", "dsc"}.indexOf(a.value(0).toLower());
        if (k < 0) return no(u("Which example?"), {"example tga-air", "example tga-inert", "example dsc"});
        w_->showExample(k);
        return ok(state());
    });
    add("simulate", "tga-air|tga-inert|dsc", "Plays a simulated run in about 8 s. Answers \"busy\"; then: wait", "simulate tga-air", [this, pick](Args a) {
        if (const QJsonObject e = pick("simulate", w_->simKind_, {"tga-air", "tga-inert", "dsc"}, a.value(0)); !e["ok"].toBool()) return e;
        w_->simulate_->click();
        return ok({{"busy", true}, {"next", "wait"}});
    });
    add("stop", "", "Stops the simulation; what was played stays and is analysed", "stop", [this](Args) {
        if (!running()) return no(u("No simulation is being played."));
        w_->stop_->click();
        return ok(state());
    });
    add("wait", "[SECONDS]", "Answers when the simulation has ended (at most SECONDS, 600 without)", "wait 30", [this](Args) { return ok(state()); });   // while one is played: read()
    add("clear", "", "Closes the run and resets the settings. The file is not changed", "clear", [this](Args) { w_->clearAll(); return ok(state()); });
    add("page", "TGA|DSC|COMPOSITION", "Shows the page TGA steps, DSC peaks or Composition", "page DSC", [this](Args a) {
        QStringList names;
        for (int i = 0; i < w_->modes_->count(); ++i) names << w_->modes_->item(i)->text();
        const int k = find(names, a.join(' '));
        if (k < 0) return no(u("Which page?"), names);
        if (!(w_->modes_->item(k)->flags() & Qt::ItemIsEnabled)) return no(k ? u("The run has no heat flow.") : u("The run has no mass."));
        w_->modes_->setCurrentRow(k);
        return ok(state());
    });
    add("name", "TEXT", "Sample name", "name calcium oxalate", [this](Args a) { w_->name_->setText(a.join(' ')); emit w_->name_->editingFinished(); return ok(state()); });
    add("mass", "MG | unknown", "Sample mass in mg; ΔH and ΔCp are calculated per gram of it", "mass 5.2", [this, set, nothing](Args a) {
        if (!w_->run_.size()) return nothing();
        return set("mass MG", w_->mass_, a.value(0) == "unknown" ? "0" : a.value(0), u("Sample mass"));
    });
    add("blank", "yes|no|unknown", "Whether a blank run was subtracted from the mass", "blank yes", [this, pick, nothing](Args a) { return w_->run_.size() ? pick("blank", w_->blank_, {"unknown", "yes", "no"}, a.value(0)) : nothing(); });
    add("gas", "SEGMENT|all inert|air|unknown", "Atmosphere of a segment (numbers as in state) or of all", "gas all inert", [this, pick, nothing](Args a) {
        const int count = w_->segments_->rowCount();
        if (!w_->run_.size()) return nothing();
        const bool all = a.value(0) == "all";
        const int k = a.value(0).toInt() - 1;
        if (!all && (k < 0 || k >= count)) return no(u("Which segment? 1 to %1, or all").arg(count), {"gas all inert", "gas 1 air"});
        QJsonObject o;
        for (int i = all ? 0 : k; i <= (all ? count - 1 : k); ++i) if (o = pick("gas " + a[0], qobject_cast<QComboBox *>(w_->segments_->cellWidget(i, 3)), {"unknown", "inert", "air"}, a.value(1)); !o["ok"].toBool()) return o;
        return o;
    });
    add("basis", "initial | dry | final | TEMPERATURE", "TGA: all mass % are of the initial mass, the dry mass (plateau after the volatile loss), the final mass, or the mass at this temperature (°C)", "basis 120", [this, set](Args a) {
        if (a.value(0) == "initial") { w_->refKind_->setCurrentIndex(0); return ok(state()); }
        if (a.value(0) == "dry" || a.value(0) == "final") { w_->refKind_->setCurrentIndex(a.value(0) == "dry" ? 2 : 3); return ok(state()); }
        const QJsonObject o = set("basis TEMPERATURE", w_->refTemp_, a.value(0), u("Temperature of the mass that is 100 %"));
        if (!o["ok"].toBool()) return o;
        w_->refKind_->setCurrentIndex(1);
        return ok(state());
    });
    add("reference", "FILE NAME [CONTENT%] | remove N | name N NAME | content N PERCENT | none", "Composition: adds a reference run (a pure polymer, or a formulation with this content in wt%); removes reference N, or renames it, or sets its content (N from 1, as in state); none removes all", "reference ps.csv Polystyrene", [this](Args a) {
        if (a.value(0) == "none") { w_->refs_.clear(); w_->keepReferences(); return ok(state()); }
        if (a.value(0) == "remove" || a.value(0) == "name" || a.value(0) == "content") {
            const int k = a.value(1).toInt() - 1;
            if (k < 0 || k >= w_->refs_.size()) return no(w_->refs_.isEmpty() ? u("No references") : u("Which reference? 1 to %1").arg(w_->refs_.size()), {"state"});
            if (a[0] == "remove") w_->refs_.removeAt(k);
            else if (a[0] == "name") {
                const QString n = a.mid(2).join(' ').trimmed();
                if (n.isEmpty()) return no(u("Which name?"), {"reference name N NAME"});
                w_->refs_[k].name = n;
            } else {
                double c = 0;
                if (!number(QString(a.value(2)).remove('%'), &c) || !(c > 0 && c <= 100)) return no(u("Content in wt%: above 0, at most 100."), {"reference content N PERCENT"});
                w_->refs_[k].contentPct = c;
            }
            w_->keepReferences();
            return ok(state());
        }
        QString why;
        const double c = a.size() > 2 ? QString(a[2]).remove('%').toDouble() : 100;
        if (a.size() < 2 || !(c > 0 && c <= 100)) return no(u("Which file, and what is it?"), {"reference FILE NAME"});
        return w_->addReference(path(a[0]), a[1], c, &why) ? ok(state()) : no(why);
    });
    add("range", "FROM TO | auto", "Composition: the temperatures used, in °C; auto for both, or for one of them (FROM auto, auto TO)", "range 200 650", [this](Args a) {
        const bool all = a.size() == 1 && a[0] == "auto";
        bool x = a.value(0) == "auto", y = a.value(1) == "auto";
        const bool autoFrom = x, autoTo = y;
        // rounded as the boxes show them (whole degrees), so the window and the remote agree: 0.4 is 0, i.e. refused
        const auto shown = [](double v, const QDoubleSpinBox *box) { const double k = std::pow(10.0, box->decimals()); return std::round(v * k) / k; };
        const double from = autoFrom ? NAN : shown(a.value(0).toDouble(&x), w_->compFrom_), to = autoTo ? NAN : shown(a.value(1).toDouble(&y), w_->compTo_);
        const bool fine = all || (a.size() == 2 && x && y && (autoFrom || (from > 0 && from <= w_->compFrom_->maximum())) && (autoTo || (to > 0 && to <= w_->compTo_->maximum())) &&
                                  (autoFrom || autoTo || to >= from + 80));
        if (!fine) return no(u("From and to in °C, at least 80 K apart; auto for either or both."), {"range FROM TO", "range FROM auto", "range auto TO", "range auto"});
        w_->compose_.from = all ? NAN : from, w_->compose_.to = all ? NAN : to, w_->compositionTables(), w_->refresh();
        return ok(state());
    });
    add("shift", "KELVIN", "Composition: how far a reference may move beside its heating rate's shift", "shift 20", [this, set](Args a) { return set("shift KELVIN", w_->compShift_, a.value(0), u("Largest shift")); });
    add("use-hint", "", "Takes the gas and heating rate that the file name states", "use-hint", [this](Args) {
        if (w_->hintBox_->isHidden()) return no(u("The name states nothing that the file does not."));
        w_->useHint_->click();
        return ok(state());
    });
    add("composition", "", "Amounts, limits and unexplained losses; the fields of librethermal-cli --compose --json", "composition", [this, nothing](Args) {
        if (!w_->run_.size() || w_->refs_.isEmpty()) return nothing();
        return ok(thermal::toJson({w_->composition()}));
    });
    add("smoothing", "KELVIN", "TGA: smoothing window of the DTG in K", "smoothing 10", [this, set](Args a) { return set("smoothing KELVIN", w_->dtgWindow_, a.value(0), u("DTG smoothing window")); });
    add("smallest", "PERCENT", "TGA: smallest mass loss listed as a step, in % of the basis", "smallest 0.5", [this, set](Args a) { return set("smallest PERCENT", w_->minStep_, a.value(0), u("Smallest mass loss listed")); });
    add("exo", "up|down", "DSC: exothermic direction of the heat flow", "exo up", [this, pick](Args a) { return pick("exo", w_->exo_, {"up", "down"}, a.value(0)); });
    add("baseline", "linear|sigmoidal", "DSC: baseline under the peaks", "baseline linear", [this, pick](Args a) { return pick("baseline", w_->baseline_, {"linear", "sigmoidal"}, a.value(0)); });
    add("crystallinity", "off | PE|PP|PET|other [DH100_J_G] [POLYMER_PERCENT]", "DSC: the polymer's crystallinity (ΔHm − ΔHcc) / (ΔH100 × fraction); a ΔH100 of your own replaces the built-in one", "crystallinity PET 140 100", [this](Args a) {
        const QString p = a.value(0).toLower();
        const int k = p == "off" ? 0 : p.isEmpty() ? -1 : w_->polymer_->findData(p == "other" ? p : p.toUpper());
        if (k < 0 || a.size() > 3 || (p == "off" && a.size() > 1) || (p == "other" && a.size() < 2)) return no(u("Which polymer?"), {"crystallinity off", "crystallinity PE", "crystallinity PP", "crystallinity PET", "crystallinity other DH100 [POLYMER_PERCENT]"});
        double dh = NAN, frac = NAN;
        if (a.size() > 1 && (!number(a.value(1), &dh) || dh < 0.01 || dh > w_->dh100_->maximum())) return no(u("ΔH100: J/g, above 0 and up to %1").arg(w_->dh100_->maximum()), {"crystallinity PET 140"});
        if (a.size() > 2 && (!number(a.value(2), &frac) || frac < w_->polyFraction_->minimum() || frac > 100)) return no(u("Polymer in sample: %1 to 100 %").arg(w_->polyFraction_->minimum()), {"crystallinity PP 207 60"});
        w_->polymer_->setCurrentIndex(k);
        if (!std::isfinite(dh) && p != "off")   // no value given: the built-in one (also when this polymer was already chosen)
            for (const thermal::PolymerRef &r : thermal::polymerReferences())
                if (r.key.toLower() == p) dh = r.dH100;
        if (std::isfinite(dh)) w_->dh100_->setValue(dh);
        if (std::isfinite(frac)) w_->polyFraction_->setValue(frac);
        return ok(state());
    });
    add("glass", "add FROM TO [SEGMENT] | remove N", "DSC: adds a glass-transition window (°C) in a segment (without: the one chosen in the window), or removes window N", "glass add 40 90 1", [this, nothing](Args a) {
        double from = 0, to = 0;
        if (!w_->run_.size()) return nothing();
        if (!w_->run_.hasHeatFlow()) return no(u("The run has no heat flow."));
        if (a.value(0) == "remove") {
            const int k = a.value(1).toInt() - 1;
            if (k < 0 || k >= w_->tgList_->count()) return no(u("Which window? The run has %1.").arg(w_->tgList_->count()), {"glass remove N"});
            w_->removeGlass(k);
            return ok(state());
        }
        if (a.value(0) != "add" || a.size() > 4 || !number(a.value(1), &from) || !number(a.value(2), &to) || from == to) return no(u("From which to which temperature (°C)?"), {"glass add FROM TO [SEGMENT]", "glass remove N"});
        for (const double x : {from, to}) if (x < w_->tgFrom_->minimum() || x > w_->tgFrom_->maximum()) return no(u("Window: from %1 to %2 °C").arg(w_->tgFrom_->minimum()).arg(w_->tgFrom_->maximum()));
        if (a.size() == 4) {
            const int k = w_->tgSeg_->findData(a[3].toInt() - 1);
            if (k < 0) return no(u("Segment %1 is no heating or cooling segment.").arg(a[3]), {"state"});
            w_->tgSeg_->setCurrentIndex(k);
        }
        w_->tgFrom_->setValue(from), w_->tgTo_->setValue(to);
        const int before = w_->tgList_->count();
        QString why;
        if (!w_->addGlass(w_->tgSeg_->currentIndex() < 0 ? -1 : w_->tgSeg_->currentData().toInt(), w_->tgFrom_->value(), w_->tgTo_->value(), &why)) return no(why);
        return w_->tgList_->count() > before ? ok(state()) : no(u("Window not added."));
    });
    add("answers", "", "What the window says on the right: each answer, why, what to do, and what was checked", "answers", [this, nothing](Args) { return w_->analysed_ ? answersNow() : nothing(); });
    add("details", "", "Opens Details, the figures behind the answers (close it with: close)", "details", [this, nothing](Args) {
        if (!w_->analysed_) return nothing();
        w_->showDetails();
        return ok({{"text", w_->detailsText_->toPlainText()}, {"next", "close"}});
    });
    add("table", "", "The table of the page: columns with their meaning, and rows", "table", [this](Args) { return tableNow(); });
    add("save", "FILE.json [--replace]", "Saves the run with data, settings and results", "save run.thermal.json", [this, nothing](Args a) {
        if (!w_->analysed_) return nothing();
        QString f;
        bool replace = false;
        if (const QJsonObject e = target(a, u("save"), &f, &replace); !e.isEmpty()) return e;
        return put(u("save"), f, replace, w_->runBytes());
    });
    add("report", "FILE.txt [--replace]", "Saves the report as text", "report report.txt", [this, nothing](Args a) {
        if (!w_->analysed_) return nothing();
        QString f;
        bool replace = false;
        if (const QJsonObject e = target(a, u("report"), &f, &replace); !e.isEmpty()) return e;
        return put(u("report"), f, replace, w_->reportBytes());
    });
    add("export", "FILE [--replace]", "Saves the table of the page as text with tabs", "export steps.txt", [this](Args a) {
        const QJsonObject t = tableNow();
        if (!t["ok"].toBool()) return t;
        QString f;
        bool replace = false;
        if (const QJsonObject e = target(a, u("export"), &f, &replace); !e.isEmpty()) return e;
        return put(u("export"), f, replace, t["text"].toString().toUtf8());
    });
    add("zoom", "FROM TO [LOW HIGH] | reset", "The temperature range in the plot (°C), and the range of the left axis if given", "zoom 200 400", [this, nothing](Args a) {
        double v[4] = {0, 0, 0, 0};
        if (!w_->run_.size()) return nothing();
        if (a.value(0) == "reset") { w_->plot_->resetView(); return ok(); }
        bool good = a.size() == 2 || a.size() == 4;
        for (int i = 0; good && i < a.size(); ++i) good = number(a[i], &v[i]);
        if (!good || v[0] == v[1] || (a.size() == 4 && v[2] == v[3])) return no(u("From which to which temperature (°C)?"), {"zoom FROM TO", "zoom FROM TO LOW HIGH", "zoom reset"});
        w_->plot_->showX(std::min(v[0], v[1]), std::max(v[0], v[1]));
        if (a.size() == 4) w_->plot_->zoomTo(v[0], v[1], v[2], v[3]);
        return ok();
    });
    const auto toggle = [](QAction *x, const QString &t) {
        if (t != "on" && t != "off") return no(u("On or off?"), {"on", "off"});
        if (x && x->isChecked() != (t == "on")) x->trigger();
        return ok();
    };
    add("points", "on|off", "A marker at each measured point", "points on", [this, toggle](Args a) {
        QAction *p = nullptr;
        for (QAction *x : w_->menuBar()->findChildren<QAction *>()) if (x->property("commands").toString() == "points") p = x;
        return toggle(p, a.value(0));
    });
    add("panel", "on|off", "The analysis panel at the left", "panel off", [this, toggle](Args a) { return toggle(w_->showLeft_, a.value(0)); });
    add("theme", "light|dark|system", "Appearance of the window", "theme light", [this](Args a) {
        for (QAction *x : w_->menuBar()->findChildren<QAction *>()) if (!a.isEmpty() && x->property("theme").toString() == a[0]) { x->trigger(); return ok({{"theme", a[0]}}); }
        return no(u("Which theme?"), {"light", "dark", "system"});
    });
    add("picture", "FILE.png [--replace]", "The window, or the dialog in front, as a picture", "picture window.png", [this](Args a) {
        QString f;
        bool replace = false;
        if (const QJsonObject e = target(a, u("picture"), &f, &replace); !e.isEmpty()) return e;
        QByteArray png;
        QBuffer buffer(&png);
        if (!buffer.open(QIODevice::WriteOnly) || !front()->grab().save(&buffer, "PNG")) return no(u("Not saved: ") + f);
        QJsonObject o = put(u("picture"), f, replace, png);
        if (o["ok"].toBool()) o["shows"] = titleOf(front());
        return o;
    });
    add("close", "", "Closes the dialog in front (Help, About, Details)", "close", [this](Args) {
        if (front() == w_) return no(u("No dialog is open."));
        front()->close();
        return ok();
    });
    // the window closes without a question; here a simulation being played is asked about, as it would be lost
    add("quit", "[--anyway]", "Closes the program. The run is not saved. While a simulation is played it asks first: --anyway closes all the same", "quit", [this](Args a) {
        if (running() && !a.contains(u("--anyway"))) return no(u("A simulation is being played and is lost when the program closes. Quit all the same?"), {"wait", "quit --anyway"});
        if (running()) w_->stopSimulation();
        if (auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget())) d->reject();   // Help or About: nothing is lost
        quitting_ = true, quitWhy_.clear();
        QTimer::singleShot(100, this, [this] {
            // closing stays set while the program ends; only a close that did not happen takes it back
            if (QApplication::activeModalWidget() || busy()) { quitting_ = false, quitWhy_ = u("Not closed: a dialog was open."); return; }
            if (!w_->close()) { quitting_ = false, quitWhy_ = u("Not closed."); return; }
            QApplication::quit();
        });
        return ok({{"closing", true}});
    });
    bind();
    connect(w_, &MainWindow::simulated, this, &Remote::answerWaiting);
}

bool Remote::running() const { return w_->simulating_; }
QWidget *Remote::front() const {
    if (QWidget *m = QApplication::activeModalWidget()) return m;
    return w_->details_ && w_->details_->isVisible() ? static_cast<QWidget *>(w_->details_) : w_;
}

static QJsonValue real(double v) { return std::isfinite(v) ? QJsonValue(v) : QJsonValue(); }
QJsonObject Remote::state() const {
    const auto &r = w_->run_;
    const auto &s = w_->settings_;
    QJsonObject o{{"run_open", r.size() > 0}, {"simulation_playing", running()}, {"page", w_->modes_->currentItem() ? w_->modes_->currentItem()->text() : QString()},
                  {"dialog", front() == w_ ? QString() : titleOf(front())}, {"status", w_->status_->text()}};
    if (running()) o["busy"] = true;
    if (quitting_) o["closing"] = true;
    if (!quitWhy_.isEmpty()) o["quit"] = quitWhy_;
    QJsonArray refs;
    for (int k = 0; k < w_->refs_.size(); ++k) refs << QJsonObject{{"number", k + 1}, {"name", w_->refs_[k].name}, {"content_wt_percent", w_->refs_[k].contentPct}};
    o["references"] = refs;
    o["composition_range_C"] = QJsonArray{real(w_->compose_.from), real(w_->compose_.to)};   // null: automatic
    o["composition_largest_shift_K"] = w_->compose_.maxShiftK;
    QJsonArray glass, segs;
    for (int i = 0; i < w_->tgList_->count(); ++i) glass << u("%1: ").arg(i + 1) + w_->tgList_->item(i)->text();
    o["settings"] = QJsonObject{{"mass_percent_of", w_->massBasis()}, {"dtg_smoothing_window_K", s.tga.dtgWindowK}, {"smallest_mass_loss_listed_percent", s.tga.minStepPct},
                                {"exothermic_direction", w_->exo_->currentText()}, {"baseline_under_peaks", w_->baseline_->currentText()}, {"glass_transition_windows", glass},
                                {"crystallinity", QJsonObject{{"polymer", s.crystal.polymer.isEmpty() ? QStringLiteral("off") : s.crystal.polymer}, {"dH100_J_g", real(s.crystal.polymer.isEmpty() ? s.crystal.dH100 : w_->analysis_.crystal.dH100)},
                                                              {"polymer_percent", 100 * s.crystal.fraction}, {"source", w_->analysis_.crystal.source},
                                                              {"result", s.crystal.polymer.isEmpty() ? QString() : thermal::crystallinityText(w_->analysis_.crystal)}}}};
    if (!r.size()) return o;
    for (int k = 0; k < r.segments.size(); ++k) {
        const auto &g = r.segments[k];
        segs << QJsonObject{{"segment", k + 1}, {"kind", thermal::segmentTypeName(g.type)}, {"from_C", real(g.tStart)}, {"to_C", real(g.tEnd)}, {"rate_K_per_min", real(g.rate)}, {"gas", thermal::atmosphereName(g.atmosphere)}};
    }
    o["file"] = r.path, o["sample_name"] = r.name, o["sample_mass_mg"] = real(r.sampleMass), o["blank_subtracted"] = w_->blank_->currentText(), o["measured_points"] = int(r.size()), o["segments"] = segs;
    if (w_->analysed_) o["answers"] = answersNow()["answers"];
    return o;
}
QJsonObject Remote::answersNow() const {
    const bool dsc = w_->modes_->currentRow() == 1;
    const auto &a = w_->analysis_.assessment;
    QJsonArray l;
    for (const auto &x : a.answers) if (x.dsc == dsc) l << QJsonObject{{"about", x.name}, {"verdict", thermal::answerWords(x.level)}, {"why", x.text}, {"what_to_do", x.todo}};
    return ok({{"answers", l}, {"checked", dsc ? a.checkedDsc : a.checkedTga}});
}
QJsonObject Remote::tableNow() const {
    if (!w_->analysed_) return no(u("No run open"), {"open FILE", "example tga-air"});
    QTableWidget *t = w_->results_;   // the columns that the page shows
    QStringList heads;
    QVector<int> columns;
    QJsonObject m;
    for (int j = 0; j < t->columnCount(); ++j) {
        if (t->isColumnHidden(j)) continue;
        columns << j, heads << t->horizontalHeaderItem(j)->text().replace('\n', ' ');
        m[heads.last()] = t->horizontalHeaderItem(j)->toolTip();
    }
    QJsonArray rows;
    QString text = heads.join('\t') + '\n';
    for (int i = 0; i < t->rowCount(); ++i) {
        QStringList v;
        for (int j : columns) v << (t->item(i, j) ? t->item(i, j)->text().remove(QChar(0x2060)).replace(QChar(0xa0), ' ').replace('\n', ' ') : QString());
        rows << list(v), text += v.join('\t') + '\n';
    }
    return ok({{"columns", list(heads)}, {"meaning", m}, {"rows", rows}, {"text", text}});
}
bool Remote::eventFilter(QObject *o, QEvent *e) {
    if (e->type() == QEvent::Show && o->isWidgetType()) {
        auto *d = static_cast<QWidget *>(o);
        if (d->isWindow() && d->isModal()) modal_ << qMakePair(QPointer<QWidget>(d), QThread::currentThread()->loopLevel());
    }
    return false;
}

bool Remote::busy() {
    // a modal dialog counts while it is shown, and after that while its event loop runs (exec has not returned)
    const int now = QThread::currentThread()->loopLevel();
    modal_.erase(std::remove_if(modal_.begin(), modal_.end(), [now](const auto &m) { return (!m.first || m.first->isHidden()) && now <= m.second; }), modal_.end());
    return !modal_.isEmpty();
}

// whether a command may be carried out now (also a wait, which read() keeps open itself); empty: it may
QJsonObject Remote::refused(const QString &n, const QStringList &a) {
    // what only informs (state, the list of commands) may come at any time; help that opens a dialog may not
    const bool info = n == "state" || (n == "help" && !QStringList{"instructions", "methods", "about"}.contains(a.value(0).toLower()));
    if (quitting_ && !info) return no(u("closing"));
    if (running() && !QStringList{"state", "help", "close", "wait", "stop", "picture", "quit", "zoom", "points", "panel", "theme"}.contains(n)) return no(u("A simulation is being played."), {"wait", "stop"});
    const bool dialogToo = QStringList{"state", "help", "picture", "close", "wait", "quit"}.contains(n)
                           && !(n == "help" && !info);   // help that opens a window: not over a dialog
    if (QApplication::activeModalWidget() && !dialogToo) return no(u("A dialog is open. Close it first."), {"close"});
    // a dialog closed, but the window action that showed it has not returned yet
    if (!dialogToo && busy()) return no(u("busy"), {"state"});
    if (depth_ > 0 && !info) return no(u("Another command is carried out. Try again."));
    return {};
}
QJsonObject Remote::handle(const QJsonObject &q) {
    const QString n = q["cmd"].toString().toLower();
    QStringList a, names;
    for (const auto &v : q["args"].toArray()) a << v.toVariant().toString();
    if (const QJsonObject e = refused(n, a); !e.isEmpty()) return e;
    for (const Command &c : commands_) {
        names << c.name;
        if (c.name != n) continue;
        const QString before = cwd_;
        cwd_ = q["cwd"].toString();
        const QPointer<Remote> self(this);
        ++depth_;
        QJsonObject o = c.run(a);
        if (self) --depth_, cwd_ = before;
        return o;
    }
    return no(n.isEmpty() ? u("Which command?") : u("No command ") + n, names);
}

static constexpr qint64 kLongest = 1 << 20;   // bytes of one command
static constexpr int kClients = 8;            // connections at once
static constexpr int kWaitMs = 10000;         // for a whole command: else the connection is dropped

// The clock of a connection: its timer drops the connection at the end, and read() checks the same monotonic end before
// it takes a complete command (when the window was held up, a readyRead may be handled before the overdue timer).
static void clockOn(QLocalSocket *s) {
    if (auto *t = s->findChild<QTimer *>(u("wait"))) t->start(kWaitMs);
    s->setProperty("deadline", QDeadlineTimer(kWaitMs, Qt::PreciseTimer).deadlineNSecs());
}
static void clockOff(QLocalSocket *s) {
    if (auto *t = s->findChild<QTimer *>(u("wait"))) t->stop();
    s->setProperty("deadline", QVariant());
}
static bool late(const QLocalSocket *s) {
    const QVariant d = s->property("deadline");
    return d.isValid() && QDeadlineTimer::current(Qt::PreciseTimer).deadlineNSecs() >= d.toLongLong();
}
static void send(QLocalSocket *s, const QJsonObject &o) { s->write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n'), s->flush(); }

Remote::~Remote() {
    if (server_) server_->close();   // the socket goes before the lock is let go
}

bool Remote::listen(QString *why) {
    if (server_ && server_->isListening()) return true;
    const QString another = u("Commands (librethermal-cli --remote) go to the window opened first");
    const auto refuse = [&](const QString &e) {
        *why = e;
        lock_.reset();
        return false;
    };
    QString err;
    const QString name = thermalSocketName(&err, true);
    if (name.isEmpty()) return refuse(u("No commands from outside: ") + err);
    // one window per user: the lock first, before anything at the socket is touched. It is held as long as the window
    // lives, so a busy window is not taken for a crashed one
    if (!lock_) {
        auto lock = std::make_unique<QLockFile>(remoteLockPath(name));
        lock->setStaleLockTime(0);   // stale only when its program is gone
        if (!lock->tryLock(0))
            return refuse(lock->error() == QLockFile::LockFailedError ? another : u("No commands from outside: cannot lock ") + remoteLockPath(name));
        lock_ = std::move(lock);
    }
#ifdef Q_OS_UNIX
    // something at the socket's place while we hold the lock: removed only when it is our own socket and nobody answers
    // (left by a crash); a live one or anything else stays, and we refuse
    {
        const QByteArray at = QFile::encodeName(name);
        struct stat st;
        if (::lstat(at.constData(), &st) == 0) {
            if (!S_ISSOCK(st.st_mode) || st.st_uid != ::getuid()) return refuse(u("No commands from outside: %1 is in the way").arg(name));
            QLocalSocket other;
            other.connectToServer(name);
            if (other.waitForConnected(1000)) return refuse(another);
            if (other.error() != QLocalSocket::ConnectionRefusedError) return refuse(u("No commands from outside: %1: %2").arg(name, other.errorString()));
            QLocalServer::removeServer(name);
        }
    }
#else
    // whoever answers at the name already keeps it: Windows lets a second listener share a pipe name, so this is the check there
    {
        QLocalSocket other;
        other.connectToServer(name);
        if (other.waitForConnected(300)) return refuse(another);
        if (other.error() != QLocalSocket::ServerNotFoundError) return refuse(u("No commands from outside: %1: %2").arg(name, other.errorString()));
    }
#endif
    if (!server_) {
        server_ = new QLocalServer(this);
        connect(server_, &QLocalServer::newConnection, this, [this] {
            while (QLocalSocket *s = server_->nextPendingConnection()) {
                connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
                if (clients_ >= kClients) {
                    send(s, no(u("Too many connections at once. Try again.")));
                    s->disconnectFromServer();
                    continue;
                }
                ++clients_;
                s->setProperty("counted", true);
                const auto gone = [this, s] { if (s->property("counted").toBool()) s->setProperty("counted", false), --clients_; };
                connect(s, &QLocalSocket::disconnected, this, gone);
                connect(s, &QObject::destroyed, this, [this](QObject *x) { if (x->property("counted").toBool()) --clients_; });
                connect(s, &QLocalSocket::disconnected, this, [this, s] {   // its open wait goes with it
                    const auto n = waiting_.size();
                    waiting_.erase(std::remove_if(waiting_.begin(), waiting_.end(), [s](const Waiting &x) { return !x.socket || x.socket == s; }), waiting_.end());
                    if (waiting_.size() != n) scheduleWait();
                });
                s->setReadBufferSize(kLongest);
                auto *wait = new QTimer(s);   // a command not complete in time: the connection goes
                wait->setObjectName(u("wait"));
                wait->setSingleShot(true);
                wait->setTimerType(Qt::PreciseTimer);   // a coarse timer may fire up to 5 % early: a command in time would be dropped
                connect(wait, &QTimer::timeout, s, [s] { s->abort(); });
                clockOn(s);
                connect(s, &QLocalSocket::readyRead, this, [this, s] { read(s); });
                read(s);
            }
        });
    }
#ifdef Q_OS_WIN
    server_->setSocketOptions(QLocalServer::UserAccessOption);   // the pipe: this user only
#else
    // the socket's folder is this user's alone (remotename.h); no options: Qt would put a new socket over an old one
    server_->setSocketOptions(QLocalServer::NoOptions);
#endif
    if (!server_->listen(name)) return refuse(u("No commands from outside: ") + server_->errorString());
    return true;
}

void Remote::read(QLocalSocket *s) {
    const QPointer<QLocalSocket> there = s;
    // too long: said once, the rest is read and dropped. Hanging up while the sender still writes loses the answer on macOS
    if (s->property("dropped").toBool()) { s->readAll(); return; }
    if (s->bytesAvailable() >= kLongest && !s->canReadLine()) { s->setProperty("dropped", true), s->readAll(), send(s, no(u("The command is too long."))); return; }
    // the clock of the connection (10 s for a whole command) runs on over parts of a command; it starts again after each
    // command answered, and stops while one is carried out or a wait is open
    auto *timer = s->findChild<QTimer *>(u("wait"));
    bool answered = false;
    while (there && s->canReadLine()) {
        if (late(s)) return s->abort();   // as the timer would have done
        clockOff(s);
        answered = true;
        QJsonParseError e;
        const auto d = QJsonDocument::fromJson(s->readLine(), &e);
        if (!d.isObject()) { send(s, no(u("No JSON object: ") + e.errorString())); continue; }
        const QJsonObject q = d.object();
        const auto a = q["args"].toArray();
        if (q["cmd"].toString().toLower() == "wait" && !quitting_) {
            double t = 600;
            if (!a.isEmpty() && (!number(a.at(0).toVariant().toString(), &t) || t < 0 || t > 86400)) { send(s, no(u("How many seconds?"), {"wait 600"})); continue; }
            if (running()) {
                QStringList args;
                for (const auto &v : a) args << v.toVariant().toString();
                if (const QJsonObject why = refused(q["cmd"].toString().toLower(), args); !why.isEmpty()) { send(s, why); continue; }
                if (waitsOn(s)) { send(s, no(u("A wait of this connection is open already."))); continue; }   // one at a time
                waiting_ << Waiting{s, QDeadlineTimer(qint64(t * 1000), Qt::PreciseTimer)};
                scheduleWait();
                continue;
            }
        }
        s->setProperty("inCommand", s->property("inCommand").toInt() + 1);   // this connection's own command is carried out
        const QJsonObject o = handle(q);
        if (!there) return;
        s->setProperty("inCommand", s->property("inCommand").toInt() - 1);
        send(s, o);
    }
    // the next command in time: from this connection's own state (a command of another one carried out meanwhile does not matter)
    if (there && timer && answered && s->property("inCommand").toInt() == 0 && !waitsOn(s)) clockOn(s);
}
bool Remote::waitsOn(const QLocalSocket *s) const {
    for (const Waiting &x : waiting_) if (x.socket == s) return true;
    return false;
}
// the one timer of the open waits: at the soonest end (monotonic, precise); answerWaiting sets it again for the rest
void Remote::scheduleWait() {
    qint64 soonest = -1;
    for (const Waiting &x : waiting_) if (x.socket) { const qint64 r = x.until.remainingTime(); if (soonest < 0 || r < soonest) soonest = r; }
    if (soonest < 0) return waitTimer_.stop();
    waitTimer_.start(int(std::min<qint64>(soonest, std::numeric_limits<int>::max())));
}
void Remote::answerWaiting() {
    const auto all = std::exchange(waiting_, {});
    const bool busy = running();
    for (const Waiting &x : all) {
        if (!x.socket) continue;
        const auto again = [&x] { clockOn(x.socket); };   // answered: the connection's clock again
        if (!busy) send(x.socket, ok(state())), again();
        else if (!x.until.hasExpired()) waiting_ << x;
        else { QJsonObject o = state(); o["ok"] = false, o["error"] = u("The simulation is still being played."), o["choices"] = list({"wait"}); send(x.socket, o), again(); }
    }
    for (const Waiting &x : waiting_) if (x.socket) clockOff(x.socket);   // another wait of it still open
    scheduleWait();
}

void Remote::bind() {
    MainWindow &w = *w_;
    name(w.addRef_, "reference"), name(w.removeRef_, "reference"), name(w.refTable_, "reference"), name(w.modes_, "page"), name(w.refKind_, "basis"), name(w.refTemp_, "basis"), name(w.dtgWindow_, "smoothing"), name(w.minStep_, "smallest"), name(w.exo_, "exo"), name(w.baseline_, "baseline"), name(w.polymer_, "crystallinity"), name(w.dh100_, "crystallinity"), name(w.polyFraction_, "crystallinity");
    for (QWidget *x : {static_cast<QWidget *>(w.tgFrom_), static_cast<QWidget *>(w.tgTo_), static_cast<QWidget *>(w.tgSeg_), static_cast<QWidget *>(w.addTg_), static_cast<QWidget *>(w.removeTg_), static_cast<QWidget *>(w.tgList_)}) name(x, "glass");
    name(w.plot_, "zoom"), name(w.results_, "table|export"), name(w.name_, "name"), name(w.simulate_, "simulate"), name(w.simKind_, "simulate|example"), name(w.stop_, "stop"), name(w.clear_, "clear");
    name(w.compFrom_, "range"), name(w.compTo_, "range"), name(w.compShift_, "shift"), name(w.useHint_, "use-hint"), name(w.mass_, "mass"), name(w.blank_, "blank"), name(w.segments_, "gas"), name(w.checked_, "answers|details"), name(w.open_, "open"), name(w.save_, "save"), name(w.report_, "report"), name(w.showLeft_, "panel");
    for (QAction *a : w.findChildren<QAction *>()) {
        const QString t = a->text();
        if (t == "Quit") name(a, "quit");
        else if (t == "Instructions" || t == "Methods and references" || t == "About LibreThermal") name(a, "help");
    }
}
QStringList Remote::uncovered() const {
    QStringList out, names;
    for (const Command &c : commands_) names << c.name;
    const auto look = [&](const QObject *o, const QString &what) {
        const QStringList mine = o->property("commands").toString().split('|', Qt::SkipEmptyParts);
        if (mine.isEmpty()) out << what + u(" has no command");
        for (const QString &m : mine) if (!names.contains(m)) out << what + u(": no command ") + m;
    };
    const std::function<void(const QList<QAction *> &)> menu = [&](const QList<QAction *> &l) {
        for (const QAction *a : l) if (a->menu()) menu(a->menu()->actions()); else if (!a->isSeparator()) look(a, u("Menu ") + a->text());
    };
    menu(w_->menuBar()->actions());
    QList<QWidget *> all = w_->centralWidget()->findChildren<QWidget *>();
    for (const QDialog *d : w_->findChildren<QDialog *>()) all += d->findChildren<QWidget *>();   // the dialogs that are open
    for (const QWidget *x : all) {
        const bool button = qobject_cast<const QAbstractButton *>(x), text = qobject_cast<const QTextBrowser *>(x);
        const bool other = qobject_cast<const QComboBox *>(x) || qobject_cast<const QLineEdit *>(x) || qobject_cast<const QAbstractSpinBox *>(x) || qobject_cast<const QTabBar *>(x) || qobject_cast<const QAbstractItemView *>(x) || qobject_cast<const Plot *>(x) || (qobject_cast<const QLabel *>(x) && static_cast<const QLabel *>(x)->text().contains("<a "));
        if (!button && !text && !other) continue;
        bool inner = x->objectName().startsWith("qt_");   // the parts Qt makes of a box, a row of tabs or a table
        for (const QObject *p = x->parent(); p; p = p->parent()) inner = inner || qobject_cast<const QHeaderView *>(x) || qobject_cast<const QComboBox *>(p) || (button && (qobject_cast<const QTabBar *>(p) || (qobject_cast<const QTableView *>(p) && x->parent() == p)));
        if (!inner) look(x, QString::fromLatin1(x->metaObject()->className()) + ' ' + (button ? static_cast<const QAbstractButton *>(x)->text() : x->objectName() + x->toolTip()));
    }
    return out;
}
