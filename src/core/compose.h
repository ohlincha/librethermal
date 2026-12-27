#pragma once
// What the sample is made of, from its mass loss: the sample's loss per kelvin as a sum of the user's reference runs
// (pure polymers, or a formulation of known content), none of them negative, plus a straight background (drift) and,
// where no reference fits, separate losses that are told as "not explained". Amounts are wt% of the reference material:
// what a polymer leaves as residue is counted. resources/help/methods.html, "Which polymer, and how much".
#include "core/tga.h"

#include <QJsonObject>

namespace thermal {

struct Reference {
    QString name;
    Run run;
    double contentPct = 100;      // a formulation: how much of the named material it holds, wt%
    double activationKJ = NAN;    // kJ/mol; stated: the shift with the heating rate follows from it and is not fitted
};

struct ComposeSettings {
    TgaSettings basis;            // per cent of what: the same choice as for the steps
    double maxShiftK = 20;        // a reference may move this far beside the shift its heating rate gives
    double from = NAN, to = NAN;  // °C; NaN: from the references
};

struct Amount {                    // one reference in the sample
    QString name;
    double wt = NAN, sd = NAN;    // wt% of the chosen basis, and one standard uncertainty
    bool found = false;           // at least three standard uncertainties
    double below = NAN;           // 95 % upper limit if it decomposes in the shape of its reference, wt%
    double ceiling = NAN;         // all loss in its range that no other material explains, as wt% of it: holds for any shape
    double fromT = NAN, toT = NAN;   // °C: that range
    double lod = NAN;             // three standard uncertainties, wt%
    double shiftK = 0, rateShiftK = 0;   // moved by, of which from the heating rate
    bool shared = false;          // there, but another reference could give the same loss: alone anything from 0 to the ceiling
    bool unlike = false;          // a loss lies there, but its shape is not that of the reference
    bool shiftAtLimit = false;
    double residuePct = NAN;      // what the reference leaves at the end of the range, % of it
    double peakC = NAN;           // °C: where it loses most, moved as fitted
    double lossPct = NAN;         // its loss in the sample, % of the basis
};
struct Alike {                    // cannot be told apart: only what both lose together is known
    int a = 0, b = 0;
    double similarity = 0;
    bool sum = true;                      // the loss of both is known: something is found, and no third is alike
    double lossPct = NAN, lossSd = NAN;   // % of the basis, one standard uncertainty
    double wtFrom = NAN, wtTo = NAN;      // wt% of both together: if all is the one that leaves less residue, or the other; two uncertainties beside
};
struct Unexplained { double T = NAN, fromT = NAN, toT = NAN, lossPct = NAN, sd = NAN; };   // a loss that no reference gives

struct Composition {
    bool ok = false;
    QString error;
    QString sample, basis;
    double fromT = NAN, toT = NAN, lossPct = NAN;   // the range and the sample's loss in it, % of the basis
    bool spans = true;            // the references explain at least half of the loss that is not drift; else limits only
    double unexplainedPct = 0;    // share of the loss, %
    double driftPct = 0;          // of the basis: the even loss (or gain) that the background takes
    double misfit = NAN;          // rms, %/K
    QVector<Amount> parts;
    QVector<Alike> alike;
    QVector<Unexplained> other;
    QVector<double> T, measured, fitted, background;   // loss per kelvin, %/K
    QVector<QVector<double>> shape;   // of each reference, moved as fitted: loss per kelvin of 1 wt%
    QStringList remarks;
};
Composition compose(const Run &sample, const QVector<Reference> &refs, const ComposeSettings &s = {});

QString amountText(const Composition &c, int part);   // "2.1 ± 0.3", "below 0.4"
QString composeText(const QVector<Composition> &samples);
QJsonObject toJson(const QVector<Composition> &samples);

// Heating rate and gas as written in the name or the header: offered, never used without being asked for.
struct NameHint { Atmosphere gas = Atmosphere::Unknown; QString gasWord; double rate = NAN; QString source; bool any() const { return gas != Atmosphere::Unknown || std::isfinite(rate); } QString text() const; };
NameHint nameHint(const Run &run);   // only what the file does not state itself

}  // namespace thermal
