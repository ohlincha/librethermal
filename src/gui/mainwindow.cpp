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
    modes_->addItems({QStringLiteral("TGA steps"), QStringLiteral("DSC peaks"), QStringLiteral("Composition")});
    modes_->setCurrentRow(0);
    modes_->setFixedHeight(3 * modes_->sizeHintForRow(0) + 2 * modes_->frameWidth() + 4);
    lv->addWidget(modes_);
    lv->addSpacing(10);
    modeSettings_ = new QStackedWidget(left_);
    {   // TGA
        auto *w = new QWidget(modeSettings_);
        auto *v = new QVBoxLayout(w);
        v->setContentsMargins(0, 0, 0, 0);
        v->addWidget(section(QStringLiteral("Mass in % of"), w));
        refKind_ = new QComboBox(w);
        refKind_->addItems({QStringLiteral("Initial mass (first point)"), QStringLiteral("Mass at temperature"), QStringLiteral("Dry mass (plateau)"), QStringLiteral("Final mass")});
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
        v->addSpacing(8);
        v->addWidget(section(QStringLiteral("Crystallinity"), w));
        polymer_ = new QComboBox(w);
        polymer_->addItem(QStringLiteral("Not calculated"), QString());
        for (const PolymerRef &p : polymerReferences()) polymer_->addItem(p.key + QStringLiteral(", ") + p.name, p.key);
        polymer_->addItem(QStringLiteral("Other polymer"), QStringLiteral("other"));
        polymer_->setToolTip(QStringLiteral("(ΔHm − ΔHcc) / (ΔH100 × polymer fraction), from the melting peak on the first heating and the cold crystallization below it"));
        v->addWidget(polymer_);
        auto *cRow = new QHBoxLayout;
        cRow->addWidget(new QLabel(QStringLiteral("ΔH100"), w));
        dh100_ = spin(w, 0, 5000, 2, 1, QStringLiteral(" J/g"));
        dh100_->setSpecialValueText(QStringLiteral("enter"));
        dh100_->setToolTip(QStringLiteral("Melting enthalpy of the fully crystalline polymer; published values differ by 10 % or more"));
        cRow->addWidget(dh100_, 1);
        v->addLayout(cRow);
        dh100Source_ = new QLabel(w);
        dh100Source_->setProperty("role", "muted");
        dh100Source_->setWordWrap(true);
        v->addWidget(dh100Source_);
        auto *fRow = new QHBoxLayout;
        fRow->addWidget(new QLabel(QStringLiteral("Polymer in sample"), w));
        polyFraction_ = spin(w, 0.01, 100, 2, 1, QStringLiteral(" %"));
        polyFraction_->setValue(100);
        polyFraction_->setToolTip(QStringLiteral("Mass fraction of the polymer (less than 100 % in a filled or blended sample)"));
        fRow->addWidget(polyFraction_, 1);
        v->addLayout(fRow);
        v->addStretch(1);
        modeSettings_->addWidget(w);
    }
    modeSettings_->addWidget(compositionSettings());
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
    hintBox_ = new QFrame(right);
    auto *hb = new QHBoxLayout(hintBox_);
    hb->setContentsMargins(0, 0, 0, 0);
    hintText_ = new QLabel(hintBox_);
    hintText_->setWordWrap(true);
    useHint_ = new QPushButton(QStringLiteral("Use"), hintBox_);
    hb->addWidget(hintText_, 1), hb->addWidget(useHint_);
    hintBox_->hide();
    rv->addWidget(hintBox_);
    connect(useHint_, &QPushButton::clicked, this, [this] {
        const NameHint h = nameHint(run_);
        const int k = mainHeating(run_);
        if (k < 0) return;
        if (h.gas != Atmosphere::Unknown) run_.segments[k].atmosphere = h.gas;
        if (std::isfinite(h.rate)) run_.segments[k].rate = h.rate;
        analyse();
    });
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
    QString why;
    keepList_ = loadReferences(defaultReferenceFile(), &refs_, &why);
    if (!keepList_) status_->setText(why);
    compositionTables();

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
    for (auto *s : {refTemp_, dtgWindow_, minStep_, mass_, dh100_, polyFraction_}) connect(s, &QDoubleSpinBox::valueChanged, this, again);
    connect(polymer_, &QComboBox::currentIndexChanged, this, [this, again] {   // the built-in value, which the user may change
        if (filling_) return;
        filling_ = true;
        dh100_->setValue(0);
        for (const PolymerRef &p : polymerReferences())
            if (p.key == polymer_->currentData().toString()) dh100_->setValue(p.dH100);
        filling_ = false;
        again();
    });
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
    refKind_->setCurrentIndex(settings_.tga.refAtEnd ? 3 : !settings_.tga.refAtTemperature ? 0 : std::isfinite(settings_.tga.refTemp) ? 1 : 2);
    if (std::isfinite(settings_.tga.refTemp)) refTemp_->setValue(settings_.tga.refTemp);
    dtgWindow_->setValue(settings_.tga.dtgWindowK);
    minStep_->setValue(settings_.tga.minStepPct);
    exo_->setCurrentIndex(settings_.dsc.exoUp ? 0 : 1);
    baseline_->setCurrentIndex(settings_.dsc.baseline == BaselineKind::Sigmoidal ? 1 : 0);
    polymer_->setCurrentIndex(std::max(0, polymer_->findData(settings_.crystal.polymer)));
    {
        double v = std::isfinite(settings_.crystal.dH100) ? settings_.crystal.dH100 : 0;
        for (const PolymerRef &p : polymerReferences())
            if (p.key == settings_.crystal.polymer && !std::isfinite(settings_.crystal.dH100)) v = p.dH100;
        dh100_->setValue(v);
    }
    polyFraction_->setValue(100 * settings_.crystal.fraction);
    tgList_->clear();
    for (const Window &w : settings_.glassWindows)
        tgList_->addItem(QStringLiteral("%1 to %2 °C, segment %3").arg(w.from, 0, 'f', 0).arg(w.to, 0, 'f', 0)
                             .arg(w.segment >= 0 && w.segment < run_.segments.size() ? QString::number(w.segment + 1) : QStringLiteral("–")));
    tgList_->setVisible(tgList_->count() > 0);
    tgEmpty_->setVisible(tgList_->count() == 0);
    refTemp_->setVisible(refKind_->currentIndex() == 1);
    mass_->setValue(run_.sampleMass > 0 ? run_.sampleMass : 0);
    blank_->setCurrentIndex(run_.blankCorrected == Stated::Yes ? 1 : run_.blankCorrected == Stated::No ? 2 : 0);
    name_->setText(run_.name);
    filling_ = false;
    fillSegments();
}

void MainWindow::fromWidgets() {
    const int kind = refKind_->currentIndex();
    settings_.tga.refAtTemperature = kind == 1 || kind == 2, settings_.tga.refAtEnd = kind == 3;
    refTemp_->setVisible(kind == 1);
    settings_.tga.refTemp = kind == 2 ? NAN : refTemp_->value();
    settings_.tga.dtgWindowK = dtgWindow_->value();
    settings_.tga.minStepPct = minStep_->value();
    settings_.dsc.exoUp = exo_->currentIndex() == 0;
    settings_.dsc.baseline = baseline_->currentIndex() == 1 ? BaselineKind::Sigmoidal : BaselineKind::Linear;
    settings_.crystal.polymer = polymer_->currentData().toString();
    settings_.crystal.dH100 = dh100_->value() > 0 ? dh100_->value() : NAN;
    settings_.crystal.fraction = polyFraction_->value() / 100;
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
        segments_->setRowHeight(k, 38);   // the choice of gas with its frame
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
    segments_->setFixedHeight(std::clamp<int>(run_.segments.size(), 1, 3) * 38 + 2 * segments_->frameWidth() + 2);   // more: they scroll in their own box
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
    if (run_.hasMass()) modes_->setCurrentRow(modes_->currentRow() == 2 ? 2 : 0);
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
    showHint();
    const bool dsc = modes_->currentRow() == 1;
    plot_->setTopRoom(modes_->currentRow() == 2 ? 0.14 : 0.06);   // Composition: the legend above the highest peak
    results_->setRowCount(0);
    smoothing_->clear();
    updateAnswers();
    if (run_.size() == 0) {
        plot_->clear();
        updateEnabled();
        return;
    }
    const bool composition = modes_->currentRow() == 2;
    if (composition && run_.hasMass() && !simulating_ && analysed_) {
        showComposition();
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
        results_->setRowCount(analysis_.peaks.size() + analysis_.glass.size() + 1);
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
        const Crystallinity &c = analysis_.crystal;
        const bool on = !settings_.crystal.polymer.isEmpty();
        for (QWidget *x : {static_cast<QWidget *>(dh100_), static_cast<QWidget *>(polyFraction_)}) x->setEnabled(on);
        dh100Source_->setText(!on ? QString() : c.source.isEmpty() ? QStringLiteral("No built-in value: enter one.") : QStringLiteral("Source: ") + c.source);
        if (on) {
            const QString none = QStringLiteral("–");
            setRow(results_, row, {QStringLiteral("Crystallinity"), c.ok ? QStringLiteral("%1, ").arg(analysis_.peaks[c.melt].window.segment + 1) + segmentTypeName(SegmentType::Heating) : none,
                                   none, none, none, c.ok ? QStringLiteral("%1 %").arg(f(c.percent, 1)) : none, c.ok ? c.polymer : QString()});
            for (int col = 0; col < results_->columnCount(); ++col)
                if (auto *it = results_->item(row, col)) it->setToolTip(crystallinityText(c));
            if (results_->columnCount() > 7)
                results_->setItem(row, 7, new QTableWidgetItem(c.ok ? QStringLiteral("(ΔHm %1 − ΔHcc %2) / (%3 × %4); %5").arg(f(c.dHm, 1), f(c.dHcc, 1), QString::number(c.dH100, 'g', 4), QString::number(c.fraction, 'g', 3),
                                                                                                                              c.source == QLatin1String("entered by the user") ? c.source : QStringLiteral("Wunderlich 2005"))
                                                                    : c.error));
            ++row;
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
            results_->setRowHeight(k, std::max(results_->rowHeight(k), results_->fontMetrics().boundingRect(QRect(0, 0, width, 1000), Qt::TextWordWrap, it->text()).height() + 6));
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
        for (const Answer &x : a.answers) if (x.dsc == dsc && modes_->currentRow() != 2) show << &x;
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

QWidget *MainWindow::compositionSettings() {
    auto *w = new QWidget(modeSettings_);
    auto *v = new QVBoxLayout(w);
    v->setContentsMargins(0, 0, 0, 0);
    v->addWidget(section(QStringLiteral("Reference runs"), w));
    refTable_ = new QTableWidget(0, 2, w);
    refTable_->setHorizontalHeaderLabels({QStringLiteral("Name"), QStringLiteral("Content\n(wt%)")});
    refTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    refTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    refTable_->verticalHeader()->hide();
    refTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    refTable_->setToolTip(QStringLiteral("Runs of the pure polymer (100 %), or of a formulation that holds a known amount of it"));
    v->addWidget(refTable_, 1);
    auto *h = new QHBoxLayout;
    addRef_ = new QPushButton(QStringLiteral("Add…"), w), removeRef_ = new QPushButton(QStringLiteral("Remove"), w);
    h->addWidget(addRef_), h->addWidget(removeRef_);
    v->addLayout(h);
    connect(addRef_, &QPushButton::clicked, this, [this] {
        for (const QString &f : QFileDialog::getOpenFileNames(this, QStringLiteral("Add runs"))) {
            QString why;
            if (!addReference(f, QFileInfo(f).completeBaseName(), 100, &why)) tell(QStringLiteral("Open"), why);
        }
    });
    connect(removeRef_, &QPushButton::clicked, this, [this] { if (const int r = refTable_->currentRow(); r >= 0 && r < refs_.size()) refs_.removeAt(r), keepReferences(); });
    v->addSpacing(8);
    auto *form = new QFormLayout;
    form->setContentsMargins(0, 0, 0, 0);
    compFrom_ = spin(w, 0, 1500, 0, 10, QStringLiteral(" °C")), compTo_ = spin(w, 0, 1500, 0, 10, QStringLiteral(" °C"));
    compFrom_->setSpecialValueText(QStringLiteral("Automatic")), compTo_->setSpecialValueText(QStringLiteral("Automatic"));
    compShift_ = spin(w, 0, 100, 0, 5, QStringLiteral(" K"));
    compShift_->setValue(compose_.maxShiftK);
    compShift_->setToolTip(QStringLiteral("How far a reference may move beside the shift that its heating rate gives"));
    form->addRow(QStringLiteral("From"), compFrom_);
    form->addRow(QStringLiteral("To"), compTo_);
    form->addRow(QStringLiteral("Largest shift"), compShift_);
    v->addLayout(form);
    for (auto *x : {compFrom_, compTo_, compShift_}) connect(x, &QDoubleSpinBox::valueChanged, this, [this] {
        if (filling_) return;
        compose_.from = compFrom_->value() > 0 ? compFrom_->value() : NAN, compose_.to = compTo_->value() > 0 ? compTo_->value() : NAN, compose_.maxShiftK = compShift_->value();
        refresh();
    });
    basisNote_ = new QLabel(w);
    basisNote_->setProperty("role", "muted");
    basisNote_->setWordWrap(true);
    v->addWidget(basisNote_);
    connect(refTable_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *i) {
        if (filling_ || i->row() >= refs_.size()) return;
        bool ok = true;
        const double c = i->column() ? i->text().toDouble(&ok) : 0;
        if (!i->column() && !i->text().trimmed().isEmpty()) refs_[i->row()].name = i->text().trimmed();
        else if (i->column() && ok && c > 0 && c <= 100) refs_[i->row()].contentPct = c;
        keepReferences();
    });
    return w;
}

void MainWindow::keepReferences() {
    QString why;
    compositionTables();
    refresh();
    if (keepList_ && !saveReferences(defaultReferenceFile(), refs_, &why)) status_->setText(why);
}

Composition MainWindow::composition() const {
    ComposeSettings s = compose_;
    s.basis = settings_.tga;
    return compose(run_, pick(refs_, closestReferences(refs_, run_)), s);
}

void MainWindow::showHint() {
    const NameHint h = run_.size() && !simulating_ ? nameHint(run_) : NameHint{};
    hintBox_->setVisible(h.any());
    if (h.any()) hintText_->setText(h.text());
}

void MainWindow::compositionTables() {
    const bool was = filling_;
    filling_ = true;
    refTable_->setRowCount(refs_.size());
    for (int k = 0; k < refs_.size(); ++k) {
        refTable_->setItem(k, 0, new QTableWidgetItem(refs_[k].name));
        refTable_->setItem(k, 1, new QTableWidgetItem(QString::number(refs_[k].contentPct)));
    }
    compFrom_->setValue(std::isfinite(compose_.from) ? compose_.from : 0), compTo_->setValue(std::isfinite(compose_.to) ? compose_.to : 0), compShift_->setValue(compose_.maxShiftK);
    filling_ = was;
}

bool MainWindow::addReference(const QString &path, const QString &name, double content, QString *why) {
    Reference r;
    Settings s;
    if (!(isRunFile(path) ? readRunFile(path, &r.run, &s, why) : readText(path, &r.run, why))) return false;
    r.name = name, r.contentPct = content;
    refs_ << r;
    keepReferences();
    return true;
}

void MainWindow::showComposition() {
    const Theme &t = Theme::current();
    basisNote_->setText(QStringLiteral("wt% of the %1 (choice under TGA steps)").arg(massBasis()));
    plot_->setLabels(QStringLiteral("Temperature (°C)"), QStringLiteral("Mass loss per kelvin (%/K)"));
    plot_->setRightLabel(QString());
    results_->setHorizontalHeaderLabels({QStringLiteral("Material"), QStringLiteral("Amount\n(wt%)"), QStringLiteral("Detection\nlimit\n(wt%)"), QStringLiteral("Loss\n(%)"),
                                         QStringLiteral("Moved\nby (K)"), QString(), QString(), QStringLiteral("Before you use it")});
    const QString meaning[] = {QStringLiteral("The reference run, or a loss that none of them explains"), QStringLiteral("wt% of the reference material ± one standard uncertainty; below: the most there can be"),
                               QStringLiteral("Three standard uncertainties"), QStringLiteral("The mass that it loses, in % of the %1").arg(massBasis()), QStringLiteral("How far the reference was moved to fit, its heating rate counted")};
    for (int j = 0; j < 5; ++j) results_->horizontalHeaderItem(j)->setToolTip(meaning[j]);
    for (int j : {5, 6}) results_->setColumnHidden(j, true);   // of the other pages
    if (refs_.isEmpty()) {
        plot_->clear();
        plot_->setPlaceholder(QStringLiteral("Add reference runs at the left: the pure polymers that may be in the sample."));
        return;
    }
    const QVector<int> used = closestReferences(refs_, run_);
    filling_ = true;   // of several runs of one material only the closest is used
    for (int k = 0; k < refs_.size() && k < refTable_->rowCount(); ++k)
        for (int j = 0; j < 2; ++j) {
            refTable_->item(k, j)->setForeground(used.contains(k) ? t.text : t.muted);
            refTable_->item(k, j)->setToolTip(used.contains(k) ? QString() : QStringLiteral("Not used: another run of it is closer in gas and heating rate"));
        }
    filling_ = false;
    const Composition c = composition();
    status_->setText(QString());
    if (!c.ok) {
        plot_->clear();
        plot_->setPlaceholder(c.error);
        return;
    }
    Plot::Series m, f;
    m.line = f.line = true, m.markers = f.markers = false;
    m.color = t.accent, f.color = t.second;
    m.label = c.sample, f.label = QStringLiteral("Fit");
    for (int i = 0; i < c.T.size(); ++i) m.pts << QPointF(c.T[i], c.measured[i]), f.pts << QPointF(c.T[i], c.fitted[i]);
    plot_->setSeries({m, f});
    results_->setRowCount(c.parts.size() + c.other.size());
    int row = 0;
    const auto add = [&](const QStringList &v, const QString &note) {
        setRow(results_, row, v);
        results_->setItem(row, 7, new QTableWidgetItem(note));
        results_->item(row++, 7)->setToolTip(note);
    };
    for (int k = 0; k < c.parts.size(); ++k) {
        const Amount &p = c.parts[k];
        QString note;
        for (const QString &r : c.remarks) if (r.contains(p.name) && !r.contains(QStringLiteral("K/min")) && note.isEmpty()) note = r;
        if (note.isEmpty() && !p.found) note = QStringLiteral("Limit: all unexplained loss, %1–%2 °C").arg(p.fromT, 0, 'f', 0).arg(p.toT, 0, 'f', 0);
        if (!k && !c.spans) note = QStringLiteral("A reference is missing: most of the loss is not explained.");
        for (const Alike &x : c.alike) if (x.b == k && c.spans && note.startsWith(c.parts[x.a].name)) note = QStringLiteral("Cannot be told apart from %1: see there").arg(c.parts[x.a].name);   // the sum is told once
        add({p.name, amountText(c, k), QString::number(p.lod, 'f', 2), QString::number(p.lossPct, 'f', 2), QString::number(std::round(p.shiftK) + 0.0, 'f', 0)}, note);
    }
    const QString none = QStringLiteral("–");
    for (const Unexplained &u : c.other) add({QStringLiteral("Not explained"), none, none, QString::number(u.lossPct, 'f', 2), none}, QStringLiteral("At %1 °C; no reference loses mass like this").arg(u.T, 0, 'f', 0));
    QTimer::singleShot(0, this, &MainWindow::fitResults);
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
    if (auto *it = modes_->item(2)) it->setFlags(!has || run_.hasMass() ? it->flags() | Qt::ItemIsEnabled : it->flags() & ~Qt::ItemIsEnabled);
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
    compose_ = ComposeSettings{};
    if (SavedComposition c; isRunFile(path) && readComposition(path, &c)) {
        for (const Reference &x : c.refs) {
            refs_.erase(std::remove_if(refs_.begin(), refs_.end(), [&](const Reference &y) { return sameReference(x, y); }), refs_.end());
            refs_ << x;
        }
        compose_ = c.settings;
    }
    compositionTables();
    setRun(r, s, !isRunFile(path));
    return true;
}

QByteArray MainWindow::runBytes() {
    fromWidgets();
    return withComposition(runToJson(run_, settings_, analysis_), {modes_->currentRow() != 2 ? QVector<Reference>{} : pick(refs_, closestReferences(refs_, run_)), compose_});
}

QByteArray MainWindow::reportBytes() {
    fromWidgets();
    QString text = reportText(run_, settings_, analysis_);
    if (!refs_.isEmpty() && run_.hasMass() && modes_->currentRow() == 2) text += QStringLiteral("\nComposition\n") + composeText({composition()});
    return text.toUtf8();
}

bool MainWindow::saveRunTo(const QString &path, QString *why) {
    QSaveFile f(path);
    const QByteArray b = runBytes();
    if (f.open(QIODevice::WriteOnly) && f.write(b) == b.size() && f.commit()) return true;
    *why = f.errorString();
    return false;
}

bool MainWindow::saveReportTo(const QString &path, QString *why) {
    QSaveFile fl(path);
    const QByteArray b = reportBytes();
    if (fl.open(QIODevice::WriteOnly) && fl.write(b) == b.size() && fl.commit()) return true;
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
    return settings_.tga.basisName().mid(4);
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
    for (int j : {5, 6}) results_->setColumnHidden(j, false);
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
