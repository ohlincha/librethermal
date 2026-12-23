#include "core/assess.h"
#include "core/numeric.h"

#include <QJsonArray>
#include <algorithm>
#include <array>

namespace thermal {

QString answerWords(Level l) {
    return l == Level::No ? QStringLiteral("Do not report") : l == Level::Check ? QStringLiteral("Check first") : QStringLiteral("Can be reported");
}

double blankShiftMg(double fromC, double toC) {
    return kDisplacedCm3 * kGasMgPerCm3 * 293.15 * (1 / (fromC + 273.15) - 1 / (toC + 273.15));
}

QString markText(const Mark &m) {
    return m.what == 0 ? m.text : (m.level == Level::No ? QStringLiteral("Do not use ") : QStringLiteral("Check: ")) + m.text;
}

QVector<const Mark *> Assessment::at(Mark::Row row, int index) const {
    QVector<const Mark *> out;
    for (const Mark &m : marks)
        if (m.row == row && m.index == index) out << &m;
    std::stable_sort(out.begin(), out.end(), [](const Mark *a, const Mark *b) { return a->level > b->level; });
    return out;
}

namespace {
QString f(double v, int d) { return std::isfinite(v) ? QString::number(v, 'f', d) : QStringLiteral("–"); }
QString upper(const QString &t) { return t.left(1).toUpper() + t.mid(1); }
QString andList(const QStringList &w) {
    return w.size() < 2 ? w.join(QString()) : w.mid(0, w.size() - 1).join(QStringLiteral(", ")) + QStringLiteral(" and ") + w.last();
}
QString numbered(const char *one, const QVector<int> &k) {   // "step 2", "steps 1 and 3"
    QStringList n;
    for (int i : k) n << QString::number(i + 1);
    return QLatin1String(one) + (k.size() > 1 ? QStringLiteral("s ") : QStringLiteral(" ")) + andList(n);
}
const Finding *find(const Findings &fs, const char *topic) {
    for (const Finding &x : fs)
        if (x.topic == QLatin1String(topic)) return &x;
    return nullptr;
}
bool matters(double part, double whole) { return std::isfinite(part) && !(std::abs(part) < kMatters * std::abs(whole)); }

// what one cause does to an answer (without the capital and the full stop), and what repairs it
struct Cause { QString text, todo; };
// the first two causes in one sentence, then what can be used all the same; each with its own remedy
void fill(Answer *a, const QVector<Cause> &causes, const QString &usable) {
    if (causes.isEmpty()) return;
    a->level = std::max(a->level, Level::Check);
    QStringList t, todo;
    for (const Cause &x : causes) {
        if (t.size() == 2) break;
        t << x.text;
        if (!todo.contains(x.todo)) todo << x.todo;
    }
    a->text = upper(t.join(QStringLiteral("; "))) + QLatin1Char('.');
    if (!usable.isEmpty()) a->text += QLatin1Char(' ') + upper(usable) + (causes.size() > 2 ? QStringLiteral(" can be reported; the table marks the rest.") : QStringLiteral(" can be reported."));
    else if (causes.size() > 2) a->text += QStringLiteral(" The table marks the rest.");
    a->todo = todo.join(QLatin1Char(' '));
}

// the median heating rate between two temperatures of a segment, NaN when not known there
double rateBetween(const Run &run, const QVector<double> &rates, int segment, double from, double to) {
    QVector<double> v;
    const Segment &g = run.segments[segment];
    for (int i = 0; i < rates.size(); ++i)
        if (std::isfinite(rates[i]) && run.temp[g.begin + i] >= std::min(from, to) && run.temp[g.begin + i] <= std::max(from, to)) v << rates[i];
    if (v.isEmpty()) return NAN;
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return v[v.size() / 2];
}
bool rateOff(double here, double mean) { return std::isfinite(here) && std::abs(here - mean) > kRateTolerance * std::abs(mean); }

struct Builder {
    const Run &run;
    const Findings &fs;
    Assessment a;

    void mark(Mark::Row row, int k, int what, Level l, const char *topic, const QString &text) {
        if (what && (marksOf(row, k) & what) == what) return;   // each number once: the causes come in the order of importance, all are in Details
        Mark m;
        m.row = row, m.index = k, m.what = what, m.level = what ? l : Level::Ok, m.topic = QLatin1String(topic), m.text = text;
        a.marks << m;
    }
    int marksOf(Mark::Row row, int k) const {
        int w = 0;
        for (const Mark &m : a.marks) if (m.row == row && m.index == k) w |= m.what;
        return w;
    }
    bool marked(Mark::Row row, int k, int what) const {
        return std::any_of(a.marks.begin(), a.marks.end(), [&](const Mark &m) { return m.row == row && m.index == k && (m.what & what); });
    }
    void part(const QString &title, const QString &intro, const QVector<Cell> &heads, const QVector<QVector<Cell>> &rows) {
        if (!rows.isEmpty()) a.details << Part{title, intro, heads, rows};
    }

    void tga(const TgaResult &r, const TgaSettings &st) {
        Answer loss{false, QStringLiteral("Mass losses"), Level::Ok, {}, {}}, temps{false, QStringLiteral("Temperatures"), Level::Ok, {}, {}};
        const Segment &g = run.segments[r.segment];
        const int count = r.steps.size();
        const QString ref = st.refAtTemperature ? QStringLiteral("the mass at %1 °C").arg(f(st.refTemp, 0)) : QStringLiteral("the initial mass");
        QVector<Cause> lossWhy, tempWhy;

        // a step whose DTG peak lies in the first half window of the ramp began before it
        for (int k = 0; k < count; ++k) {
            const Step &s = r.steps[k];
            if (s.peak - g.begin > r.window / 2) continue;
            mark(Mark::Step, k, Mark::Temps, Level::No, "start", QStringLiteral("the temperatures: it began before the ramp"));
            mark(Mark::Step, k, Mark::Loss, Level::Check, "start", QStringLiteral("loss at least %1 %").arg(f(s.lossPct, 2)));
            lossWhy << Cause{QStringLiteral("step %1 began before the ramp, so its loss is at least %2 %").arg(k + 1).arg(f(s.lossPct, 2)),
                             QStringLiteral("Give step %1 as a lower limit.").arg(k + 1)};
            tempWhy << Cause{QStringLiteral("step %1 began before the ramp, so its temperatures are only those of the start").arg(k + 1),
                             QStringLiteral("Leave them out, or start the run at a lower temperature.")};
        }

        // overlap: between the two steps the mass keeps falling at the DTG minimum; that part can belong to either
        QVector<QVector<Cell>> overlapRows;
        QVector<int> hit;      // steps whose loss it changes, in the group of overlapping steps first ... k
        int first = -1;
        for (int k = 1; k <= count; ++k) {
            if (k < count && r.steps[k].overlapsPrevious) {
                const Step &p = r.steps[k - 1], &s = r.steps[k];
                const bool crossed = !(s.onset > p.endset);
                const double between = crossed ? NAN : std::abs(r.dtg[s.from]) * (s.onset - p.endset);
                bool pair = false;
                for (int j : {k - 1, k})
                    if (!std::isfinite(between) || matters(between, r.steps[j].lossPct)) {
                        pair = true;
                        if (!hit.contains(j)) hit << j;
                    }
                if (pair && first < 0) first = k - 1;
                if (crossed) {
                    mark(Mark::Step, k - 1, Mark::Temps, Level::Check, "overlap", QStringLiteral("endset hidden under step %1").arg(k + 1));
                    mark(Mark::Step, k, Mark::Temps, Level::Check, "overlap", QStringLiteral("onset hidden under step %1").arg(k));
                    tempWhy << Cause{QStringLiteral("steps %1 and %2 run into each other, so the endset of the first and the onset of the second are uncertain").arg(k).arg(k + 1),
                                     QStringLiteral("Report their DTG peaks only, or heat more slowly.")};
                }
                overlapRows << QVector<Cell>{c(QStringLiteral("%1 and %2").arg(k).arg(k + 1)), n(f(s.fromT, 0)), n(crossed ? QStringLiteral("not separate") : f(between, 2), pair ? Level::Check : Level::Ok),
                                             n(f(p.lossPct, 2)), n(f(s.lossPct, 2)), n(f(p.lossPct + s.lossPct, 2))};
                if (pair) continue;
            }
            if (first < 0) continue;   // the group ends before step k
            const int last = k - 1;
            double sum = 0;
            for (int j = first; j <= last; ++j) sum += r.steps[j].lossPct;
            const QString both = f(sum, 2), names = last == first + 1 ? QStringLiteral("steps %1 and %2").arg(first + 1).arg(last + 1) : QStringLiteral("steps %1 to %2").arg(first + 1).arg(last + 1);
            for (int j : hit)
                mark(Mark::Step, j, Mark::Loss, Level::Check, "overlap",
                     last == first + 1 ? QStringLiteral("overlaps step %1, together %2 %").arg(j == first ? last + 1 : first + 1).arg(both)
                                       : QStringLiteral("%1 overlap, together %2 %").arg(names, both));
            lossWhy << Cause{QStringLiteral("%1 overlap, so the loss of %2 is uncertain").arg(names, hit.size() == last - first + 1 ? QStringLiteral("each") : numbered("step", hit)),
                             QStringLiteral("Report %1 together (%2 %), or heat more slowly.").arg(names, both)};
            hit.clear(), first = -1;
        }

        // DTG peak against the noise
        QVector<int> weak;
        for (int k = 0; k < count; ++k)
            if (r.steps[k].peakToNoise < kMinPeakToNoise) {
                weak << k;
                mark(Mark::Step, k, Mark::Loss | Mark::Temps, Level::Check, "noise", QStringLiteral("may be noise, DTG peak only %1 × the noise").arg(f(r.steps[k].peakToNoise, 1)));
            }
        if (!weak.isEmpty()) {
            const Cause w{numbered("step", weak) + QStringLiteral(" may be noise"), QStringLiteral("Repeat the run with more sample, or widen the DTG window.")};
            lossWhy << w;
            tempWhy << w;
        }

        // the effect of a missing blank, for each number of this run
        const double refMg = run.massPercent ? run.sampleMass * r.refMass / 100 : r.refMass;
        const bool blankOpen = run.blankCorrected != Stated::Yes, blankKnown = refMg > 0;
        QVector<QVector<Cell>> blankRows;
        if (blankOpen && blankKnown) {
            QStringList of;
            QVector<int> ofSteps;
            int residues = 0;
            double least = INFINITY, most = 0;
            auto test = [&](Mark::Row row, int k, int what, const QString &name, double value, double from, double to) {
                const double shift = std::abs(blankShiftMg(from, to)) / refMg * 100;
                const bool hit = matters(shift, value);
                blankRows << QVector<Cell>{c(upper(name)), n(f(value, 2)), n(QStringLiteral("%1").arg(f(shift, 2)), hit ? Level::Check : Level::Ok)};
                if (!hit) return;
                least = std::min(least, shift), most = std::max(most, shift);
                if (row == Mark::Step) ofSteps << k;
                else ++residues;
                mark(row, k, what, Level::Check, "blank", QStringLiteral("%1 ± %2 % without a blank").arg(what == Mark::Loss ? QStringLiteral("loss") : QStringLiteral("residue"), f(shift, 1)));
            };
            for (int k = 0; k < count; ++k) test(Mark::Step, k, Mark::Loss, QStringLiteral("the loss of step %1").arg(k + 1), r.steps[k].lossPct, r.steps[k].fromT, r.steps[k].toT);
            test(Mark::RampResidue, 0, Mark::Residue, QStringLiteral("the residue at %1 °C").arg(f(run.temp[g.end - 1], 0)), r.residuePct, r.refT, run.temp[g.end - 1]);
            for (int k = 0; k < r.holds.size(); ++k)
                test(Mark::Hold, k, Mark::Residue, QStringLiteral("the residue after the hold"), r.holds[k].residuePct, r.refT, r.holds[k].temp);
            if (!ofSteps.isEmpty()) of << numbered("step", ofSteps);
            if (residues) of << (residues > 1 && residues == 1 + r.holds.size() ? QStringLiteral("all residues") : residues > 1 ? QStringLiteral("some residues") : r.holds.isEmpty() ? QStringLiteral("the residue") : QStringLiteral("one residue"));
            if (!of.isEmpty()) {
                const bool many = of.size() > 1 || ofSteps.size() > 1 || residues > 1;
                const QString size = f(least, 1) == f(most, 1) ? f(most, 1) : f(least, 1) + QStringLiteral("–") + f(most, 1);
                lossWhy << Cause{QStringLiteral("without a blank run, %1 %2 uncertain by about %3 % of %4").arg(andList(of), many ? QStringLiteral("are") : QStringLiteral("is"), size, ref),
                                 run.blankCorrected == Stated::No ? QStringLiteral("Subtract a blank run, or use more sample.")
                                                                  : QStringLiteral("Subtract a blank run, or set Blank subtracted if it was done.")};
            }
        }

        // drift before the first step
        QVector<QVector<Cell>> startRows;
        if (find(fs, "drift")) {
            const QString size = f(std::abs(r.driftPct), 2), span = QStringLiteral("%1–%2 °C").arg(f(r.driftFromT, 0), f(r.driftToT, 0));
            const QString way = r.driftPct < 0 ? QStringLiteral("lost") : QStringLiteral("gained");
            QStringList of;
            if (count > 0 && matters(r.driftPct, r.steps[0].lossPct)) {
                of << QStringLiteral("the loss of step 1");
                mark(Mark::Step, 0, Mark::Loss, Level::Check, "drift", QStringLiteral("%1 % %2 just before it").arg(size, way));
            }
            if (matters(r.driftPct, r.residuePct)) {
                of << QStringLiteral("the residue");
                mark(Mark::RampResidue, 0, Mark::Residue, Level::Check, "drift", QStringLiteral("%1 % %2 before the first step").arg(size, way));
            }
            if (!of.isEmpty())
                lossWhy << Cause{QStringLiteral("%1 % was %2 before the first step (%3), so %4 may be off by as much").arg(size, way, span, andList(of)),
                                 QStringLiteral("Let the balance settle under the purge gas before heating.")};
            startRows << QVector<Cell>{c(span), n(f(r.driftPct, 2), of.isEmpty() ? Level::Ok : Level::Check), c(QStringLiteral("drift, buoyancy or drying"))};
        }

        // later holds: a loss on the change to air, and a hold that begins within the ramp
        QVector<QVector<Cell>> holdRows;
        for (int k = 0; k < r.holds.size(); ++k) {
            const HoldLoss &h = r.holds[k];
            const QString name = QStringLiteral("Hold at %1 °C").arg(f(h.temp, 0));
            if (std::abs(h.earlyPct) >= kEarlyLossPct && h.segment == r.segment + 1) {
                const QString way = h.earlyPct > 0 ? QStringLiteral("low") : QStringLiteral("high");
                holdRows << QVector<Cell>{c(name), c(QStringLiteral("It begins in the last points of the ramp: the residue at the end of the ramp is %1 % too %2.").arg(f(std::abs(h.earlyPct), 2), way)),
                                          c(QStringLiteral("Add the loss and the residue of the hold: %1 % was left before it.").arg(f(h.lossPct + h.residuePct, 2)))};
                if (matters(h.earlyPct, r.residuePct)) {
                    mark(Mark::RampResidue, 0, Mark::Residue, Level::Check, "early", QStringLiteral("residue %1 % too %2, the hold began early").arg(f(std::abs(h.earlyPct), 2), way));
                    lossWhy << Cause{QStringLiteral("the residue of the ramp is %1 % too %2, because the hold began before the ramp ended").arg(f(std::abs(h.earlyPct), 2), way),
                                     QStringLiteral("Use %1 % as the residue before the hold.").arg(f(h.lossPct + h.residuePct, 2))};
                }
            }
            if (!h.gasToAir) continue;
            const Finding *small = find(fs, "gas");
            const bool tooSmall = small && (refMg > 0 ? h.lossPct / 100 * refMg < kGasChangeMg : h.lossPct < kGasChangePct);
            if (tooSmall) {
                mark(Mark::Hold, k, Mark::Loss, Level::Check, "gas", QStringLiteral("too small to be read as C"));
                lossWhy << Cause{QStringLiteral("the loss in air at %1 °C is too small to be read as C").arg(f(h.temp, 0)), QStringLiteral("Subtract a blank run with the same gas change, or use more sample.")};
                holdRows << QVector<Cell>{c(name), c(QStringLiteral("%1 % lost after the change to air. The change of gas alone can shift the balance by as much.").arg(f(h.lossPct, 2)), Level::Check), c(small->advice)};
            } else {
                const QString what = h.temp < kOrganicsGoneC ? QStringLiteral("C or organic matter") : QStringLiteral("mostly C");
                mark(Mark::Hold, k, 0, Level::Ok, "carbon", upper(what) + QStringLiteral(", burnt in air"));
                holdRows << QVector<Cell>{c(name), c(QStringLiteral("%1 % lost after the change to air: %2 left after the ramp. The rest (%3 %) is ash or oxide if the mass is constant at the end.").arg(f(h.lossPct, 2), what, f(h.residuePct, 2))),
                                          c(QStringLiteral("Metals that gain mass on oxidation make C too low; a sample still decomposing at the end of the ramp makes it too high."))};
            }
        }

        // the heating rate at each step
        const QVector<double> rates = localRates(run, r.segment);
        QVector<QVector<Cell>> stepRows;
        for (int k = 0; k < count; ++k) {
            const Step &s = r.steps[k];
            const double here = rateBetween(run, rates, r.segment, std::isfinite(s.onset) ? s.onset : s.fromT, std::isfinite(s.endset) ? s.endset : s.toT);
            const bool off = rateOff(here, g.rate);
            if (off) {
                mark(Mark::Step, k, Mark::Temps, Level::Check, "rate", QStringLiteral("temperatures are for %1 K/min").arg(f(here, 1)));
                tempWhy << Cause{QStringLiteral("the heating rate at step %1 was %2 K/min, not %3").arg(k + 1).arg(f(here, 1), f(g.rate, 1)), QStringLiteral("Give the rate at the step with its temperatures, or repeat the run.")};
            }
            stepRows << QVector<Cell>{c(QString::number(k + 1)), n(f(s.peakToNoise, 0), s.peakToNoise < kMinPeakToNoise ? Level::Check : Level::Ok), n(f(here, 1), off ? Level::Check : Level::Ok)};
        }

        // the answers
        auto usable = [&](int what) {
            QVector<int> k;
            for (int i = 0; i < count; ++i) if (!marked(Mark::Step, i, what)) k << i;
            QStringList w;
            if (!k.isEmpty()) w << numbered("step", k);
            if (what == Mark::Loss) {
                bool res = marked(Mark::RampResidue, 0, Mark::Residue);
                for (int i = 0; i < r.holds.size(); ++i) res |= marked(Mark::Hold, i, Mark::Residue);
                if (!res) w << QStringLiteral("the residue");
            }
            return andList(w);
        };
        loss.text = count == 0 ? QStringLiteral("No mass-loss step above %1 %.").arg(QString::number(st.minStepPct, 'g', 2))
                               : QStringLiteral("%1 mass loss%2 and the residue, in % of %3.").arg(count).arg(count > 1 ? QStringLiteral("es") : QString(), ref);
        fill(&loss, lossWhy, usable(Mark::Loss));
        a.answers << loss;
        if (count > 0) {
            temps.text = QStringLiteral("Onset, peak and endset of %1 step%2").arg(count).arg(count > 1 ? QStringLiteral("s") : QString())
                         + (std::isfinite(g.rate) && run.hasTime() ? QStringLiteral(" at %1 K/min.").arg(f(g.rate, 1)) : QStringLiteral("; the heating rate is not known."));
            fill(&temps, tempWhy, usable(Mark::Temps));
            const bool none = std::all_of(r.steps.begin(), r.steps.end(), [&, k = 0](const Step &) mutable {
                const int i = k++;
                return std::any_of(a.marks.begin(), a.marks.end(), [i](const Mark &m) { return m.row == Mark::Step && m.index == i && (m.what & Mark::Temps) && m.level == Level::No; });
            });
            if (none) temps.level = Level::No;
            a.answers << temps;
        }
        QStringList did{QStringLiteral("noise"), QStringLiteral("overlap"), QStringLiteral("drift")}, not_, open;
        (run.hasTime() ? did : not_) << QStringLiteral("heating rate");
        if (blankOpen) (blankKnown ? did : not_) << QStringLiteral("effect of a blank");
        if (run.blankCorrected == Stated::Unknown) open << QStringLiteral("blank");
        if (find(fs, "atmosphere")) open << QStringLiteral("gas");
        a.checkedTga = said(did, not_, open);

        part(QStringLiteral("Steps"), QStringLiteral("A DTG peak below %1 × the noise may be noise. Temperatures shift with the heating rate (mean %2 K/min).").arg(kMinPeakToNoise).arg(f(g.rate, 1)),
             {c("Step"), n("DTG peak ÷ noise"), n("Heating rate at the step (K/min)")}, stepRows);
        part(QStringLiteral("Overlapping steps"), QStringLiteral("The loss is split at the DTG minimum. Between the two steps the mass keeps falling slowly (DTG at the minimum × the gap between them); that part can belong to either. Their sum is not affected."),
             {c("Steps"), n("Split at (°C)"), n("Slow loss between them (%)"), n("First (%)"), n("Second (%)"), n("Together (%)")}, overlapRows);
        part(QStringLiteral("Effect of a missing blank"),
             QStringLiteral("On heating, crucible and sample seem to gain mass because the gas around them gets lighter: about %1 mg over this ramp for a displaced volume of %2 cm³ (assumed). Marked from %3 % of the number on.")
                 .arg(f(blankShiftMg(g.tStart, g.tEnd), 2)).arg(kDisplacedCm3).arg(100 * kMatters),
             {c("Number"), n("Value (%)"), n("May be off by (%)")}, blankRows);
        part(QStringLiteral("Before the first step"), QStringLiteral("The mass should be constant here. Marked when it changes a number by %1 % or more of its value.").arg(100 * kMatters),
             {c("Range"), n("Change (%)"), c("May be")}, startRows);
        part(QStringLiteral("The hold after the ramp"), QString(), {c("Hold"), c("What it means"), c("Keep in mind")}, holdRows);
    }

    void dsc(const QVector<DscPeak> &peaks, const QVector<GlassTransition> &glass, const DscSettings &st) {
        Answer heat{true, QStringLiteral("Heat"), Level::Ok, {}, {}}, temps{true, QStringLiteral("Temperatures"), Level::Ok, {}, {}};
        const QString exo = st.exoUp ? QStringLiteral("up") : QStringLiteral("down");
        const int count = peaks.size(), events = count + glass.size();
        if (events == 0) {
            heat.text = QStringLiteral("No peak was found.");
            a.answers << heat;
            a.checkedDsc = said({QStringLiteral("peaks above the noise")}, {}, {});
            return;
        }
        bool any = false;
        for (const DscPeak &p : peaks) any |= std::isfinite(p.enthalpy);
        for (const GlassTransition &g : glass) any |= std::isfinite(g.deltaCp);
        const QString quantity = count == 0 ? QStringLiteral("ΔCp") : QStringLiteral("ΔH");
        const bool swapped = run.exoUp != Stated::Unknown && (run.exoUp == Stated::Yes) != st.exoUp;
        if (!any) {   // one cause for all peaks
            heat.level = Level::No;
            if (!run.heatFlowUnknownUnit.isEmpty())
                heat.text = QStringLiteral("No %1: the heat flow unit \"%2\" is not known.").arg(quantity, run.heatFlowUnknownUnit), heat.todo = QStringLiteral("Export the heat flow in mW or W/g.");
            else if (run.heatFlowArbitrary)
                heat.text = QStringLiteral("No %1: the heat flow is not calibrated.").arg(quantity), heat.todo = QStringLiteral("Export the calibrated heat flow (mW or W/g).");
            else if (!run.hasTime())
                heat.text = QStringLiteral("No %1: the file has no time column.").arg(quantity), heat.todo = QStringLiteral("Export the time too.");
            else if (!(run.sampleMass > 0))
                heat.text = QStringLiteral("No %1 per gram: the sample mass is not known.").arg(quantity), heat.todo = QStringLiteral("Enter the sample mass.");
            else
                heat.text = QStringLiteral("No %1 could be calculated.").arg(quantity), heat.todo = QStringLiteral("Choose a wider window.");
        } else {
            QStringList what;
            if (count) what << QStringLiteral("ΔH of %1 peak%2").arg(count).arg(count > 1 ? QStringLiteral("s") : QString());
            if (!glass.isEmpty()) what << QStringLiteral("ΔCp of %1 glass transition%2").arg(glass.size()).arg(glass.size() > 1 ? QStringLiteral("s") : QString());
            heat.text = andList(what) + QLatin1Char('.');
            if (run.exoUp == Stated::Unknown) heat.text += QStringLiteral(" The file does not say which way is exothermic; %1 is used.").arg(exo);
            QVector<Cause> why;
            if (swapped)
                why << Cause{QStringLiteral("the file says exo %1, but exo %2 is set, so endothermic and exothermic are swapped").arg(st.exoUp ? QStringLiteral("down") : QStringLiteral("up"), exo),
                             QStringLiteral("Set Sign to exo %1, unless you know that the file is wrong.").arg(st.exoUp ? QStringLiteral("down") : QStringLiteral("up"))};
            const double weighing = kWeighingMg / run.sampleMass;
            const bool light = weighing >= kWeighingMatters;   // false when the mass is not known (heat flow in W/g)
            if (light)
                why << Cause{QStringLiteral("a weighing error of %1 mg changes every %2 by %3 %").arg(kWeighingMg).arg(quantity, f(100 * weighing, 0)), QStringLiteral("Use more sample.")};
            fill(&heat, why, light ? QString() : QStringLiteral("the size of each %1").arg(quantity));
            for (int k = 0; k < count; ++k) {
                if (swapped) mark(Mark::Peak, k, Mark::Direction, Level::Check, "sign", QStringLiteral("endothermic and exothermic may be swapped"));
                if (light) mark(Mark::Peak, k, Mark::Heat, Level::Check, "mass", QStringLiteral("ΔH ± %1 % from weighing").arg(f(100 * weighing, 0)));
            }
            for (int k = 0; k < glass.size() && light; ++k) mark(Mark::Glass, k, Mark::Heat, Level::Check, "mass", QStringLiteral("ΔCp ± %1 % from weighing").arg(f(100 * weighing, 0)));
        }

        QVector<Cause> why;
        QVector<QVector<Cell>> rows;
        int fine = 0;
        QStringList offNames;
        auto rate = [&](Mark::Row row, int k, const QString &name, int segment, double from, double to) {
            const double mean = run.segments[segment].rate, here = rateBetween(run, localRates(run, segment), segment, from, to);
            const bool bad = rateOff(here, mean);
            rows << QVector<Cell>{c(upper(name)), c(segmentTypeName(run.segments[segment].type)), n(f(mean, 1)), n(f(here, 1), bad ? Level::Check : Level::Ok)};
            if (!bad) { ++fine; return; }
            mark(row, k, Mark::Temps, Level::Check, "rate", QStringLiteral("temperatures are for %1 K/min").arg(f(here, 1)));
            offNames << QStringLiteral("%1 K/min at %2 instead of %3").arg(f(here, 1), name, f(mean, 1));
        };
        for (int k = 0; k < count; ++k) rate(Mark::Peak, k, QStringLiteral("peak %1").arg(k + 1), peaks[k].window.segment, peaks[k].onset, peaks[k].endset);
        for (int k = 0; k < glass.size(); ++k) rate(Mark::Glass, k, QStringLiteral("the glass transition"), glass[k].window.segment, glass[k].onset, glass[k].endset);
        temps.text = run.hasTime() ? QStringLiteral("Onset and endset of %1 event%2, with the peak or midpoint.").arg(events).arg(events > 1 ? QStringLiteral("s") : QString())
                                   : QStringLiteral("Found, but the heating rate is not known.");
        if (!offNames.isEmpty()) {
            if (offNames.size() > 2) offNames = QStringList{QStringLiteral("not as set at %1 of %2 events").arg(offNames.size()).arg(events)};
            why << Cause{QStringLiteral("the heating rate was ") + andList(offNames), QStringLiteral("Give the rate at the event with its temperatures, or repeat the run.")};
        }
        fill(&temps, why, fine ? QStringLiteral("the other temperatures") : QString());
        a.answers << heat << temps;
        QStringList did{QStringLiteral("sign"), QStringLiteral("unit"), QStringLiteral("weighing error")}, not_, open;
        if (!(run.sampleMass > 0)) not_ << did.takeLast();
        (run.hasTime() ? did : not_) << QStringLiteral("heating rate");
        if (run.exoUp == Stated::Unknown) open << QStringLiteral("sign"), did.removeFirst();
        a.checkedDsc = said(did, not_, open);
        part(QStringLiteral("Heating rate at each peak"), QStringLiteral("Temperatures shift with the rate. Marked when it differs from the mean of the segment by more than %1 %.").arg(100 * kRateTolerance),
             {c("Event"), c("Segment"), n("Mean (K/min)"), n("At the event (K/min)")}, rows);
    }

    static QString said(const QStringList &did, const QStringList &not_, const QStringList &open) {
        QString t = QStringLiteral("Checked: %1.").arg(did.join(QStringLiteral(", ")));
        if (!not_.isEmpty()) t += QStringLiteral(" Not checked: %1.").arg(not_.join(QStringLiteral(", ")));
        if (!open.isEmpty()) t += QStringLiteral(" Not stated: %1.").arg(open.join(QStringLiteral(", ")));
        return t;
    }
    static Cell c(const char *t) { return Cell{QString::fromUtf8(t), Level::Ok, false}; }
    static Cell n(const char *t) { return Cell{QString::fromUtf8(t), Level::Ok, true}; }
    static Cell c(const QString &t, Level l = Level::Ok) { return Cell{t, l, false}; }
    static Cell n(const QString &t, Level l = Level::Ok) { return Cell{t, l, true}; }
};
}  // namespace

Assessment assess(const Run &run, const TgaResult &tga, const QVector<DscPeak> &peaks, const QVector<GlassTransition> &glass,
                  const Findings &fs, const TgaSettings &ts, const DscSettings &ds) {
    Builder b{run, fs, {}};
    if (blocks(fs)) {   // no number is shown: each answer says why
        const auto stop = std::find_if(fs.begin(), fs.end(), [](const Finding &x) { return x.level == Finding::Stop; });
        for (const bool dsc : {false, true}) {
            if (!(dsc ? run.hasHeatFlow() : run.hasMass())) continue;
            for (const QString &name : {dsc ? QStringLiteral("Heat") : QStringLiteral("Mass losses"), QStringLiteral("Temperatures")})
                b.a.answers << Answer{dsc, name, Level::No, stop->text + QStringLiteral(" No numbers are shown."), stop->advice};
        }
        QVector<QVector<Cell>> rows;
        for (const Finding &x : fs)
            if (x.level == Finding::Stop) rows << QVector<Cell>{{x.text, Level::No}, {x.advice}};
        b.part(QStringLiteral("Why there is no result"), QString(), {{QStringLiteral("What")}, {QStringLiteral("What to do")}}, rows);
    } else {
        if (run.hasMass() && tga.ok) b.tga(tga, ts);
        if (run.hasHeatFlow()) b.dsc(peaks, glass, ds);
    }
    // what applies to the run as a whole; its effect on this run's numbers is judged above
    QVector<QVector<Cell>> rows, notes;
    for (const Finding &x : fs)
        for (const char *topic : {"mass", "time", "rate", "atmosphere", "blank", "sign", "unit"})
            if (x.topic == QLatin1String(topic)) rows << QVector<Cell>{{x.text}, {x.advice}};
    b.part(QStringLiteral("The run as a whole"), QStringLiteral("Where this changes a number of this run, the number is marked."),
           {{QStringLiteral("What")}, {QStringLiteral("What to do")}}, rows);
    for (const QString &x : run.notes) notes << QVector<Cell>{{x}};
    b.part(QStringLiteral("Reader notes"), QString(), {{QStringLiteral("From the file")}}, notes);
    return b.a;
}

QString answersText(const Assessment &a) {
    QString o;
    for (const bool dsc : {false, true}) {
        bool any = false;
        for (const Answer &x : a.answers) {
            if (x.dsc != dsc) continue;
            any = true;
            o += QStringLiteral("%1, %2: %3. ").arg(dsc ? QStringLiteral("DSC") : QStringLiteral("TGA"), x.name.toLower(), answerWords(x.level)) + x.text + QLatin1Char('\n');
            if (!x.todo.isEmpty()) o += QStringLiteral("  What to do: ") + x.todo + QLatin1Char('\n');
        }
        const QString checked = dsc ? a.checkedDsc : a.checkedTga;
        if (any && !checked.isEmpty()) o += QStringLiteral("  ") + checked + QLatin1Char('\n');
    }
    return o;
}

QString detailsText(const Assessment &a) {
    QString o;
    int k = 0;
    for (const Part &p : a.details) {
        o += QStringLiteral("\n%1  ").arg(++k) + p.title + QLatin1Char('\n') + (p.intro.isEmpty() ? QString() : p.intro + QLatin1Char('\n'));
        auto line = [&o](const QVector<Cell> &r) {
            QStringList w;
            for (const Cell &q : r) w << q.text;
            o += w.join(QLatin1Char('\t')) + QLatin1Char('\n');
        };
        line(p.heads);
        for (const auto &r : p.rows) line(r);
    }
    return o;
}

QJsonObject toJson(const Assessment &a) {
    static const char *rows[] = {"step", "residue", "hold", "peak", "glassTransition"};
    static const std::array<QPair<int, const char *>, 5> kinds{{{Mark::Loss, "massLoss"}, {Mark::Residue, "residue"}, {Mark::Temps, "temperatures"}, {Mark::Heat, "heat"}, {Mark::Direction, "direction"}}};
    QJsonArray answers, marks;
    for (const Answer &x : a.answers)
        answers.append(QJsonObject{{"analysis", x.dsc ? "DSC" : "TGA"}, {"name", x.name}, {"answer", answerWords(x.level)}, {"text", x.text}, {"todo", x.todo}});
    for (const Mark &m : a.marks) {
        QJsonArray what;
        for (const auto &k : kinds) if (m.what & k.first) what.append(QLatin1String(k.second));
        marks.append(QJsonObject{{"at", rows[m.row]}, {"index", m.index + 1}, {"concerns", what}, {"text", markText(m)}, {"topic", m.topic}});
    }
    return QJsonObject{{"answers", answers}, {"marks", marks}, {"checked", QJsonObject{{"TGA", a.checkedTga}, {"DSC", a.checkedDsc}}}};
}

}  // namespace thermal
