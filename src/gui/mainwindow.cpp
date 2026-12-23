#include "gui/mainwindow.h"
#include "app/plot.h"
#include "app/theme.h"
#include "core/runfile.h"
#include "core/numeric.h"
#include "core/simulate.h"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTableWidget>
#include <QTextBrowser>
#include <QVBoxLayout>

using namespace thermal;

namespace {
QLabel *section(const QString &t, QWidget *p) {
    auto *l = new QLabel(t.toUpper(), p);
    l->setProperty("role", "section");
    return l;
}
QString f(double v, int d) { return std::isfinite(v) ? QString::number(v, 'f', d) : QStringLiteral("–"); }
QString levelColour(Finding::Level l) {
    return l == Finding::Stop ? QStringLiteral("#e5534b") : l == Finding::Warning ? QStringLiteral("#d4a72c") : QStringLiteral("#8b949e");
}
QTableWidget *table(const QStringList &head, QWidget *p) {
    auto *t = new QTableWidget(0, head.size(), p);
    t->setHorizontalHeaderLabels(head);
    t->verticalHeader()->hide();
    for (int j = 0; j < head.size(); ++j) {
        t->horizontalHeaderItem(j)->setTextAlignment((j ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
        t->horizontalHeader()->setSectionResizeMode(j, QHeaderView::ResizeToContents);
    }
    t->horizontalHeader()->setStretchLastSection(true);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    return t;
}
void setRow(QTableWidget *t, int r, const QStringList &v) {
    for (int j = 0; j < v.size(); ++j) {
        auto *it = new QTableWidgetItem(v[j]);
        it->setTextAlignment((j ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
        t->setItem(r, j, it);
    }
}
QDoubleSpinBox *spin(QWidget *p, double lo, double hi, int dec, double step, const QString &suffix) {
    auto *s = new QDoubleSpinBox(p);
    s->setRange(lo, hi);
    s->setDecimals(dec);
    s->setSingleStep(step);
    s->setSuffix(suffix);
    s->setKeyboardTracking(false);
    return s;
}
const char *kSimNames[] = {"LFP cathode, air (TGA)", "LFP cathode, inert (TGA)", "PE/PP separator (DSC)"};
}  // namespace

MainWindow::MainWindow() {
    setWindowTitle(QStringLiteral("LibreThermal · TGA and DSC analysis (analysis only)"));
    setAcceptDrops(true);
    auto *root = new QWidget(this);
    auto *rl = new QVBoxLayout(root);
    rl->setContentsMargins(0, 0, 0, 0);
    rl->setSpacing(0);
    auto *bar = new QFrame(root);
    bar->setObjectName(QStringLiteral("header"));
    auto *hl = new QHBoxLayout(bar);
    hl->setContentsMargins(16, 8, 16, 8);
    auto *brand = new QLabel(QStringLiteral("LibreThermal"), bar);
    brand->setProperty("role", "brand");
    auto *sub = new QLabel(QStringLiteral("Thermogravimetry and calorimetry · analysis only"), bar);
    sub->setProperty("role", "muted");
    hl->addWidget(brand);
    hl->addSpacing(10);
    hl->addWidget(sub);
    hl->addStretch(1);
    rl->addWidget(bar);
    auto *body = new QHBoxLayout;
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    rl->addLayout(body, 1);

    // left: the mode and its analysis settings
    left_ = new QFrame(root);
    left_->setObjectName(QStringLiteral("sidePanel"));
    left_->setProperty("side", "left");
    left_->setFixedWidth(260);
    auto *lv = new QVBoxLayout(left_);
    lv->setContentsMargins(12, 12, 12, 12);
    lv->addWidget(section(QStringLiteral("Mode"), left_));
    modes_ = new QListWidget(left_);
    modes_->addItems({QStringLiteral("TGA steps"), QStringLiteral("DSC peaks")});
    modes_->setCurrentRow(0);
    modes_->setFixedHeight(2 * modes_->sizeHintForRow(0) + 2 * modes_->frameWidth() + 4);
    lv->addWidget(modes_);
    lv->addSpacing(10);
    modeSettings_ = new QStackedWidget(left_);
    {   // TGA
        auto *w = new QWidget(modeSettings_);
        auto *v = new QVBoxLayout(w);
        v->setContentsMargins(0, 0, 0, 0);
        v->addWidget(section(QStringLiteral("Mass in % of"), w));
        refKind_ = new QComboBox(w);
        refKind_->addItems({QStringLiteral("First point"), QStringLiteral("Mass at temperature")});
        v->addWidget(refKind_);
        refTemp_ = spin(w, -100, 1500, 0, 10, QStringLiteral(" °C"));
        refTemp_->setValue(120);
        v->addWidget(refTemp_);
        v->addSpacing(8);
        v->addWidget(section(QStringLiteral("DTG window"), w));
        dtgWindow_ = spin(w, 1, 50, 1, 0.5, QStringLiteral(" K"));
        dtgWindow_->setToolTip(QStringLiteral("Savitzky–Golay derivative, second order, over this temperature span"));
        v->addWidget(dtgWindow_);
        smoothing_ = new QLabel(w);
        smoothing_->setProperty("role", "muted");
        smoothing_->setWordWrap(true);
        v->addWidget(smoothing_);
        v->addSpacing(8);
        v->addWidget(section(QStringLiteral("Smallest step"), w));
        minStep_ = spin(w, 0.05, 50, 2, 0.1, QStringLiteral(" %"));
        v->addWidget(minStep_);
        v->addStretch(1);
        modeSettings_->addWidget(w);
    }
    {   // DSC
        auto *w = new QWidget(modeSettings_);
        auto *v = new QVBoxLayout(w);
        v->setContentsMargins(0, 0, 0, 0);
        v->addWidget(section(QStringLiteral("Sign"), w));
        exo_ = new QComboBox(w);
        exo_->addItems({QStringLiteral("Exo up"), QStringLiteral("Exo down")});
        v->addWidget(exo_);
        v->addSpacing(8);
        v->addWidget(section(QStringLiteral("Baseline"), w));
        baseline_ = new QComboBox(w);
        baseline_->addItems({QStringLiteral("Linear"), QStringLiteral("Sigmoidal")});
        v->addWidget(baseline_);
        v->addSpacing(8);
        v->addWidget(section(QStringLiteral("Glass transition window"), w));
        auto *row = new QHBoxLayout;
        tgFrom_ = spin(w, -150, 600, 0, 5, QStringLiteral(" °C"));
        tgTo_ = spin(w, -150, 600, 0, 5, QStringLiteral(" °C"));
        tgFrom_->setValue(40), tgTo_->setValue(90);
        row->addWidget(tgFrom_);
        row->addWidget(new QLabel(QStringLiteral("to"), w));
        row->addWidget(tgTo_);
        v->addLayout(row);
        auto *segRow = new QHBoxLayout;
        segRow->addWidget(new QLabel(QStringLiteral("in"), w));
        tgSeg_ = new QComboBox(w);
        tgSeg_->setToolTip(QStringLiteral("The heating or cooling segment the window belongs to"));
        segRow->addWidget(tgSeg_, 1);
        v->addLayout(segRow);
        auto *row2 = new QHBoxLayout;
        addTg_ = new QPushButton(QStringLiteral("Add"), w);
        removeTg_ = new QPushButton(QStringLiteral("Remove"), w);
        row2->addWidget(addTg_);
        row2->addWidget(removeTg_);
        v->addLayout(row2);
        tgList_ = new QListWidget(w);
        tgList_->setMaximumHeight(90);
        v->addWidget(tgList_);
        tgEmpty_ = new QLabel(QStringLiteral("No window: set one and Add."), w);
        tgEmpty_->setProperty("role", "muted");
        v->addWidget(tgEmpty_);
        v->addStretch(1);
        modeSettings_->addWidget(w);
    }
    lv->addWidget(modeSettings_, 1);
    body->addWidget(left_);

    // centre: the curves, then the results
    auto *centre = new QWidget(root);
    auto *cv = new QVBoxLayout(centre);
    cv->setContentsMargins(10, 10, 10, 10);
    plot_ = new Plot(centre);
    plot_->setLabels(QStringLiteral("Temperature (°C)"), QStringLiteral("Mass (%)"));
    plot_->setFreeZoom(true);
    plot_->setPlaceholder(QStringLiteral("Open a TGA or DSC export (File ▸ Open), or Simulate."));
    results_ = table({QStringLiteral("Step"), QStringLiteral("Onset (°C)"), QStringLiteral("DTG peak (°C)"), QStringLiteral("Endset (°C)"),
                      QStringLiteral("Mass loss (%)"), QStringLiteral("Residue (%)"), QStringLiteral("Atmosphere")},
                     centre);
    auto *split = new QSplitter(Qt::Vertical, centre);
    split->addWidget(plot_);
    split->addWidget(results_);
    split->setSizes({520, 200});
    cv->addWidget(split, 1);
    body->addWidget(centre, 1);

    // right: sample name, run controls, the sample, the verdict
    auto *right = new QFrame(root);
    right->setObjectName(QStringLiteral("sidePanel"));
    right->setProperty("side", "right");
    right->setFixedWidth(340);
    auto *rv = new QVBoxLayout(right);
    rv->setContentsMargins(16, 14, 16, 14);
    rv->setSpacing(6);
    name_ = new QLineEdit(right);
    name_->setObjectName(QStringLiteral("sampleName"));
    name_->setPlaceholderText(QStringLiteral("Sample name"));
    rv->addWidget(name_);
    simulate_ = new QPushButton(QStringLiteral("Simulate"), right);
    simulate_->setObjectName(QStringLiteral("measure"));
    simulate_->setMinimumHeight(48);
    rv->addWidget(simulate_);
    simKind_ = new QComboBox(right);
    for (const char *n : kSimNames) simKind_->addItem(QString::fromUtf8(n));
    rv->addWidget(simKind_);
    auto *row = new QHBoxLayout;
    stop_ = new QPushButton(QStringLiteral("Stop"), right);
    stop_->setObjectName(QStringLiteral("stop"));
    clear_ = new QPushButton(QStringLiteral("Clear"), right);
    clear_->setObjectName(QStringLiteral("clear"));
    row->addWidget(stop_);
    row->addWidget(clear_);
    rv->addLayout(row);
    rv->addSpacing(8);
    rv->addWidget(section(QStringLiteral("Sample"), right));
    auto *form = new QFormLayout;
    form->setContentsMargins(0, 0, 0, 0);
    mass_ = spin(right, 0, 10000, 3, 0.1, QStringLiteral(" mg"));
    mass_->setSpecialValueText(QStringLiteral("not known"));
    blank_ = new QComboBox(right);
    blank_->addItems({QStringLiteral("Not stated"), QStringLiteral("Yes"), QStringLiteral("No")});
    form->addRow(QStringLiteral("Mass"), mass_);
    form->addRow(QStringLiteral("Blank subtracted"), blank_);
    rv->addLayout(form);
    rv->addSpacing(6);
    rv->addWidget(section(QStringLiteral("Segments"), right));
    segments_ = table({QStringLiteral("#"), QStringLiteral("Programme"), QStringLiteral("K/min"), QStringLiteral("Atmosphere")}, right);
    segments_->setMaximumHeight(130);
    segments_->setSelectionMode(QAbstractItemView::NoSelection);
    rv->addWidget(segments_);
    rv->addSpacing(6);
    rv->addWidget(section(QStringLiteral("Verdict"), right));
    verdict_ = new QLabel(right);
    verdict_->setProperty("role", "title");
    verdict_->setWordWrap(true);
    rv->addWidget(verdict_);
    findings_ = new QTextBrowser(right);
    findings_->setFrameShape(QFrame::NoFrame);
    findings_->setStyleSheet(QStringLiteral("background: transparent"));
    rv->addWidget(findings_, 1);
    body->addWidget(right);
    setCentralWidget(root);
    status_ = new QLabel(this);
    statusBar()->addWidget(status_, 1);

    // menus
    auto *file = menuBar()->addMenu(QStringLiteral("&File"));
    open_ = file->addAction(QStringLiteral("Open…"), QKeySequence::Open, this, [this] {
        const QString p = QFileDialog::getOpenFileName(this, QStringLiteral("Open a run"), QSettings().value("dir").toString(),
                                                       QStringLiteral("Thermal analysis runs (*.txt *.csv *.tsv *.dat *.asc *.json *.tri *.xls *.001 *.002 *.003 *.004 *.005 *.006 *.007 *.008 *.009 *.0?\?);;All files (*)"));
        if (!p.isEmpty()) openFile(p);
    });
    save_ = file->addAction(QStringLiteral("Save run…"), QKeySequence::Save, this, &MainWindow::saveRun);
    report_ = file->addAction(QStringLiteral("Save report…"), this, &MainWindow::saveReport);
    file->addSeparator();
    file->addAction(QStringLiteral("Quit"), QKeySequence::Quit, this, &QWidget::close);
    auto *view = menuBar()->addMenu(QStringLiteral("&View"));
    QAction *showLeft = view->addAction(QStringLiteral("Analysis panel"));
    showLeft->setCheckable(true);
    showLeft->setChecked(true);
    connect(showLeft, &QAction::toggled, left_, &QWidget::setVisible);
    Theme::addAppearanceMenu(menuBar(), this);
    auto *help = menuBar()->addMenu(QStringLiteral("&Help"));
    help->addAction(QStringLiteral("Instructions"), this, [this] { this->help(false); });
    help->addAction(QStringLiteral("Methods and references"), this, [this] { this->help(true); });
    help->addSeparator();
    help->addAction(QStringLiteral("About LibreThermal"), this, &MainWindow::about);

    // the settings: any change analyses again
    toWidgets();
    auto again = [this] {
        if (filling_) return;
        fromWidgets();
        analyse();
    };
    for (auto *s : {refTemp_, dtgWindow_, minStep_, mass_}) connect(s, &QDoubleSpinBox::valueChanged, this, again);
    for (auto *c : {refKind_, exo_, baseline_, blank_}) connect(c, &QComboBox::currentIndexChanged, this, again);
    connect(name_, &QLineEdit::editingFinished, this, [this] { run_.name = name_->text(); });
    connect(modes_, &QListWidget::currentRowChanged, this, [this](int r) {
        modeSettings_->setCurrentIndex(std::max(0, r));
        plot_->resetView();   // TGA and DSC have different axes
        refresh();
    });
    connect(addTg_, &QPushButton::clicked, this, [this] {
        const int seg = tgSeg_->currentData().toInt();
        const double from = std::min(tgFrom_->value(), tgTo_->value()), to = std::max(tgFrom_->value(), tgTo_->value());
        if (tgSeg_->currentIndex() < 0 || seg < 0 || seg >= run_.segments.size()) {
            QMessageBox::information(this, QStringLiteral("Glass transition"), QStringLiteral("The run has no heating or cooling segment."));
            return;
        }
        const Segment &g = run_.segments[seg];
        const double lo = std::min(g.tStart, g.tEnd), hi = std::max(g.tStart, g.tEnd);
        if (from >= hi || to <= lo) {
            QMessageBox::information(this, QStringLiteral("Glass transition"),
                                     QStringLiteral("%1 to %2 °C is outside segment %3 (%4 to %5 °C).")
                                         .arg(from, 0, 'f', 0).arg(to, 0, 'f', 0).arg(seg + 1).arg(g.tStart, 0, 'f', 0).arg(g.tEnd, 0, 'f', 0));
            return;
        }
        settings_.glassWindows << Window{seg, from, to};
        toWidgets();
        analyse();
    });
    connect(removeTg_, &QPushButton::clicked, this, [this] {
        const int r = tgList_->currentRow();
        if (r < 0 || r >= settings_.glassWindows.size()) return;
        settings_.glassWindows.removeAt(r);
        toWidgets();
        analyse();
    });
    connect(tgList_, &QListWidget::currentRowChanged, this, [this] { updateEnabled(); });
    connect(simulate_, &QPushButton::clicked, this, &MainWindow::startSimulation);
    connect(stop_, &QPushButton::clicked, this, &MainWindow::stopSimulation);
    connect(clear_, &QPushButton::clicked, this, &MainWindow::clearAll);
    simTimer_.setInterval(40);
    connect(&simTimer_, &QTimer::timeout, this, &MainWindow::simulationTick);
    clearAll();
}

void MainWindow::toWidgets() {
    filling_ = true;
    refKind_->setCurrentIndex(settings_.tga.refAtTemperature ? 1 : 0);
    refTemp_->setValue(settings_.tga.refTemp);
    dtgWindow_->setValue(settings_.tga.dtgWindowK);
    minStep_->setValue(settings_.tga.minStepPct);
    exo_->setCurrentIndex(settings_.dsc.exoUp ? 0 : 1);
    baseline_->setCurrentIndex(settings_.dsc.baseline == BaselineKind::Sigmoidal ? 1 : 0);
    tgList_->clear();
    for (const Window &w : settings_.glassWindows)
        tgList_->addItem(QStringLiteral("%1 to %2 °C, %3").arg(w.from, 0, 'f', 0).arg(w.to, 0, 'f', 0)
                             .arg(w.segment >= 0 && w.segment < run_.segments.size() ? segmentTypeName(run_.segments[w.segment].type) : QStringLiteral("–")));
    tgList_->setVisible(tgList_->count() > 0);
    tgEmpty_->setVisible(tgList_->count() == 0);
    refTemp_->setVisible(settings_.tga.refAtTemperature);
    mass_->setValue(run_.sampleMass > 0 ? run_.sampleMass : 0);
    blank_->setCurrentIndex(run_.blankCorrected == Stated::Yes ? 1 : run_.blankCorrected == Stated::No ? 2 : 0);
    name_->setText(run_.name);
    filling_ = false;
    fillSegments();
}

void MainWindow::fromWidgets() {
    settings_.tga.refAtTemperature = refKind_->currentIndex() == 1;
    refTemp_->setVisible(settings_.tga.refAtTemperature);
    settings_.tga.refTemp = refTemp_->value();
    settings_.tga.dtgWindowK = dtgWindow_->value();
    settings_.tga.minStepPct = minStep_->value();
    settings_.dsc.exoUp = exo_->currentIndex() == 0;
    settings_.dsc.baseline = baseline_->currentIndex() == 1 ? BaselineKind::Sigmoidal : BaselineKind::Linear;
    run_.sampleMass = mass_->value() > 0 ? mass_->value() : NAN;
    run_.blankCorrected = blank_->currentIndex() == 1 ? Stated::Yes : blank_->currentIndex() == 2 ? Stated::No : Stated::Unknown;
    run_.name = name_->text();
}

void MainWindow::fillSegments() {
    // the scan segments a glass-transition window can go in; the main heating segment first chosen
    const int keep = tgSeg_->currentData().isValid() ? tgSeg_->currentData().toInt() : -1;
    tgSeg_->clear();
    for (int k = 0; k < run_.segments.size(); ++k)
        if (run_.segments[k].type != SegmentType::Isothermal)
            tgSeg_->addItem(QStringLiteral("segment %1, %2").arg(k + 1).arg(segmentTypeName(run_.segments[k].type)), k);
    int pick = tgSeg_->findData(keep);
    if (pick < 0) pick = tgSeg_->findData(mainHeating(run_));
    tgSeg_->setCurrentIndex(pick >= 0 ? pick : 0);
    segments_->setRowCount(run_.segments.size());
    for (int k = 0; k < run_.segments.size(); ++k) {
        const Segment &g = run_.segments[k];
        const QString prog = g.type == SegmentType::Isothermal ? QStringLiteral("hold %1 °C").arg(g.tStart, 0, 'f', 0)
                                                               : QStringLiteral("%1 → %2 °C").arg(g.tStart, 0, 'f', 0).arg(g.tEnd, 0, 'f', 0);
        setRow(segments_, k, {QString::number(k + 1), prog, g.type == SegmentType::Isothermal ? QStringLiteral("–") : f(g.rate, 1)});
        auto *c = new QComboBox(segments_);
        c->addItems({QStringLiteral("Not stated"), QStringLiteral("Inert"), QStringLiteral("Air")});
        c->setCurrentIndex(g.atmosphere == Atmosphere::Inert ? 1 : g.atmosphere == Atmosphere::Air ? 2 : 0);
        c->setEnabled(!simulating_);
        connect(c, &QComboBox::currentIndexChanged, this, [this, k](int i) {
            if (k >= run_.segments.size()) return;
            run_.segments[k].atmosphere = i == 1 ? Atmosphere::Inert : i == 2 ? Atmosphere::Air : Atmosphere::Unknown;
            analyse();
        });
        segments_->setCellWidget(k, 3, c);
    }
}

void MainWindow::setRun(const Run &run, const Settings &s, bool followFile) {
    // the old analysis belongs to the old run: drop it before anything (a mode change) refreshes the plot
    analysis_ = Analysis{};
    analysed_ = false;
    run_ = run;
    settings_ = s;
    followFile_ = followFile;
    tgSeg_->clear();       // a new run: the main heating segment first
    plot_->resetView();    // a new run: the whole curve
    toWidgets();
    if (run_.hasMass()) modes_->setCurrentRow(0);
    else modes_->setCurrentRow(1);
    analyse();
}

void MainWindow::analyse() {
    if (run_.size() == 0) {
        analysed_ = false;
        refresh();
        return;
    }
    analysis_ = thermal::analyse(run_, &settings_, followFile_ && !simulating_);
    if (!simulating_) followFile_ = false;   // from now on the user's Exo up / Exo down choice stays
    analysed_ = true;
    filling_ = true;
    exo_->setCurrentIndex(settings_.dsc.exoUp ? 0 : 1);   // the file's convention, the first time
    filling_ = false;
    refresh();
}

void MainWindow::refresh() {
    const bool dsc = modes_->currentRow() == 1;
    results_->setRowCount(0);
    smoothing_->clear();
    findings_->clear();
    verdict_->clear();
    if (run_.size() == 0) {
        plot_->clear();
        updateEnabled();
        return;
    }
    if (dsc) plotDsc();
    else plotTga();
    updateEnabled();
    if (simulating_) {
        verdict_->setText(QStringLiteral("Simulating"));
        return;
    }
    if (!analysed_) return;
    const bool blocked = blocks(analysis_.findings);
    int warnings = 0;
    for (const Finding &x : analysis_.findings) warnings += x.level == Finding::Warning;
    verdict_->setText(blocked ? QStringLiteral("Not reportable") : warnings ? QStringLiteral("Usable, %1 warning%2").arg(warnings).arg(warnings > 1 ? "s" : "")
                                                                          : QStringLiteral("No problems found"));
    verdict_->setStyleSheet(QStringLiteral("color: %1").arg(blocked ? "#e5534b" : warnings ? "#d4a72c" : Theme::current().green.name()));
    QString h;
    for (const Finding &x : analysis_.findings)
        h += QStringLiteral("<p style='margin:0 0 6px 0'><b style='color:%1'>%2:</b> %3<br><span style='color:#4493f8'>What to do:</span> %4</p>")
                 .arg(levelColour(x.level), levelName(x.level), x.text.toHtmlEscaped(), x.advice.toHtmlEscaped());
    if (analysis_.findings.isEmpty()) h = QStringLiteral("<p>No findings.</p>");
    findings_->setHtml(h);

    // the results table of the mode
    const QStringList tgaHead{QStringLiteral("Step"), QStringLiteral("Onset (°C)"), QStringLiteral("DTG peak (°C)"), QStringLiteral("Endset (°C)"),
                              QStringLiteral("Mass loss (%)"), QStringLiteral("Residue (%)"), QStringLiteral("Atmosphere")};
    const QStringList dscHead{QStringLiteral("Event"), QStringLiteral("Segment"), QStringLiteral("Onset (°C)"), QStringLiteral("Peak / midpoint (°C)"),
                              QStringLiteral("Endset (°C)"), QStringLiteral("ΔH (J/g) / ΔCp (J/(g·K))"), QStringLiteral("Type")};
    results_->setHorizontalHeaderLabels(dsc ? dscHead : tgaHead);
    if (blocked) return;
    if (!dsc && analysis_.tga.ok) {
        const TgaResult &r = analysis_.tga;
        results_->setRowCount(r.steps.size() + 1 + r.holds.size());
        for (int k = 0; k < r.steps.size(); ++k) {
            const Step &s = r.steps[k];
            setRow(results_, k, {QString::number(k + 1) + (s.overlapsPrevious ? QStringLiteral(" (overlaps)") : QString()), f(s.onset, 1), f(s.peakT, 1),
                                 f(s.endset, 1), f(s.lossPct, 2), f(s.residuePct, 2), atmosphereName(s.atmosphere)});
        }
        setRow(results_, r.steps.size(), {QStringLiteral("Residue at %1 °C").arg(run_.temp[run_.segments[r.segment].end - 1], 0, 'f', 0), QString(), QString(),
                                          QString(), QString(), f(r.residuePct, 2), QString()});
        const QString none = QStringLiteral("–");
        for (int k = 0; k < r.holds.size(); ++k) {
            const HoldLoss &h = r.holds[k];
            setRow(results_, r.steps.size() + 1 + k, {QStringLiteral("Hold at %1 °C").arg(h.temp, 0, 'f', 0), none, none, none, f(h.lossPct, 2),
                                                      f(h.residuePct, 2), atmosphereName(h.atmosphere)});
        }
        smoothing_->setText(r.smoothing());
    } else if (dsc) {
        int row = 0;
        results_->setRowCount(analysis_.peaks.size() + analysis_.glass.size());
        for (int k = 0; k < analysis_.peaks.size(); ++k) {
            const DscPeak &p = analysis_.peaks[k];
            if (!p.ok) continue;
            setRow(results_, row++, {QStringLiteral("Peak %1").arg(k + 1), segmentTypeName(run_.segments[p.window.segment].type), f(p.onset, 1), f(p.peakT, 1),
                                     f(p.endset, 1), f(p.enthalpy, 1), p.endothermic ? QStringLiteral("endothermic") : QStringLiteral("exothermic")});
        }
        for (const GlassTransition &g : analysis_.glass) {
            if (!g.ok) continue;
            setRow(results_, row++, {QStringLiteral("Glass transition"), segmentTypeName(run_.segments[g.window.segment].type), f(g.onset, 1), f(g.midpoint, 1),
                                     f(g.endset, 1), f(g.deltaCp, 3), QStringLiteral("step")});
        }
        results_->setRowCount(row);
    }
}

void MainWindow::plotTga() {
    const Theme &t = Theme::current();
    plot_->setLabels(QStringLiteral("Temperature (°C)"), QStringLiteral("Mass (%)"));
    if (!run_.hasMass()) {
        plot_->clear();
        plot_->setPlaceholder(QStringLiteral("This run has no mass column: see DSC peaks."));
        return;
    }
    QVector<Plot::Series> ss;
    Plot::Series m;
    m.line = true, m.markers = false, m.color = t.accent, m.label = QStringLiteral("Mass");
    const bool done = analysed_ && analysis_.tga.ok && !simulating_ && analysis_.tga.massPct.size() == run_.size();
    const double ref = run_.mass.first();
    for (int i = 0; i < run_.size(); ++i) m.pts << QPointF(run_.temp[i], done ? analysis_.tga.massPct[i] : run_.mass[i] / ref * 100);
    ss << m;
    if (done) {
        const TgaResult &r = analysis_.tga;
        const Segment &g = run_.segments[r.segment];
        Plot::Series d;
        d.line = true, d.markers = false, d.color = t.second, d.rightAxis = true, d.label = QStringLiteral("DTG");
        for (int i = g.begin + r.window; i < g.end - r.window; ++i)   // the segment's ends: the ramp starting and stopping
            if (std::isfinite(r.dtg[i])) d.pts << QPointF(run_.temp[i], r.dtg[i]);
        ss << d;
        if (!blocks(analysis_.findings)) {
            Plot::Series pk, on;
            pk.markers = true, pk.color = t.second, pk.rightAxis = true, pk.size = 5, pk.label = QStringLiteral("Steps");
            on.markers = true, on.ring = true, on.color = t.text, on.size = 5, on.label = QStringLiteral("Onset / endset");
            for (int k = 0; k < r.steps.size(); ++k) {
                const Step &s = r.steps[k];
                pk.pts << QPointF(s.peakT, s.dtgPeak);
                pk.text << QStringLiteral("%1: −%2 %").arg(k + 1).arg(s.lossPct, 0, 'f', 2);
                for (double x : {s.onset, s.endset})
                    if (std::isfinite(x)) {
                        const double y = valueAt(run_.temp, r.massPct, x, g.begin, g.end);
                        if (std::isfinite(y)) on.pts << QPointF(x, y);
                    }
            }
            ss << pk << on;
        }
        plot_->setRightLabel(QStringLiteral("DTG (%/°C)"));
    } else {
        plot_->setRightLabel(QString());
    }
    plot_->setSeries(ss);
}

void MainWindow::plotDsc() {
    const Theme &t = Theme::current();
    if (!run_.hasHeatFlow()) {
        plot_->clear();
        plot_->setPlaceholder(QStringLiteral("This run has no heat flow column: see TGA steps."));
        return;
    }
    bool perGram = false;
    const QVector<double> y = heatFlowPerGram(run_, &perGram);
    const bool exoUp = settings_.dsc.exoUp;
    plot_->setLabels(QStringLiteral("Temperature (°C)"),
                     QStringLiteral("Heat flow (%1), exo %2").arg(perGram ? QStringLiteral("W/g") : run_.heatFlowArbitrary ? QStringLiteral("a.u.") : QStringLiteral("mW"),
                                                                  exoUp ? QStringLiteral("up") : QStringLiteral("down")));
    plot_->setRightLabel(QString());
    QVector<Plot::Series> ss;
    for (int k = 0; k < run_.segments.size(); ++k) {
        const Segment &g = run_.segments[k];
        if (g.type == SegmentType::Isothermal) continue;
        Plot::Series s;
        s.line = true, s.markers = false;
        s.color = g.type == SegmentType::Heating ? t.accent : t.second;
        s.label = QStringLiteral("%1 %2").arg(segmentTypeName(g.type)).arg(k + 1);
        for (int i = g.begin; i < g.end; ++i) s.pts << QPointF(run_.temp[i], y[i]);
        ss << s;
    }
    if (analysed_ && !simulating_ && !blocks(analysis_.findings)) {
        Plot::Series pk;
        pk.markers = true, pk.color = t.text, pk.size = 5, pk.label = QStringLiteral("Peaks");
        for (int k = 0; k < analysis_.peaks.size(); ++k) {
            const DscPeak &p = analysis_.peaks[k];
            if (!p.ok) continue;
            Plot::Series b;
            b.line = true, b.markers = false, b.color = t.muted;
            if (k == 0) b.label = QStringLiteral("Baseline");
            for (int i = p.i0; i <= p.i1; ++i) b.pts << QPointF(run_.temp[i], p.baseline[i - p.i0]);
            ss << b;
            pk.pts << QPointF(p.peakT, y[p.ip]);
            pk.text << QStringLiteral("%1: %2 J/g").arg(k + 1).arg(f(p.enthalpy, 1));
        }
        Plot::Series tg;
        tg.markers = true, tg.ring = true, tg.color = t.green, tg.size = 6, tg.label = QStringLiteral("Glass transition");
        for (const GlassTransition &g : analysis_.glass)
            if (g.ok) {
                const Segment &s = run_.segments[g.window.segment];
                const double v = valueAt(run_.temp, y, g.midpoint, s.begin, s.end);
                tg.pts << QPointF(g.midpoint, v);
                tg.text << QStringLiteral("Tg %1 °C").arg(g.midpoint, 0, 'f', 1);
            }
        ss << pk;
        if (!tg.pts.isEmpty()) ss << tg;
    }
    plot_->setSeries(ss);
}

void MainWindow::updateEnabled() {
    const bool has = run_.size() > 0;
    simulate_->setEnabled(!simulating_);
    simKind_->setEnabled(!simulating_);
    stop_->setEnabled(simulating_);
    clear_->setEnabled(!simulating_ && has);
    open_->setEnabled(!simulating_);
    save_->setEnabled(!simulating_ && analysed_);
    report_->setEnabled(!simulating_ && analysed_);
    left_->setEnabled(!simulating_);
    mass_->setEnabled(!simulating_ && has);
    blank_->setEnabled(!simulating_ && has);
    name_->setReadOnly(simulating_);
    removeTg_->setEnabled(tgList_->currentRow() >= 0);
    addTg_->setEnabled(has && run_.hasHeatFlow() && tgSeg_->count() > 0);
    tgSeg_->setEnabled(has && run_.hasHeatFlow() && tgSeg_->count() > 0);
    // a mode without data is disabled
    if (auto *it = modes_->item(0)) it->setFlags(!has || run_.hasMass() ? it->flags() | Qt::ItemIsEnabled : it->flags() & ~Qt::ItemIsEnabled);
    if (auto *it = modes_->item(1)) it->setFlags(!has || run_.hasHeatFlow() ? it->flags() | Qt::ItemIsEnabled : it->flags() & ~Qt::ItemIsEnabled);
    if (simulating_)
        status_->setText(QStringLiteral("Simulating %1: %2 °C, %3 % of the run").arg(run_.name).arg(run_.temp.isEmpty() ? 0 : run_.temp.last(), 0, 'f', 0)
                             .arg(full_.size() ? 100 * played_ / full_.size() : 0));
    else if (!has)
        status_->setText(QStringLiteral("No run open"));
    else
        status_->setText(QStringLiteral("%1 · %2 · %3 points, %4 segment%5%6")
                             .arg(run_.name, run_.kindName()).arg(run_.size()).arg(run_.segments.size()).arg(run_.segments.size() == 1 ? "" : "s")
                             .arg(run_.format == QLatin1String("simulated") ? QStringLiteral(" · simulated, illustrative values") : QString()));
}

void MainWindow::startSimulation() {
    const int k = simKind_->currentIndex();
    full_ = k == 2 ? simulateDsc() : simulateTga(k == 1 ? Atmosphere::Inert : Atmosphere::Air);
    run_ = full_;
    run_.time.clear(), run_.temp.clear(), run_.mass.clear(), run_.heatFlow.clear(), run_.segments.clear();
    settings_ = Settings{};
    played_ = 0;
    simulating_ = true;
    analysis_ = Analysis{};
    analysed_ = false;
    followFile_ = true;
    tgSeg_->clear();
    plot_->resetView();
    toWidgets();
    modes_->setCurrentRow(k == 2 ? 1 : 0);
    simTimer_.start();
}

void MainWindow::simulationTick() {
    // the whole run in about 8 s
    const int chunk = std::max(1, full_.size() / 200);
    const int to = std::min(full_.size(), played_ + chunk);
    for (int i = played_; i < to; ++i) {
        run_.time << full_.time[i];
        run_.temp << full_.temp[i];
        if (full_.hasMass()) run_.mass << full_.mass[i];
        if (full_.hasHeatFlow()) run_.heatFlow << full_.heatFlow[i];
    }
    played_ = to;
    detectSegments(&run_);
    for (Segment &g : run_.segments) g.atmosphere = full_.segments.isEmpty() ? Atmosphere::Unknown : full_.segments.first().atmosphere;
    if (played_ >= full_.size()) {
        stopSimulation();
        return;
    }
    refresh();
}

void MainWindow::stopSimulation() {
    simTimer_.stop();
    simulating_ = false;
    fillSegments();
    analyse();
}

void MainWindow::clearAll() {
    run_ = Run{};
    settings_ = Settings{};
    analysis_ = Analysis{};
    analysed_ = false;
    tgSeg_->clear();
    plot_->resetView();
    toWidgets();
    plot_->clear();
    plot_->setPlaceholder(QStringLiteral("Open a TGA or DSC export (File ▸ Open), or Simulate."));
    refresh();
}

void MainWindow::openFile(const QString &path) {
    Run r;
    Settings s;
    QString err;
    const bool ok = isRunFile(path) ? readRunFile(path, &r, &s, &err) : readText(path, &r, &err);
    if (!ok) {
        QMessageBox::warning(this, QStringLiteral("Open"), err);
        return;
    }
    QSettings().setValue("dir", QFileInfo(path).absolutePath());
    setRun(r, s, !isRunFile(path));
}

void MainWindow::showExample(int which) {
    setRun(which == 2 ? simulateDsc() : simulateTga(which == 1 ? Atmosphere::Inert : Atmosphere::Air), Settings{});
    simKind_->setCurrentIndex(which);
}

void MainWindow::saveRun() {
    fromWidgets();
    const QString base = (run_.name.isEmpty() ? QStringLiteral("run") : run_.name).replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("_"));
    const QString p = QFileDialog::getSaveFileName(this, QStringLiteral("Save run"), QSettings().value("dir").toString() + "/" + base + ".thermal.json",
                                                   QStringLiteral("LibreThermal run (*.json)"));
    if (p.isEmpty()) return;
    QString err;
    if (!writeRunFile(p, run_, settings_, analysis_, &err)) QMessageBox::warning(this, QStringLiteral("Save run"), err);
}

void MainWindow::saveReport() {
    fromWidgets();
    const QString p = QFileDialog::getSaveFileName(this, QStringLiteral("Save report"), QSettings().value("dir").toString() + "/" + run_.name + ".txt",
                                                   QStringLiteral("Text (*.txt)"));
    if (p.isEmpty()) return;
    QSaveFile fl(p);
    if (!fl.open(QIODevice::WriteOnly) || fl.write(reportText(run_, settings_, analysis_).toUtf8()) < 0 || !fl.commit())
        QMessageBox::warning(this, QStringLiteral("Save report"), fl.errorString());
}

void MainWindow::help(bool methods) {
    QDialog d(this);
    d.setWindowTitle(methods ? QStringLiteral("Methods and references") : QStringLiteral("Instructions"));
    d.resize(760, 620);
    auto *l = new QVBoxLayout(&d);
    auto *t = new QTextBrowser(&d);
    t->setOpenExternalLinks(true);
    QFile h(methods ? QStringLiteral(":/help/methods.html") : QStringLiteral(":/help/instructions.html"));
    t->setHtml(h.open(QIODevice::ReadOnly) ? QString::fromUtf8(h.readAll()) : QString());
    l->addWidget(t);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Close, &d);
    connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    l->addWidget(bb);
    d.exec();
}

void MainWindow::about() {
    QMessageBox::about(this, QStringLiteral("About LibreThermal"),
                       QStringLiteral("<h3>LibreThermal %1</h3><p>Thermogravimetry (TGA, DTG) and differential scanning calorimetry (DSC): "
                                      "analysis only, no instrument control.</p>"
                                      "<p>Reads text exports, TA Instruments Q series files, TRIOS files (.tri and .xls) of a TGA and its own run files; reports mass-loss steps, DSC peaks, enthalpies and glass "
                                      "transitions, with a plain verdict and what to do.</p>"
                                      "<p>Tested with: synthetic and simulated runs, and two files of a TA Instruments SDT Q600 and one of a TGA5500.</p>"
                                      "<p>C. André Ohlin, Umeå University</p><p>MIT licence · github.com/ohlincha/librethermal</p>")
                           .arg(QStringLiteral(LIBRETHERMAL_VERSION)));
}

void MainWindow::changeEvent(QEvent *e) {
    QMainWindow::changeEvent(e);
    if ((e->type() == QEvent::PaletteChange || e->type() == QEvent::StyleChange) && plot_ && !refreshPending_) {
        refreshPending_ = true;
        QTimer::singleShot(0, this, [this] {
            refreshPending_ = false;
            refresh();
        });
    }
}

void MainWindow::dragEnterEvent(QDragEnterEvent *e) {
    if (e->mimeData()->hasUrls() && !simulating_) e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *e) {
    const QList<QUrl> urls = e->mimeData()->urls();
    if (!urls.isEmpty()) openFile(urls.first().toLocalFile());
}
