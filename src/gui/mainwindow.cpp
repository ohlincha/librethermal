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
QColor levelColour(Level l) {   // readable on the theme's background
    const bool light = Theme::current().name == QLatin1String("light");
    return QColor(l == Level::No ? (light ? "#C0271F" : "#FF6B61") : l == Level::Check ? (light ? "#8F5600" : "#F2A33A") : (light ? "#1F7A50" : "#4CC38A"));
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
// a number and its unit stay on one line
QString keep(QString t) {
    return t.replace(QLatin1String("K/min"), QStringLiteral("K/\u2060min")).replace(QRegularExpression(QStringLiteral("(\\d) (?=%|°C|K/|mg)")), QStringLiteral("\\1\u00a0"));
}
// the marks of a row: the numbers they concern in colour, the words in the last column. whatOf: what each column shows (Mark::What).
void setMarks(QTableWidget *t, int r, const QVector<const Mark *> &marks, const QVector<int> &whatOf) {
    Level worst = Level::Ok;
    for (const Mark *m : marks) {
        worst = std::max(worst, m->level);
        for (int j = 0; j < whatOf.size(); ++j)
            if (auto *it = t->item(r, j); it && (whatOf[j] & m->what) && !it->data(Qt::UserRole).toBool()) {
                it->setForeground(levelColour(m->level));
                it->setData(Qt::UserRole, true);   // the worst mark comes first
            }
    }
    auto *it = new QTableWidgetItem(keep(rowText(marks)));
    QFont small = t->font();   // a note in two lines at most
    small.setPixelSize(13);
    it->setFont(small);
    it->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    it->setForeground(worst == Level::Ok ? QBrush(Theme::current().muted) : QBrush(levelColour(worst)));
    t->setItem(r, whatOf.size(), it);
}
bool has(const Assessment &a, Mark::Row row, int k, int what) {
    for (const Mark *m : a.at(row, k)) if (m->what & what) return true;
    return false;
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
const char *kSimNames[] = {"Calcium oxalate, air (TGA)", "Calcium oxalate, inert (TGA)", "Indium and tin (DSC)"};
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
        refKind_->addItems({QStringLiteral("Initial mass (first point)"), QStringLiteral("Mass at temperature")});
        v->addWidget(refKind_);
        refTemp_ = spin(w, -100, 1500, 0, 10, QStringLiteral(" °C"));
        refTemp_->setValue(120);
        v->addWidget(refTemp_);
        v->addSpacing(8);
        v->addWidget(section(QStringLiteral("DTG smoothing window"), w));
        dtgWindow_ = spin(w, 1, 50, 1, 0.5, QStringLiteral(" K"));
        dtgWindow_->setToolTip(QStringLiteral("Savitzky–Golay derivative, second order, over this temperature span"));
        v->addWidget(dtgWindow_);
        smoothing_ = new QLabel(w);
        smoothing_->setProperty("role", "muted");
        smoothing_->setWordWrap(true);
        v->addWidget(smoothing_);
        v->addSpacing(8);
        v->addWidget(section(QStringLiteral("Smallest mass loss listed"), w));
        minStep_ = spin(w, 0.05, 50, 2, 0.1, QStringLiteral(" %"));
        v->addWidget(minStep_);
        v->addStretch(1);
        modeSettings_->addWidget(w);
    }
    {   // DSC
        auto *w = new QWidget(modeSettings_);
        auto *v = new QVBoxLayout(w);
        v->setContentsMargins(0, 0, 0, 0);
        v->addWidget(section(QStringLiteral("Exothermic direction"), w));
        exo_ = new QComboBox(w);
        exo_->addItems({QStringLiteral("Exo up"), QStringLiteral("Exo down")});
        v->addWidget(exo_);
        v->addSpacing(8);
        v->addWidget(section(QStringLiteral("Baseline under the peaks"), w));
        baseline_ = new QComboBox(w);
        baseline_->addItems({QStringLiteral("Linear"), QStringLiteral("Sigmoidal")});
        v->addWidget(baseline_);
        v->addSpacing(8);
        v->addWidget(section(QStringLiteral("Glass transition"), w));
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
        tgEmpty_ = new QLabel(QStringLiteral("No window added."), w);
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
    results_ = table(tableHeads(false), centre);
    results_->setWordWrap(true);
    results_->setTextElideMode(Qt::ElideNone);
    results_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    results_->setSelectionMode(QAbstractItemView::NoSelection);
    auto *split = split_ = new QSplitter(Qt::Vertical, centre);
    split->addWidget(plot_);
    split->addWidget(results_);
    split->setSizes({520, 200});
    cv->addWidget(split, 1);
    body->addWidget(centre, 1);

    // right: sample name, run controls, the sample, the answers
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
    simulate_->setStyleSheet(QStringLiteral("min-height: 26px; padding: 6px"));
    rv->addWidget(simulate_);
    simKind_ = new QComboBox(right);
    for (const char *n : kSimNames) simKind_->addItem(QString::fromUtf8(n));
    rv->addWidget(simKind_);
    auto *row = new QHBoxLayout;
    stop_ = new QPushButton(QStringLiteral("Stop simulation"), right);
    stop_->setObjectName(QStringLiteral("stop"));
    clear_ = new QPushButton(QStringLiteral("Close run"), right);
    clear_->setObjectName(QStringLiteral("clear"));
    for (auto *b : {stop_, clear_}) b->setStyleSheet(QStringLiteral("min-height: 24px; padding: 5px"));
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
    form->addRow(QStringLiteral("Sample mass"), mass_);
    form->addRow(QStringLiteral("Blank subtracted"), blank_);
    rv->addLayout(form);
    rv->addSpacing(6);
    rv->addWidget(section(QStringLiteral("Segments: temperature, K/min, gas"), right));
    segments_ = table({QStringLiteral("#"), QStringLiteral("Programme"), QStringLiteral("K/min"), QStringLiteral("Atmosphere")}, right);
    segments_->horizontalHeader()->hide();   // "1  30 → 700 °C  10.0  Inert" needs no headings
    segments_->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    segments_->horizontalHeader()->setMinimumSectionSize(10);
    const int widths[] = {20, 108, 54};
    for (int j = 0; j < 3; ++j) segments_->setColumnWidth(j, widths[j]);
    segments_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    segments_->setStyleSheet(QStringLiteral("QTableWidget::item { padding: 0 3px; }"));
    segments_->setSelectionMode(QAbstractItemView::NoSelection);
    rv->addWidget(segments_);
    rv->addSpacing(6);
    for (int k = 0; k < 3; ++k) {
        auto *box = answerBox_[k] = new QFrame(right);
        box->setObjectName(QStringLiteral("answer"));
        auto *bv = new QVBoxLayout(box);
        bv->setContentsMargins(10, 0, 0, 0);
        bv->setSpacing(1);
        answerName_[k] = section(QString(), box);
        for (QLabel **l : {&answerWord_[k], &answerText_[k], &answerTodo_[k]}) *l = new QLabel(box);
        for (QLabel *l : {answerText_[k], answerTodo_[k]}) l->setWordWrap(true), l->setTextInteractionFlags(Qt::TextSelectableByMouse);
        for (QLabel *l : {answerName_[k], answerWord_[k], answerText_[k], answerTodo_[k]}) bv->addWidget(l);
        rv->addWidget(box);
        rv->addSpacing(4);
    }
    checked_ = new QLabel(right);
    checked_->setWordWrap(true);
    connect(checked_, &QLabel::linkActivated, this, &MainWindow::showDetails);
    rv->addWidget(checked_);
    rv->addStretch(1);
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
    QAction *showLeft = showLeft_ = view->addAction(QStringLiteral("Analysis panel"));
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
        QString why;
        if (!addGlass(tgSeg_->currentIndex() < 0 ? -1 : tgSeg_->currentData().toInt(), tgFrom_->value(), tgTo_->value(), &why)) tell(QStringLiteral("Glass transition"), why);
    });
    connect(removeTg_, &QPushButton::clicked, this, [this] { removeGlass(tgList_->currentRow()); });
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
        tgList_->addItem(QStringLiteral("%1 to %2 °C, segment %3").arg(w.from, 0, 'f', 0).arg(w.to, 0, 'f', 0)
                             .arg(w.segment >= 0 && w.segment < run_.segments.size() ? QString::number(w.segment + 1) : QStringLiteral("–")));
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
        setRow(segments_, k, {QString::number(k + 1), prog, g.type == SegmentType::Isothermal ? QString() : f(g.rate, 1)});
        segments_->item(k, 1)->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        segments_->setRowHeight(k, 34);
        auto *c = new QComboBox(segments_);
        c->addItems({QStringLiteral("Not stated"), QStringLiteral("Inert"), QStringLiteral("Air")});
        c->setCurrentIndex(g.atmosphere == Atmosphere::Inert ? 1 : g.atmosphere == Atmosphere::Air ? 2 : 0);
        c->setEnabled(!simulating_);
        c->setProperty("commands", "gas");
        connect(c, &QComboBox::currentIndexChanged, this, [this, k](int i) {
            if (k >= run_.segments.size()) return;
            run_.segments[k].atmosphere = i == 1 ? Atmosphere::Inert : i == 2 ? Atmosphere::Air : Atmosphere::Unknown;
            analyse();
        });
        segments_->setCellWidget(k, 3, c);
    }
    segments_->setFixedHeight(std::clamp<int>(run_.segments.size(), 1, 3) * 34 + 2 * segments_->frameWidth() + 2);   // more: they scroll in their own box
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
    updateAnswers();
    if (run_.size() == 0) {
        plot_->clear();
        updateEnabled();
        return;
    }
    if (dsc) plotDsc();
    else plotTga();
    updateEnabled();
    if (simulating_) {
        return;
    }
    if (!analysed_) return;
    const bool blocked = blocks(analysis_.findings);
    const Assessment &q = analysis_.assessment;

    // the results table of the mode
    const QVector<int> tgaWhat{0, Mark::Temps, Mark::Temps, Mark::Temps, Mark::Loss, Mark::Residue, 0},
        dscWhat{0, 0, Mark::Temps, Mark::Temps, Mark::Temps, Mark::Heat, Mark::Direction};
    setHeads(dsc);
    if (blocked) return;
    if (!dsc && analysis_.tga.ok) {
        const TgaResult &r = analysis_.tga;
        results_->setRowCount(r.steps.size() + 1 + r.holds.size());
        for (int k = 0; k < r.steps.size(); ++k) {
            const Step &s = r.steps[k];
            setRow(results_, k, {QString::number(k + 1), f(s.onset, 1), f(s.peakT, 1),
                                 f(s.endset, 1), f(s.lossPct, 2), f(s.residuePct, 2), atmosphereName(s.atmosphere)});
            setMarks(results_, k, q.at(Mark::Step, k), tgaWhat);
        }
        setRow(results_, r.steps.size(), {QStringLiteral("Residue at\n%1 °C").arg(run_.temp[run_.segments[r.segment].end - 1], 0, 'f', 0), QString(), QString(),
                                          QString(), QString(), f(r.residuePct, 2), QString()});
        setMarks(results_, r.steps.size(), q.at(Mark::RampResidue, 0), tgaWhat);
        const QString none = QStringLiteral("–");
        for (int k = 0; k < r.holds.size(); ++k) {
            const HoldLoss &h = r.holds[k];
            setRow(results_, r.steps.size() + 1 + k, {QStringLiteral("Hold at %1 °C").arg(h.temp, 0, 'f', 0), none, none, none, f(h.lossPct, 2),
                                                      f(h.residuePct, 2), atmosphereName(h.atmosphere)});
            setMarks(results_, r.steps.size() + 1 + k, q.at(Mark::Hold, k), tgaWhat);
        }
        smoothing_->setText(r.smoothing());
    } else if (dsc) {
        int row = 0;
        results_->setRowCount(analysis_.peaks.size() + analysis_.glass.size());
        for (int k = 0; k < analysis_.peaks.size(); ++k) {
            const DscPeak &p = analysis_.peaks[k];
            if (!p.ok) continue;
            setRow(results_, row, {QStringLiteral("Peak %1").arg(k + 1), QStringLiteral("%1, ").arg(p.window.segment + 1) + segmentTypeName(run_.segments[p.window.segment].type), f(p.onset, 1), f(p.peakT, 1),
                                     f(p.endset, 1), f(p.enthalpy, 1), p.endothermic ? QStringLiteral("endothermic") : QStringLiteral("exothermic")});
            setMarks(results_, row++, q.at(Mark::Peak, k), dscWhat);
        }
        for (int k = 0; k < analysis_.glass.size(); ++k) {
            const GlassTransition &g = analysis_.glass[k];
            if (!g.ok) {   // the note says why
                const QString none = QStringLiteral("–");
                setRow(results_, row, {QStringLiteral("Glass\ntransition"), QStringLiteral("%1–%2 °C").arg(f(g.window.from, 0), f(g.window.to, 0)), none, none, none, none, QString()});
                setMarks(results_, row++, q.at(Mark::Glass, k), dscWhat);
                continue;
            }
            setRow(results_, row, {QStringLiteral("Glass\ntransition"), QStringLiteral("%1, ").arg(g.window.segment + 1) + segmentTypeName(run_.segments[g.window.segment].type), f(g.onset, 1), f(g.midpoint, 1),
                                     f(g.endset, 1), QStringLiteral("ΔCp %1 J/(g·K)").arg(f(g.deltaCp, 3)), QStringLiteral("step in Cp")});
            setMarks(results_, row++, q.at(Mark::Glass, k), dscWhat);
        }
        results_->setRowCount(row);
    }
    QTimer::singleShot(0, this, &MainWindow::fitResults);   // when the columns have their widths
}

// the table as high as its rows (up to half of the space), the plot gets the rest
void MainWindow::fitResults() {
    results_->resizeRowsToContents();
    const int last = results_->columnCount() - 1, width = results_->columnWidth(last) - 24;   // the cell's padding is not in Qt's row height
    for (int k = 0; k < results_->rowCount(); ++k)
        if (const auto *it = results_->item(k, last); it && !it->text().isEmpty())
            results_->setRowHeight(k, std::max(results_->rowHeight(k), QFontMetrics(it->font()).boundingRect(QRect(0, 0, width, 1000), Qt::TextWordWrap, it->text()).height() + 6));
    int h = results_->horizontalHeader()->height() + 2 * results_->frameWidth() + 4;
    for (int k = 0; k < results_->rowCount(); ++k) h += results_->rowHeight(k);
    const int all = split_->height() - split_->handleWidth();
    if (all > 100) h = std::clamp(h, 60, std::max(60, all / 2)), split_->setSizes({all - h, h});
}

void MainWindow::updateAnswers() {
    const bool dsc = modes_->currentRow() == 1, on = run_.size() > 0 && analysed_ && !simulating_;
    const Assessment &a = analysis_.assessment;
    const QString link = Theme::current().accent.name();
    QVector<const Answer *> show;
    if (on)
        for (const Answer &x : a.answers) if (x.dsc == dsc) show << &x;
    for (int k = 0; k < 3; ++k) {
        answerBox_[k]->setVisible(k < show.size());
        if (k >= show.size()) continue;
        const Answer &x = *show[k];
        const QString col = levelColour(x.level).name();
        answerBox_[k]->setStyleSheet(QStringLiteral("QFrame#answer { border: 0; border-left: 4px solid %1; }").arg(col));
        answerName_[k]->setText(x.name.toUpper());
        answerWord_[k]->setText(answerWords(x.level));
        answerWord_[k]->setStyleSheet(QStringLiteral("color: %1; font-size: 19px; font-weight: 700").arg(col));
        answerText_[k]->setText(keep(x.text));
        answerText_[k]->setStyleSheet(QStringLiteral("font-size: 14px"));
        answerTodo_[k]->setText(keep(x.todo));
        answerTodo_[k]->setStyleSheet(QStringLiteral("color: %1; font-size: 14px").arg(link));
        answerTodo_[k]->setVisible(!x.todo.isEmpty());
    }
    checked_->setVisible(!show.isEmpty());
    checked_->setText(QStringLiteral("<span style='color:%1'>").arg(Theme::current().muted.name()) + (dsc ? a.checkedDsc : a.checkedTga).toHtmlEscaped() +
                      QStringLiteral("</span> <a href='details' style='color:%1'>Details</a>").arg(link));
    checked_->setStyleSheet(QStringLiteral("font-size: 13px"));
    if (details_ && details_->isVisible()) {
        if (on) showDetails();
        else details_->hide();
    }
}

void MainWindow::showDetails() {
    if (!details_) {
        details_ = new QDialog(this);
        details_->setObjectName(QStringLiteral("details"));
        details_->resize(860, 720);
        auto *l = new QVBoxLayout(details_);
        detailsText_ = new QTextBrowser(details_);
        detailsText_->setFrameShape(QFrame::NoFrame);
        l->addWidget(detailsText_);
        auto *bb = new QDialogButtonBox(QDialogButtonBox::Close, details_);
        detailsText_->setProperty("commands", "details"), bb->button(QDialogButtonBox::Close)->setProperty("commands", "close");
        connect(bb, &QDialogButtonBox::rejected, details_, &QDialog::hide);
        l->addWidget(bb);
    }
    const Assessment &a = analysis_.assessment;
    const QString grey = Theme::current().muted.name(), rule = Theme::current().border.name(), blue = Theme::current().accent.name();
    auto coloured = [](const QString &t, const QString &c) { return QStringLiteral("<span style='color:") + c + QStringLiteral("'>") + t.toHtmlEscaped() + QStringLiteral("</span>"); };
    auto cell = [&](const QString &inside, bool right) {   // joined, never arg() over arg(): a text from a file may hold "%1"
        return QStringLiteral("<td valign='top' align='") + (right ? QStringLiteral("right") : QStringLiteral("left")) + QStringLiteral("' style='padding:5px 14px 5px 0; border-bottom:1px solid ") + rule +
               QStringLiteral("'>") + inside + QStringLiteral("</td>");
    };
    const QString open = QStringLiteral("<table width='100%' cellspacing='0' cellpadding='0' style='border-collapse:collapse'>");
    bool both = false;
    for (const Answer &x : a.answers) both |= x.dsc != a.answers.first().dsc;
    QString h = QStringLiteral("<h2>") + (run_.name.isEmpty() ? QStringLiteral("Details") : run_.name.toHtmlEscaped()) + QStringLiteral("</h2>") + open;
    for (const Answer &x : a.answers)
        h += QStringLiteral("<tr>") + cell((both ? (x.dsc ? QStringLiteral("DSC, ") : QStringLiteral("TGA, ")) + x.name.toLower() : x.name), false) +
             cell(QStringLiteral("<b>") + coloured(answerWords(x.level), levelColour(x.level).name()).replace(QLatin1String("Can be"), QLatin1String("Can&nbsp;be")) + QStringLiteral("</b>"), false) +
             cell(x.text.toHtmlEscaped() + (x.todo.isEmpty() ? QString() : QStringLiteral("<br>") + coloured(x.todo, blue)), false) + QStringLiteral("</tr>");
    h += QStringLiteral("</table>");
    int k = 0;
    for (const Part &p : a.details) {
        h += QStringLiteral("<h3 style='margin-top:20px; margin-bottom:2px'>%1&nbsp; ").arg(++k) + p.title.toHtmlEscaped() + QStringLiteral("</h3>");
        if (!p.intro.isEmpty()) h += QStringLiteral("<p style='margin:0 0 6px 0'>") + coloured(p.intro, grey) + QStringLiteral("</p>");
        h += open + QStringLiteral("<tr>");
        for (const Cell &c : p.heads) h += cell(coloured(c.text, grey), c.right);
        h += QStringLiteral("</tr>");
        for (const auto &r : p.rows) {
            h += QStringLiteral("<tr>");
            for (const Cell &c : r) h += cell(c.level == Level::Ok ? c.text.toHtmlEscaped() : coloured(c.text, levelColour(c.level).name()), c.right);
            h += QStringLiteral("</tr>");
        }
        h += QStringLiteral("</table>");
    }
    details_->setWindowTitle(QStringLiteral("Details"));
    detailsText_->setHtml(h);
    details_->show();
    details_->raise();
}

void MainWindow::plotTga() {
    const Theme &t = Theme::current();
    plot_->setLabels(QStringLiteral("Temperature (°C)"), QStringLiteral("Mass (% of %1)").arg(simulating_ ? QStringLiteral("initial mass") : massBasis()));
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
            pk.markers = true, pk.color = t.second, pk.rightAxis = true, pk.size = 5, pk.label = QStringLiteral("DTG peak");
            on.markers = true, on.ring = true, on.color = t.text, on.size = 5, on.label = QStringLiteral("Extrapolated onset, endset");
            for (int k = 0; k < r.steps.size(); ++k) {
                const Step &s = r.steps[k];
                pk.pts << QPointF(s.peakT, s.dtgPeak);
                pk.text << QStringLiteral("%1: −%2 %").arg(k + 1).arg(s.lossPct, 0, 'f', 2) + (has(analysis_.assessment, Mark::Step, k, Mark::Loss) ? QStringLiteral(", check") : QString());
                for (double x : {s.onset, s.endset})
                    if (std::isfinite(x)) {
                        const double y = valueAt(run_.temp, r.massPct, x, g.begin, g.end);
                        if (std::isfinite(y)) on.pts << QPointF(x, y);
                    }
            }
            ss << pk << on;
        }
        plot_->setRightLabel(QStringLiteral("DTG, dm/dT (%/°C)"));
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
                     QStringLiteral("Heat flow (%1), exo %2").arg(perGram ? QStringLiteral("W per g of sample") : run_.heatFlowArbitrary ? QStringLiteral("a.u.") : QStringLiteral("mW"),
                                                                  exoUp ? QStringLiteral("up") : QStringLiteral("down")));
    plot_->setRightLabel(QString());
    QVector<Plot::Series> ss;
    for (int k = 0; k < run_.segments.size(); ++k) {
        const Segment &g = run_.segments[k];
        if (g.type == SegmentType::Isothermal) continue;
        Plot::Series s;
        s.line = true, s.markers = false;
        s.color = g.type == SegmentType::Heating ? t.accent : t.second;
        s.label = QStringLiteral("%1, %2").arg(k + 1).arg(segmentTypeName(g.type));
        for (int i = g.begin; i < g.end; ++i) s.pts << QPointF(run_.temp[i], y[i]);
        ss << s;
    }
    if (analysed_ && !simulating_ && !blocks(analysis_.findings)) {
        Plot::Series pk;
        pk.markers = true, pk.color = t.text, pk.size = 5, pk.label = QStringLiteral("Peak");
        for (int k = 0; k < analysis_.peaks.size(); ++k) {
            const DscPeak &p = analysis_.peaks[k];
            if (!p.ok) continue;
            Plot::Series b;
            b.line = true, b.markers = false, b.color = t.muted;
            if (k == 0) b.label = QStringLiteral("Baseline");
            for (int i = p.i0; i <= p.i1; ++i) b.pts << QPointF(run_.temp[i], p.baseline[i - p.i0]);
            ss << b;
            pk.pts << QPointF(p.peakT, y[p.ip]);
            pk.text << QStringLiteral("%1: %2 J/g").arg(k + 1).arg(f(p.enthalpy, 1)) + (has(analysis_.assessment, Mark::Peak, k, Mark::Heat | Mark::Direction) ? QStringLiteral(", check") : QString());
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
        status_->setText(QStringLiteral("Simulating %1: %2 °C, %3 % of the run played").arg(run_.name).arg(run_.temp.isEmpty() ? 0 : run_.temp.last(), 0, 'f', 0)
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
    emit simulated();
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

bool MainWindow::openRun(const QString &path, QString *why) {
    Run r;
    Settings s;
    if (!(isRunFile(path) ? readRunFile(path, &r, &s, why) : readText(path, &r, why))) return false;
    QSettings().setValue("dir", QFileInfo(path).absolutePath());
    setRun(r, s, !isRunFile(path));
    return true;
}

bool MainWindow::saveRunTo(const QString &path, QString *why) {
    fromWidgets();
    return writeRunFile(path, run_, settings_, analysis_, why);
}

bool MainWindow::saveReportTo(const QString &path, QString *why) {
    fromWidgets();
    QSaveFile fl(path);
    if (fl.open(QIODevice::WriteOnly) && fl.write(reportText(run_, settings_, analysis_).toUtf8()) >= 0 && fl.commit()) return true;
    *why = fl.errorString();
    return false;
}

bool MainWindow::addGlass(int seg, double a, double b, QString *why) {
    const double from = std::min(a, b), to = std::max(a, b);
    if (seg < 0 || seg >= run_.segments.size() || run_.segments[seg].type == SegmentType::Isothermal) {
        *why = QStringLiteral("No heating or cooling segment chosen.");
        return false;
    }
    const Segment &g = run_.segments[seg];
    if (from >= std::max(g.tStart, g.tEnd) || to <= std::min(g.tStart, g.tEnd)) {
        *why = QStringLiteral("%1 to %2 °C is outside segment %3 (%4 to %5 °C).")
                   .arg(from, 0, 'f', 0).arg(to, 0, 'f', 0).arg(seg + 1).arg(g.tStart, 0, 'f', 0).arg(g.tEnd, 0, 'f', 0);
        return false;
    }
    settings_.glassWindows << Window{seg, from, to};
    toWidgets();
    analyse();
    return true;
}

void MainWindow::removeGlass(int r) {
    if (r < 0 || r >= settings_.glassWindows.size()) return;
    settings_.glassWindows.removeAt(r);
    toWidgets();
    analyse();
}

void MainWindow::tell(const QString &title, const QString &text) { QMessageBox::warning(this, title, text); }

QString MainWindow::massBasis() const {
    return settings_.tga.refAtTemperature ? QStringLiteral("mass at %1 °C").arg(settings_.tga.refTemp, 0, 'f', 0) : QStringLiteral("initial mass");
}

QStringList MainWindow::tableHeads(bool dsc) const {
    const QString of = QStringLiteral("\n(% of\n%1)").arg(massBasis()), onset = QStringLiteral("Extrapolated\nonset\n(°C)"), endset = QStringLiteral("Extrapolated\nendset\n(°C)"), note = QStringLiteral("Before\nyou use it");
    if (dsc)
        return {QStringLiteral("Event"), QStringLiteral("Segment"), onset, QStringLiteral("Peak or\nmidpoint\n(°C)"), endset, QStringLiteral("ΔH\n(J per g\nof sample)"), QStringLiteral("Heat\neffect"), note};
    return {QStringLiteral("Step"), onset, QStringLiteral("DTG\npeak\n(°C)"), endset, QStringLiteral("Mass loss") + of, QStringLiteral("Residue") + of, QStringLiteral("Gas"), note};
}

QStringList MainWindow::tableMeaning(bool dsc) const {
    if (dsc)
        return {QStringLiteral("Peak or glass transition"), QStringLiteral("Number and kind of the segment, as listed at the right"), QStringLiteral("Tangent at the leading flank, crossed with the baseline"),
                QStringLiteral("Peak: largest distance from the baseline. Glass transition: midpoint"), QStringLiteral("Tangent at the trailing flank, crossed with the baseline"),
                QStringLiteral("Peak area above the baseline, per gram of the sample mass. Glass transition: ΔCp"), QStringLiteral("Endothermic: heat taken up. Exothermic: heat released"),
                QStringLiteral("What makes a number of this row uncertain")};
    return {QStringLiteral("Mass-loss step, from low to high temperature"), QStringLiteral("Tangent at the steepest point, crossed with the mass before the step"), QStringLiteral("Temperature of the fastest mass loss"),
            QStringLiteral("Tangent at the steepest point, crossed with the mass after the step"), QStringLiteral("Mass lost in this step, in % of the %1").arg(massBasis()),
            QStringLiteral("Mass left after this step, in % of the %1").arg(massBasis()), QStringLiteral("Atmosphere of the segment, as set at the right"), QStringLiteral("What makes a number of this row uncertain")};
}

void MainWindow::setHeads(bool dsc) {
    results_->setHorizontalHeaderLabels(tableHeads(dsc));
    const QStringList m = tableMeaning(dsc);
    for (int j = 0; j < m.size(); ++j) results_->horizontalHeaderItem(j)->setToolTip(m[j]);
    results_->horizontalHeaderItem(7)->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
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
    QString why;
    if (!saveRunTo(p, &why)) tell(QStringLiteral("Save run"), why);
}

void MainWindow::saveReport() {
    fromWidgets();
    const QString p = QFileDialog::getSaveFileName(this, QStringLiteral("Save report"), QSettings().value("dir").toString() + "/" + run_.name + ".txt",
                                                   QStringLiteral("Text (*.txt)"));
    if (p.isEmpty()) return;
    QString why;
    if (!saveReportTo(p, &why)) tell(QStringLiteral("Save report"), why);
}

void MainWindow::help(bool methods) {
    auto &d = *new QDialog(this);
    d.setAttribute(Qt::WA_DeleteOnClose);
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
    t->setObjectName(QStringLiteral("helpText"));
    t->setProperty("commands", "help"), bb->button(QDialogButtonBox::Close)->setProperty("commands", "close");
    d.open();
}

void MainWindow::about() {
    auto *box = new QMessageBox(QMessageBox::NoIcon, QStringLiteral("About LibreThermal"),
                       QStringLiteral("<h3>LibreThermal %1</h3><p>Thermogravimetry (TGA, DTG) and differential scanning calorimetry (DSC): "
                                      "analysis only, no instrument control.</p>"
                                      "<p>Reads text exports, TA Instruments Q series files, TRIOS files (.tri and .xls) of a TGA and its own run files; reports mass-loss steps, DSC peaks, enthalpies and glass "
                                      "transitions, and says which of them can be reported and what to do about the others.</p>"
                                      "<p>Tested with: synthetic and simulated runs, and two files of a TA Instruments SDT Q600 and one of a TGA5500.</p>"
                                      "<p>C. André Ohlin, Umeå University</p><p>MIT licence · github.com/ohlincha/librethermal</p>")
                           .arg(QStringLiteral(LIBRETHERMAL_VERSION)), QMessageBox::Ok, this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setIconPixmap(windowIcon().pixmap(64, 64));
    box->setProperty("title", QStringLiteral("About LibreThermal"));
    box->button(QMessageBox::Ok)->setProperty("commands", "close");
    box->open();
}

void MainWindow::resizeEvent(QResizeEvent *e) {
    QMainWindow::resizeEvent(e);
    QTimer::singleShot(0, this, &MainWindow::fitResults);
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
