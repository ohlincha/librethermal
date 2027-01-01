#pragma once
#include "core/analysis.h"
#include "core/references.h"

#include <QMainWindow>
#include <QTimer>

class Plot;
class QComboBox;
class QDialog;
class QDoubleSpinBox;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QTableWidget;
class QTextBrowser;
class QAction;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    void openFile(const QString &path) { QString why; if (!openRun(path, &why)) tell(QStringLiteral("Open"), why); }
    void showDetails();            // the tables behind the answers
    void showExample(int which);   // 0: TGA in air, 1: TGA inert, 2: DSC; at once, no replay

signals:
    void simulated();   // the simulation has ended

protected:
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;
    void changeEvent(QEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;

private:
    friend class Remote;   // librethermal-cli --remote (gui/remote.h)
    bool openRun(const QString &path, QString *why);
    QByteArray runBytes();      // the run file, as Save run writes it
    QByteArray reportBytes();   // the report, as Save report writes it
    bool saveRunTo(const QString &path, QString *why);
    bool saveReportTo(const QString &path, QString *why);
    bool addGlass(int segment, double from, double to, QString *why);
    void removeGlass(int row);
    void tell(const QString &title, const QString &text);
    QString massBasis() const;   // "initial mass" or "mass at 120 °C"
    QStringList tableHeads(bool dsc) const, tableMeaning(bool dsc) const;
    void setHeads(bool dsc);
    // followFile: take the DSC sign convention from the file (a fresh export), not for our own saved runs
    void setRun(const thermal::Run &run, const thermal::Settings &s, bool followFile = true);
    void fromWidgets();      // the widgets into run_ / settings_
    void toWidgets();        // settings_ / run_ into the widgets
    void analyse();
    void refresh();          // plot, table, answers from analysis_
    void plotTga();
    void plotDsc();
    void showComposition();  // table and plot of the page Composition
    bool addReference(const QString &path, const QString &name, double content, QString *why);
    QWidget *compositionSettings();
    void compositionTables();
    void keepReferences();   // the changed list: kept, shown, used
    thermal::Composition composition() const;
    void showHint();         // gas and heating rate as the file name has them
    void fillSegments();
    void startSimulation();
    void stopSimulation();
    void simulationTick();
    void clearAll();
    void fitResults();
    void updateAnswers();    // the answers of the mode at the right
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

    QVector<thermal::Reference> refs_;   // the user's reference runs, for every sample until removed
    QPushButton *addRef_ = nullptr, *removeRef_ = nullptr;
    QTableWidget *refTable_ = nullptr;
    QLabel *basisNote_ = nullptr;
    thermal::ComposeSettings compose_;
    bool keepList_ = true;               // false: the kept list could not be read and is not overwritten
    QDoubleSpinBox *compFrom_ = nullptr, *compTo_ = nullptr, *compShift_ = nullptr;
    QFrame *hintBox_ = nullptr;
    QLabel *hintText_ = nullptr;
    QPushButton *useHint_ = nullptr;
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
    QFrame *answerBox_[3] = {};
    QLabel *answerName_[3] = {}, *answerWord_[3] = {}, *answerText_[3] = {}, *answerTodo_[3] = {};
    QLabel *checked_ = nullptr, *status_ = nullptr, *smoothing_ = nullptr, *tgEmpty_ = nullptr;
    QComboBox *polymer_ = nullptr;                                   // crystallinity: none, PE, PP, PET, other
    QDoubleSpinBox *dh100_ = nullptr, *polyFraction_ = nullptr;      // ΔH100 (J/g), polymer in the sample (%)
    QLabel *dh100Source_ = nullptr;
    QDialog *details_ = nullptr;
    QTextBrowser *detailsText_ = nullptr;
    QFrame *left_ = nullptr;
    QSplitter *split_ = nullptr;
    QAction *open_ = nullptr, *save_ = nullptr, *report_ = nullptr, *showLeft_ = nullptr;
};
