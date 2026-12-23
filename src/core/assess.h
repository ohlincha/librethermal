#pragma once
// From the findings and results to what is shown: at most three answers for each kind of analysis (can its numbers be
// reported, and what repairs them), marks at the step, residue, hold or peak they concern, and small tables for Details.
// The same words in the window, the report, the command line and the run file. No number is changed or left out here.
#include "core/checks.h"

#include <QJsonObject>

namespace thermal {

enum class Level { Ok, Check, No };
QString answerWords(Level l);   // Can be reported / Check first / Do not report

// An uncertainty is told at a number, and in the answer, from this share of the number on; below it stands in Details only.
constexpr double kMatters = 0.10;
// A blank run mostly corrects buoyancy: the gas around crucible, sample and holder gets lighter on heating, and they seem to
// gain mass. Estimated for this displaced volume (0.2 g of alumina) in N2 or air (1.2 mg/cm³ at 20 °C): 0.04 mg from 30 to 700 °C.
constexpr double kDisplacedCm3 = 0.05;
constexpr double kGasMgPerCm3 = 1.2;
double blankShiftMg(double fromC, double toC);
// a weighing error of a small DSC sample goes straight into the enthalpy
constexpr double kWeighingMg = 0.02;
constexpr double kWeighingMatters = 0.05;

struct Mark {
    enum Row { Step, RampResidue, Hold, Peak, Glass } row = Step;
    enum What { Loss = 1, Residue = 2, Temps = 4, Heat = 8, Direction = 16 };
    int index = 0;             // in steps, holds, peaks or glass
    int what = 0;              // the numbers of that row it concerns; 0: a remark, nothing is wrong
    Level level = Level::Check;
    double effect = 0;         // as a share of the number; the largest is told
    QString topic, text;
};
QString rowText(const QVector<const Mark *> &marks);   // the note at the end of a row

struct Answer {
    bool dsc = false;          // of the DSC results, otherwise of the TGA
    QString name;              // Mass losses, Temperatures, Heat
    Level level = Level::Ok;
    QString text, todo;        // todo: what repairs this answer; empty when it can be reported
};

struct Cell { QString text; Level level = Level::Ok; bool right = false; };
struct Part { QString title, intro; QVector<Cell> heads; QVector<QVector<Cell>> rows; };

struct Assessment {
    QVector<Answer> answers;
    QVector<Mark> marks;
    QVector<Part> details;
    QString checkedTga, checkedDsc;                   // what was checked and what could not be
    QVector<const Mark *> at(Mark::Row row, int index) const;
};

Assessment assess(const Run &run, const TgaResult &tga, const QVector<DscPeak> &peaks, const QVector<GlassTransition> &glass,
                  const Findings &findings, const TgaSettings &ts, const DscSettings &ds);
QString answersText(const Assessment &a);
QString detailsText(const Assessment &a);
QJsonObject toJson(const Assessment &a);

}  // namespace thermal
