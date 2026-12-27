#include "gui/remote.h"

#include "app/plot.h"
#include "app/theme.h"
#include "core/simulate.h"
#include "gui/mainwindow.h"

#include <QtWidgets>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>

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
QJsonObject written(const QString &f, const QByteArray &data) {
    QSaveFile out(f);
    if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size() || !out.commit()) return no(u("Not saved: ") + out.errorString());
    return ok({{"file", f}});
}
// FILE [--replace]: empty when it may be written
QJsonObject target(const QString &f, bool replace, const QString &cmd) {
    if (f.isEmpty()) return no(u("Which file?"), {cmd + u(" FILE")});
    if (QFileInfo(f).isDir()) return no(u("This is a folder: ") + f);
    if (!replace && QFileInfo::exists(f)) return no(u("%1 exists. Replace it?").arg(f), {cmd + QLatin1Char(' ') + f + u(" --replace")});
    return {};
}
void name(QObject *o, const char *commands) { o->setProperty("commands", QString::fromLatin1(commands)); }
}  // namespace

QString Remote::socketName() {
    const QString user = qEnvironmentVariable("USER", qEnvironmentVariable("USERNAME", "user"));
    return qEnvironmentVariable("LIBRETHERMAL_REMOTE", u("librethermal-") + user);
}
QString Remote::path(const QString &p) const { return p.isEmpty() ? p : QDir::cleanPath(QDir(cwd_.isEmpty() ? QDir::currentPath() : cwd_).absoluteFilePath(p)); }

void Remote::add(const QString &n, const QString &args, const QString &help, const QString &example, std::function<QJsonObject(const QStringList &)> run) {
    commands_ << Command{n, args, help, example, std::move(run)};
}


Remote::Remote(MainWindow *w) : QObject(w), w_(w) {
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
    add("reference", "FILE NAME [CONTENT%] | none", "Composition: adds a reference run (a pure polymer, or a formulation with this content in wt%); none removes all", "reference ps.csv Polystyrene", [this](Args a) {
        if (a.value(0) == "none") { w_->refs_.clear(); w_->keepReferences(); return ok(state()); }
        QString why;
        const double c = a.size() > 2 ? QString(a[2]).remove('%').toDouble() : 100;
        if (a.size() < 2 || !(c > 0 && c <= 100)) return no(u("Which file, and what is it?"), {"reference FILE NAME"});
        return w_->addReference(path(a[0]), a[1], c, &why) ? ok(state()) : no(why);
    });
    add("range", "FROM TO | auto", "Composition: the temperatures used, in °C", "range 200 650", [this](Args a) {
        const bool all = a.value(0) == "auto";
        bool x = false, y = false;
        const double from = a.value(0).toDouble(&x), to = a.value(1).toDouble(&y);
        if (!all && (!x || !y || from <= 0 || to < from + 80)) return no(u("From and to in °C, at least 80 K apart, or auto."), {"range FROM TO", "range auto"});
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
    add("save", "FILE.json [--replace]", "Saves the run with data, settings and results", "save run.thermal.json", [this, nothing](QStringList a) {
        const bool replace = a.removeAll(u("--replace"));
        const QString f = path(a.join(' '));
        if (!w_->analysed_) return nothing();
        if (const QJsonObject e = target(f, replace, "save"); !e.isEmpty()) return e;
        QString why;
        return w_->saveRunTo(f, &why) ? ok({{"file", f}}) : no(u("Not saved: ") + why);
    });
    add("report", "FILE.txt [--replace]", "Saves the report as text", "report report.txt", [this, nothing](QStringList a) {
        const bool replace = a.removeAll(u("--replace"));
        const QString f = path(a.join(' '));
        if (!w_->analysed_) return nothing();
        if (const QJsonObject e = target(f, replace, "report"); !e.isEmpty()) return e;
        QString why;
        return w_->saveReportTo(f, &why) ? ok({{"file", f}}) : no(u("Not saved: ") + why);
    });
    add("export", "FILE [--replace]", "Saves the table of the page as text with tabs", "export steps.txt", [this](QStringList a) {
        const bool replace = a.removeAll(u("--replace"));
        const QString f = path(a.join(' '));
        const QJsonObject t = tableNow();
        if (!t["ok"].toBool()) return t;
        if (const QJsonObject e = target(f, replace, "export"); !e.isEmpty()) return e;
        return written(f, t["text"].toString().toUtf8());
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
    add("picture", "FILE.png [--replace]", "The window, or the dialog in front, as a picture", "picture window.png", [this](QStringList a) {
        const bool replace = a.removeAll(u("--replace"));
        const QString f = path(a.join(' '));
        if (const QJsonObject e = target(f, replace, "picture"); !e.isEmpty()) return e;
        return front()->grab().save(f, f.endsWith(".png", Qt::CaseInsensitive) ? nullptr : "PNG") ? ok({{"file", f}, {"shows", titleOf(front())}}) : no(u("Not saved: ") + f);
    });
    add("close", "", "Closes the dialog in front (Help, About, Details)", "close", [this](Args) {
        if (front() == w_) return no(u("No dialog is open."));
        front()->close();
        return ok();
    });
    add("quit", "", "Closes the program. The run is not saved", "quit", [this](Args) { QTimer::singleShot(100, w_, [] { QApplication::quit(); }); return ok(); });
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
    QJsonArray glass, segs;
    for (int i = 0; i < w_->tgList_->count(); ++i) glass << u("%1: ").arg(i + 1) + w_->tgList_->item(i)->text();
    o["settings"] = QJsonObject{{"mass_percent_of", w_->massBasis()}, {"dtg_smoothing_window_K", s.tga.dtgWindowK}, {"smallest_mass_loss_listed_percent", s.tga.minStepPct},
                                {"exothermic_direction", w_->exo_->currentText()}, {"baseline_under_peaks", w_->baseline_->currentText()}, {"glass_transition_windows", glass}};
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
QJsonObject Remote::handle(const QJsonObject &q) {
    const QString n = q["cmd"].toString().toLower();
    QStringList a, names;
    for (const auto &v : q["args"].toArray()) a << v.toVariant().toString();
    cwd_ = q["cwd"].toString();
    for (const Command &c : commands_) names << c.name;
    if (!names.contains(n)) return no(n.isEmpty() ? u("Which command?") : u("No command ") + n, names);
    if (running() && !QStringList{"state", "help", "close", "wait", "stop", "picture", "quit", "zoom", "points", "panel", "theme"}.contains(n)) return no(u("A simulation is being played."), {"wait", "stop"});
    if (QApplication::activeModalWidget() && !QStringList{"state", "help", "picture", "close", "wait", "quit"}.contains(n)) return no(u("A dialog is open."), {"close"});
    return commands_[names.indexOf(n)].run(a);
}

static constexpr qint64 kLongest = 1 << 20;   // bytes of one command
bool Remote::listen(QString *why) {
    // the first window holds the lock as long as it lives: a busy one is not taken for a crashed one
    lock_ = std::make_unique<QLockFile>(QDir::temp().filePath(socketName() + ".lock"));
    lock_->setStaleLockTime(0);
    if (!lock_->tryLock(0)) { *why = u("Commands (librethermal-cli --remote) go to the window opened first"); return false; }
    QLocalSocket other;   // a socket left by a program that crashed is taken over, one that answers is not
    other.connectToServer(socketName());
    if (other.waitForConnected(300)) { *why = u("Commands (librethermal-cli --remote) go to the window opened first"); return false; }
    QLocalServer::removeServer(socketName());
    server_ = new QLocalServer(this);
    server_->setSocketOptions(QLocalServer::UserAccessOption);
    if (!server_->listen(socketName())) { *why = u("No commands from outside: ") + server_->errorString(); return false; }
    connect(server_, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *s = server_->nextPendingConnection()) {
            s->setReadBufferSize(kLongest);
            connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
            connect(s, &QLocalSocket::readyRead, this, [this, s] { read(s); });
            read(s);
        }
    });
    return true;
}
static void send(QLocalSocket *s, const QJsonObject &o) { s->write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n'), s->flush(); }
void Remote::read(QLocalSocket *s) {
    const QPointer<QLocalSocket> there = s;
    // too long: said once, the rest is read and dropped. Hanging up while the sender still writes loses the answer on macOS
    if (s->property("dropped").toBool()) { s->readAll(); return; }
    if (s->bytesAvailable() >= kLongest && !s->canReadLine()) { s->setProperty("dropped", true), s->readAll(), send(s, no(u("The command is too long."))); return; }
    while (there && s->canReadLine()) {
        QJsonParseError e;
        const auto d = QJsonDocument::fromJson(s->readLine(), &e);
        if (!d.isObject()) { send(s, no(u("No JSON object: ") + e.errorString())); continue; }
        const QJsonObject q = d.object();
        const auto a = q["args"].toArray();
        if (q["cmd"].toString().toLower() == "wait") {
            double t = 600;
            if (!a.isEmpty() && (!number(a.at(0).toVariant().toString(), &t) || t < 0 || t > 86400)) { send(s, no(u("How many seconds?"), {"wait 600"})); continue; }
            if (running()) {
                waiting_ << Waiting{s, QDateTime::currentMSecsSinceEpoch() + qint64(t * 1000)};
                QTimer::singleShot(int(t * 1000) + 5, this, &Remote::answerWaiting);
                continue;
            }
        }
        const QJsonObject o = handle(q);
        if (there) send(s, o);
    }
}
void Remote::answerWaiting() {
    const auto all = std::exchange(waiting_, {});
    const bool busy = running();
    for (const Waiting &x : all) {
        if (!x.socket) continue;
        if (!busy) send(x.socket, ok(state()));
        else if (QDateTime::currentMSecsSinceEpoch() < x.until) waiting_ << x;
        else { QJsonObject o = state(); o["ok"] = false, o["error"] = u("The simulation is still being played."), o["choices"] = list({"wait"}); send(x.socket, o); }
    }
}

void Remote::bind() {
    MainWindow &w = *w_;
    name(w.addRef_, "reference"), name(w.removeRef_, "reference"), name(w.refTable_, "reference"), name(w.modes_, "page"), name(w.refKind_, "basis"), name(w.refTemp_, "basis"), name(w.dtgWindow_, "smoothing"), name(w.minStep_, "smallest"), name(w.exo_, "exo"), name(w.baseline_, "baseline");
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
