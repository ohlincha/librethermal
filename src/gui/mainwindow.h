#pragma once
#include "core/analysis.h"

#include <QMainWindow>
#include <QTimer>

class Plot;
class QComboBox;
class QDoubleSpinBox;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class QTextBrowser;
class QAction;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    void openFile(const QString &path);
    void showExample(int which);   // 0: TGA in air, 1: TGA inert, 2: DSC; at once, no replay

protected:
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;
    void changeEvent(QEvent *e) override;

private:
    // followFile: take the DSC sign convention from the file (a fresh export), not for our own saved runs
    void setRun(const thermal::Run &run, const thermal::Settings &s, bool followFile = true);
    void fromWidgets();      // the widgets into run_ / settings_
    void toWidgets();        // settings_ / run_ into the widgets
    void analyse();
    void refresh();          // plot, table, verdict from analysis_
    void plotTga();
    void plotDsc();
    void fillSegments();
    void startSimulation();
    void stopSimulation();
    void simulationTick();
    void clearAll();
    void updateEnabled();
    void saveRun();
    void saveReport();
    void about();
    void help(bool methods);

    thermal::Run run_, full_;    // full_: the simulated run being played
    thermal::Settings settings_;
    thermal::Analysis analysis_;
    bool analysed_ = false, simulating_ = false, filling_ = false, refreshPending_ = false;
    bool followFile_ = false;   // the next analysis takes the sign convention from the file (once per run)
    int played_ = 0;
    QTimer simTimer_;

    QListWidget *modes_ = nullptr;
    QStackedWidget *modeSettings_ = nullptr;
    QComboBox *refKind_ = nullptr, *exo_ = nullptr, *baseline_ = nullptr, *simKind_ = nullptr, *blank_ = nullptr;
    QComboBox *tgSeg_ = nullptr;   // the heating or cooling segment a glass-transition window is added to
    QDoubleSpinBox *refTemp_ = nullptr, *dtgWindow_ = nullptr, *minStep_ = nullptr, *tgFrom_ = nullptr, *tgTo_ = nullptr, *mass_ = nullptr;
    QPushButton *addTg_ = nullptr, *removeTg_ = nullptr, *simulate_ = nullptr, *stop_ = nullptr, *clear_ = nullptr;
    QListWidget *tgList_ = nullptr;
    QLineEdit *name_ = nullptr;
    QTableWidget *segments_ = nullptr, *results_ = nullptr;
    Plot *plot_ = nullptr;
    QLabel *verdict_ = nullptr, *status_ = nullptr, *smoothing_ = nullptr, *tgEmpty_ = nullptr;
    QTextBrowser *findings_ = nullptr;
    QFrame *left_ = nullptr;
    QAction *open_ = nullptr, *save_ = nullptr, *report_ = nullptr;
};
