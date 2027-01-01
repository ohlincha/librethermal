#include "core/assess.h"
#include "core/numeric.h"

#include <QJsonArray>
#include <algorithm>
#include <array>
#include <tuple>

namespace thermal {

QString answerWords(Level l) {
    return l == Level::No ? QStringLiteral("Do not report") : l == Level::Check ? QStringLiteral("Check first") : QStringLiteral("Can be reported");
}

double blankShiftMg(double fromC, double toC) {
    return kDisplacedCm3 * kGasMgPerCm3 * 293.15 * (1 / (fromC + 273.15) - 1 / (toC + 273.15));
}

QString rowText(const QVector<const Mark *> &marks) {
    QStringList w;
    for (const Mark *m : marks) w << m->text;
    return w.join(QStringLiteral(". ")) + (w.size() > 1 ? QStringLiteral(".") : QString());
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

// what one cause does to an answer, what repairs it, and its largest effect as a share of a number (1: it may be nothing at all)
struct Cause { double effect; QString text, todo; };
// the answer tells the cause with the largest effect; the others stand at their rows and in Details
void fill(Answer *a, const QVector<Cause> &causes) {
    if (causes.isEmpty()) return;
    const Cause &x = *std::max_element(causes.begin(), causes.end(), [](const Cause &p, const Cause &q) { return p.effect < q.effect; });
    a->level = std::max(a->level, Level::Check);
    a->text = x.text, a->todo = x.todo;
}
double share(double part, double whole) { return whole == 0 ? INFINITY : std::abs(part / whole); }
constexpr double kUnknownEffect = 0.5;   // a loss cut off by the start, steps that run into each other: large, not known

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

    void mark(Mark::Row row, int k, int what, Level l, double effect, const char *topic, const QString &text) {
        Mark m;
        m.row = row, m.index = k, m.what = what, m.level = what ? l : Level::Ok, m.effect = effect, m.topic = QLatin1String(topic), m.text = text;
        a.marks << m;
    }
    // each number carries one mark, that of the largest effect (as in the answers); all are in Details
    void settle() {
        std::stable_sort(a.marks.begin(), a.marks.end(), [](const Mark &x, const Mark &y) {
            return std::tuple(x.row, x.index, -int(x.level), -x.effect) < std::tuple(y.row, y.index, -int(y.level), -y.effect);
        });
        QVector<Mark> keep;
        for (Mark m : a.marks) {
            int have = 0;
            for (const Mark &q : keep) if (q.row == m.row && q.index == m.index) have |= q.what;
            if (m.what && !(m.what & ~have)) continue;
            m.what &= ~have;
            keep << m;
        }
        a.marks = keep;
    }
    void part(const QString &title, const QString &intro, const QVector<Cell> &heads, const QVector<QVector<Cell>> &rows) {
        if (!rows.isEmpty()) a.details << Part{title, intro, heads, rows};
    }

    void tga(const TgaResult &r, const TgaSettings &st) {
        Answer loss{false, QStringLiteral("Mass losses"), Level::Ok, {}, {}}, temps{false, QStringLiteral("Temperatures"), Level::Ok, {}, {}};
        const Segment &g = run.segments[r.segment];
        const int count = r.steps.size();
        const QString ref = st.basisName();
        QVector<Cause> lossWhy, tempWhy;

        // a step whose DTG peak lies in the first half window of the ramp began before it
        for (int k = 0; k < count; ++k) {
            const Step &s = r.steps[k];
            if (s.peak - g.begin > r.window / 2) continue;
            mark(Mark::Step, k, Mark::Temps, Level::No, 1, "start", QStringLiteral("Do not use the temperatures: began before the ramp"));
            mark(Mark::Step, k, Mark::Loss, Level::Check, kUnknownEffect, "start", QStringLiteral("Loss: at least %1 %").arg(f(s.lossPct, 2)));
            const QString todo = QStringLiteral("Start the run at a lower temperature.");
            lossWhy << Cause{kUnknownEffect, QStringLiteral("Step %1 began before the ramp, so its loss is at least %2 % of %3.").arg(k + 1).arg(f(s.lossPct, 2), ref), todo};
            tempWhy << Cause{INFINITY, QStringLiteral("Step %1 began before the ramp, so its temperatures are only those of the start.").arg(k + 1), todo};
        }

        // overlap: between the two steps the mass keeps falling at the DTG minimum; that part can belong to either
        QVector<QVector<Cell>> overlapRows;
        QVector<int> hit;      // steps whose loss it changes, in the group of overlapping steps first ... k
        QVector<std::pair<bool, bool>> under(r.steps.size());   // onset, endset hidden under the neighbour
        int first = -1;
        QVector<double> effect(r.steps.size(), 0.0);   // of the overlap on each step
        for (int k = 1; k <= count; ++k) {
            if (k < count && r.steps[k].overlapsPrevious) {
                const Step &p = r.steps[k - 1], &s = r.steps[k];
                const bool crossed = !(s.onset > p.endset);
                const double between = crossed ? NAN : std::abs(r.dtg[s.edgeFrom]) * (s.onset - p.endset);
                bool pair = false;
                for (int j : {k - 1, k})
                    if (!std::isfinite(between) || matters(between, r.steps[j].lossPct)) {
                        pair = true;
                        effect[j] = std::max(effect[j], std::isfinite(between) ? share(between, r.steps[j].lossPct) : kUnknownEffect);
                        if (!hit.contains(j)) hit << j;
                    }
                if (pair && first < 0) first = k - 1;
                if (crossed) {
                    under[k - 1].second = under[k].first = true;
                    tempWhy << Cause{kUnknownEffect, QStringLiteral("Steps %1 and %2 run into each other, so the endset of step %1 and the onset of step %2 are uncertain.").arg(k).arg(k + 1),
                                     QStringLiteral("Use only their DTG peaks.")};
                }
                overlapRows << QVector<Cell>{c(QStringLiteral("%1 and %2").arg(k).arg(k + 1)), n(f(s.lossFromT, 0)), n(crossed ? QStringLiteral("not separate") : f(between, 2), pair ? Level::Check : Level::Ok),
                                             n(f(p.lossPct, 2)), n(f(s.lossPct, 2)), n(f(p.lossPct + s.lossPct, 2))};
                if (pair) continue;
            }
            if (first < 0) continue;   // the group ends before step k
            const int last = k - 1;
            double sum = 0;
            for (int j = first; j <= last; ++j) sum += r.steps[j].lossPct;
            const QString both = f(sum, 2), names = last == first + 1 ? QStringLiteral("steps %1 and %2").arg(first + 1).arg(last + 1) : QStringLiteral("steps %1 to %2").arg(first + 1).arg(last + 1);
            for (int j : hit)
                mark(Mark::Step, j, Mark::Loss, Level::Check, effect[j], "overlap",
                     last == first + 1 ? QStringLiteral("Overlaps step %1, together %2 %").arg(j == first ? last + 1 : first + 1).arg(both)
                                       : upper(names) + QStringLiteral(" overlap, together %1 %").arg(both));
            lossWhy << Cause{*std::max_element(effect.begin() + first, effect.begin() + last + 1), upper(names) + QStringLiteral(" overlap, so the loss of %1 is uncertain.").arg( hit.size() == last - first + 1 ? QStringLiteral("each") : numbered("step", hit)),
                             QStringLiteral("Report %1 together: %2 % of %3.").arg(names, both, ref)};
            hit.clear(), first = -1;
        }

        for (int k = 0; k < count; ++k) {
            const auto [onset, endset] = under[k];
            if (!onset && !endset) continue;
            mark(Mark::Step, k, Mark::Temps, Level::Check, kUnknownEffect, "overlap",
                 onset && endset ? QStringLiteral("Onset and endset hidden under steps %1 and %2").arg(k).arg(k + 2)
                 : onset ? QStringLiteral("Onset hidden under step %1").arg(k) : QStringLiteral("Endset hidden under step %1").arg(k + 2));
        }

        // what the step hides, and what leaves at low temperature
        for (int k = 0; k < count; ++k) {
            const Step &s = r.steps[k];
            QStringList at;
            for (const Step::Inner &v : s.inner) at << QStringLiteral("%1 at %2 °C").arg(v.shoulder ? QStringLiteral("shoulder") : QStringLiteral("peak"), f(v.T, 0));
            if (!at.isEmpty()) mark(Mark::Step, k, 0, Level::Ok, 0, "inner", QStringLiteral("More than one process: also a %1").arg(at.join(QStringLiteral(", a "))));
            if (s.peakT < 200 && s.edgeToT < 260 && k == 0)
                mark(Mark::Step, k, 0, Level::Ok, 0, "volatile", s.peakT > 125 ? QStringLiteral("Volatile (solvent or crystal water?), not surface moisture") : QStringLiteral("Volatile (moisture or solvent?)"));
        }

        // DTG peak against the noise
        QVector<int> weak;
        for (int k = 0; k < count; ++k)
            if (r.steps[k].peakToNoise < kMinPeakToNoise) {
                weak << k;
                mark(Mark::Step, k, Mark::Loss | Mark::Temps, Level::Check, 1, "noise", QStringLiteral("May be noise: DTG peak only %1 × the noise").arg(f(r.steps[k].peakToNoise, 1)));
            }
        if (!weak.isEmpty()) {
            const Cause w{1, upper(numbered("step", weak)) + QStringLiteral(" may be noise."), QStringLiteral("Repeat the run with more sample.")};
            lossWhy << w;
            tempWhy << w;
        }

        // the effect of a missing blank, for each number of this run
        const double refMg = run.massPercent ? run.sampleMass * r.refMass / 100 : r.refMass;
        const bool blankOpen = run.blankCorrected != Stated::Yes, blankKnown = refMg > 0;
        QVector<QVector<Cell>> blankRows;
        if (blankOpen && blankKnown) {
            struct Hits { QStringList names; double most = 0, effect = 0; } losses, residues;
            auto test = [&](Mark::Row row, int k, int what, const QString &name, double value, double from, double to) {
                const double shift = std::abs(blankShiftMg(from, to)) / refMg * 100;
                const bool hit = matters(shift, value);
                blankRows << QVector<Cell>{c(upper(name)), n(f(value, 2)), n(QStringLiteral("%1").arg(f(shift, 2)), hit ? Level::Check : Level::Ok)};
                if (!hit) return;
                Hits &h = what == Mark::Loss ? losses : residues;
                h.names << name, h.most = std::max(h.most, shift), h.effect = std::max(h.effect, share(shift, value));
                const QString number = what == Mark::Loss ? QStringLiteral("Loss") : QStringLiteral("Residue");
                mark(row, k, what, Level::Check, share(shift, value), "blank",
                     shift > std::abs(value) ? number + QStringLiteral(" below its uncertainty (%1 % of %2)").arg(f(shift, 1), ref) : number + QStringLiteral(" ± %1 % of %2 without a blank").arg(f(shift, 1), ref));
            };
            for (int k = 0; k < count; ++k) test(Mark::Step, k, Mark::Loss, QStringLiteral("the loss of step %1").arg(k + 1), r.steps[k].lossPct, r.steps[k].lossFromT, r.steps[k].lossToT);
            for (int k = 0; k < count; ++k) test(Mark::Step, k, Mark::Residue, QStringLiteral("the residue after step %1").arg(k + 1), r.steps[k].residuePct, r.refT, r.steps[k].lossToT);
            const int ofSteps = residues.names.size();
            test(Mark::RampResidue, 0, Mark::Residue, r.holds.isEmpty() ? QStringLiteral("the residue") : QStringLiteral("the residue of the ramp"), r.residuePct, r.refT, run.temp[g.end - 1]);
            for (int k = 0; k < r.holds.size(); ++k)
                test(Mark::Hold, k, Mark::Residue, QStringLiteral("the residue after the hold at %1 °C").arg(f(r.holds[k].temp, 0)), r.holds[k].residuePct, r.refT, r.holds[k].temp);
            if (residues.names.size() - ofSteps == 1 + r.holds.size()) residues.names = QStringList{r.holds.isEmpty() ? QStringLiteral("the residue") : QStringLiteral("the residues")};
            else if (residues.names.size() > 1) residues.names = QStringList{QStringLiteral("the small residues")};
            for (const Hits *h : {&residues, &losses})
                if (!h->names.isEmpty())
                    lossWhy << Cause{h->effect, QStringLiteral("Without a blank run, %1 %2 uncertain by about %3 % of %4.")
                                                    .arg(andList(h->names), h->names.size() > 1 || h->names[0].endsWith(QLatin1Char('s')) ? QStringLiteral("are") : QStringLiteral("is"), f(h->most, 1), ref),
                                     QStringLiteral("Subtract a blank run.")};
        }

        // drift before the first step
        QVector<QVector<Cell>> startRows;
        if (find(fs, "drift")) {
            const QString size = f(std::abs(r.driftPct), 2), span = QStringLiteral("%1–%2 °C").arg(f(r.driftFromT, 0), f(r.driftToT, 0));
            const QString way = r.driftPct < 0 ? QStringLiteral("lost") : QStringLiteral("gained");
            QStringList of;
            double effect = 0;
            if (count > 0 && matters(r.driftPct, r.steps[0].lossPct)) {
                of << QStringLiteral("its loss");
                effect = share(r.driftPct, r.steps[0].lossPct);
                mark(Mark::Step, 0, Mark::Loss, Level::Check, effect, "drift", QStringLiteral("Loss uncertain: %1 % %2 just before").arg(size, way));
            }
            for (int k = 0; k < count; ++k)
                if (matters(r.driftPct, r.steps[k].residuePct)) {
                    effect = std::max(effect, share(r.driftPct, r.steps[k].residuePct));
                    if (!matters(r.driftPct, r.residuePct)) of << QStringLiteral("the residue after step %1").arg(k + 1);
                    mark(Mark::Step, k, Mark::Residue, Level::Check, share(r.driftPct, r.steps[k].residuePct), "drift", QStringLiteral("Residue uncertain: %1 % %2 at the start").arg(size, way));
                }
            if (matters(r.driftPct, r.residuePct)) {
                of << QStringLiteral("the residue");
                mark(Mark::RampResidue, 0, Mark::Residue, Level::Check, share(r.driftPct, r.residuePct), "drift", QStringLiteral("Residue uncertain: %1 % %2 at the start").arg(size, way));
                effect = std::max(effect, share(r.driftPct, r.residuePct));
            }
            if (!of.isEmpty())
                lossWhy << Cause{effect, QStringLiteral("%1 % of %2 was %3 before %4, so %5 may be off by as much.").arg(size, ref, way, count > 0 ? QStringLiteral("step 1") : QStringLiteral("the end"), andList(of)),
                                 QStringLiteral("Let the balance settle before heating.")};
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
                    const QString size = f(std::abs(h.earlyPct), 2);
                    const double effect = share(h.earlyPct, r.residuePct);
                    mark(Mark::RampResidue, 0, Mark::Residue, Level::Check, effect, "early", QStringLiteral("Residue %1 % too %2: the hold began early").arg(size, way));
                    lossWhy << Cause{effect, QStringLiteral("The hold began before the ramp ended, so the residue of the ramp is too %1 by %2 % of %3.").arg(way, size, ref),
                                     QStringLiteral("Use %1 % for it.").arg(f(h.lossPct + h.residuePct, 2))};
                }
            }
            if (!h.gasToAir) continue;
            const Finding *small = find(fs, "gas");
            const bool tooSmall = small && (refMg > 0 ? h.lossPct / 100 * refMg < kGasChangeMg : h.lossPct < kGasChangePct);
            if (tooSmall) {
                mark(Mark::Hold, k, Mark::Loss, Level::Check, 1, "gas", QStringLiteral("Too small to be read as C"));
                lossWhy << Cause{1, QStringLiteral("The loss in air at %1 °C is too small to be read as C.").arg(f(h.temp, 0)),
                                 blankOpen ? QStringLiteral("Subtract a blank run with the same gas change.") : QStringLiteral("Use more sample.")};
                holdRows << QVector<Cell>{c(name), c(QStringLiteral("%1 % lost after the change to air. The change of gas alone can shift the balance by as much.").arg(f(h.lossPct, 2)), Level::Check), c(small->advice)};
            } else {
                const QString what = h.temp < kOrganicsGoneC ? QStringLiteral("C or organic matter") : QStringLiteral("mostly C");
                mark(Mark::Hold, k, 0, Level::Ok, 0, "carbon", upper(what) + QStringLiteral(", burnt in air"));
                holdRows << QVector<Cell>{c(name), c(QStringLiteral("%1 % lost after the change to air: %2 left after the ramp. The rest (%3 %) is ash or oxide if the mass is constant at the end.").arg(f(h.lossPct, 2), what, f(h.residuePct, 2))),
                                          c(QStringLiteral("Metals that gain mass on oxidation make C too low; a sample still decomposing at the end of the ramp makes it too high."))};
            }
        }

        // the heating rate at each step
        const QVector<double> rates = localRates(run, r.segment);
        QVector<QVector<Cell>> stepRows;
        for (int k = 0; k < count; ++k) {
            const Step &s = r.steps[k];
            const double here = rateBetween(run, rates, r.segment, std::isfinite(s.onset) ? s.onset : s.edgeFromT, std::isfinite(s.endset) ? s.endset : s.edgeToT);
            const bool off = rateOff(here, g.rate);
            if (off) {
                mark(Mark::Step, k, Mark::Temps, Level::Check, share(here - g.rate, g.rate), "rate", QStringLiteral("Temperatures are for %1 K/min").arg(f(here, 1)));
                tempWhy << Cause{share(here - g.rate, g.rate), QStringLiteral("The heating rate at step %1 was %2 K/min, not %3.").arg(k + 1).arg(f(here, 1), f(g.rate, 1)), QStringLiteral("Give this rate with its temperatures.")};
            }
            stepRows << QVector<Cell>{c(QString::number(k + 1)), n(f(s.peakToNoise, 0), s.peakToNoise < kMinPeakToNoise ? Level::Check : Level::Ok), n(f(here, 1), off ? Level::Check : Level::Ok)};
        }

        // the answers
        loss.text = count == 0 ? QStringLiteral("No mass-loss step above %1 % of %2.").arg(QString::number(st.minStepPct, 'g', 2), ref)
                               : QStringLiteral("%1 mass loss%2 and the residue, in % of %3.").arg(count).arg(count > 1 ? QStringLiteral("es") : QString(), ref);
        fill(&loss, lossWhy);
        a.answers << loss;
        if (count > 0) {
            temps.text = QStringLiteral("Extrapolated onset, DTG peak and extrapolated endset of %1 step%2").arg(count).arg(count > 1 ? QStringLiteral("s") : QString())
                         + (std::isfinite(g.rate) && run.hasTime() ? QStringLiteral(" at %1 K/min.").arg(f(g.rate, 1)) : QStringLiteral("; the heating rate is not known."));
            fill(&temps, tempWhy);
            const bool none = std::all_of(r.steps.begin(), r.steps.end(), [&, k = 0](const Step &) mutable {
                const int i = k++;
                return std::any_of(a.marks.begin(), a.marks.end(), [i](const Mark &m) { return m.row == Mark::Step && m.index == i && (m.what & Mark::Temps) && m.level == Level::No; });
            });
            if (none) temps.level = Level::No;
            a.answers << temps;
        }
        QStringList did{QStringLiteral("DTG noise"), QStringLiteral("overlap of steps"), QStringLiteral("drift before the first step")}, not_, open;
        (run.hasTime() ? did : not_) << QStringLiteral("heating rate");
        if (blankOpen) (blankKnown ? did : not_) << QStringLiteral("effect of a blank");
        if (run.blankCorrected == Stated::Unknown) open << QStringLiteral("blank subtraction");
        if (find(fs, "atmosphere")) open << QStringLiteral("gas");
        a.checkedTga = said(did, not_, open);

        part(QStringLiteral("Steps"), QStringLiteral("A DTG peak below %1 × the noise may be noise. Temperatures shift with the heating rate (mean %2 K/min).").arg(kMinPeakToNoise).arg(f(g.rate, 1)),
             {c("Step"), n("DTG peak ÷ noise"), n("Heating rate at the step (K/min)")}, stepRows);
        part(QStringLiteral("Overlapping steps"), QStringLiteral("The loss is split at the DTG minimum. Between the two steps the mass keeps falling slowly (DTG at the minimum × the gap between them); that part can belong to either. Their sum is not affected."),
             {c("Steps"), n("Split at (°C)"), n("Slow loss between them (%)"), n("First (%)"), n("Second (%)"), n("Together (%)")}, overlapRows);
        part(QStringLiteral("Effect of a missing blank"),
             QStringLiteral("On heating, crucible and sample seem to gain mass because the gas around them gets lighter: about %1 mg over this ramp for a displaced volume of %2 cm³ in N2 or air (assumed; less in He, more in Ar). Marked from %3 % of the number on.")
                 .arg(f(blankShiftMg(g.tStart, g.tEnd), 2)).arg(kDisplacedCm3).arg(100 * kMatters),
             {c("Number"), n("Value (%)"), n("May be off by (%)")}, blankRows);
        part(QStringLiteral("Before the first step"), QStringLiteral("The mass should be constant here. Marked when it changes a number by %1 % or more of its value.").arg(100 * kMatters),
             {c("Range"), n("Change (%)"), c("May be")}, startRows);
        part(QStringLiteral("The hold after the ramp"), QString(), {c("Hold"), c("What it means"), c("Keep in mind")}, holdRows);
    }

    void dsc(const QVector<DscPeak> &peaks, const QVector<GlassTransition> &glass, const DscSettings &st) {
        Answer heat{true, QStringLiteral("Heat"), Level::Ok, {}, {}}, temps{true, QStringLiteral("Temperatures"), Level::Ok, {}, {}};
        const QString exo = st.exoUp ? QStringLiteral("up") : QStringLiteral("down");
        const int count = peaks.size();
        int found = 0;   // glass transitions; a window without one fails alone
        QVector<QVector<Cell>> failed;
        for (int k = 0; k < glass.size(); ++k) {
            if (glass[k].ok) { ++found; continue; }
            QString why = glass[k].error;
            if (why.endsWith(QLatin1Char('.'))) why.chop(1);
            mark(Mark::Glass, k, Mark::Temps | Mark::Heat, Level::No, 1, "glass", QStringLiteral("No result: ") + why.left(1).toLower() + why.mid(1));
            failed << QVector<Cell>{n(QStringLiteral("%1–%2").arg(f(glass[k].window.from, 0), f(glass[k].window.to, 0))), {glass[k].error, Level::No}, {QStringLiteral("Choose a window with straight parts before and after the step.")}};
        }
        const int events = count + found;
        part(QStringLiteral("Glass-transition windows without a result"), QString(), {n("Window (°C)"), c("Why"), c("What to do")}, failed);
        if (events == 0) {
            heat.text = QStringLiteral("No peak was found.");
            if (!failed.isEmpty()) {   // only windows without a result
                heat.level = temps.level = Level::No;
                heat.text = temps.text = QStringLiteral("The glass-transition window%1 gave no result.").arg(failed.size() > 1 ? QStringLiteral("s") : QString());
                heat.todo = temps.todo = QStringLiteral("Choose a window with straight parts before and after the step.");
            }
            a.answers << heat;
            if (!failed.isEmpty()) a.answers << temps;
            a.checkedDsc = said({QStringLiteral("peaks above the noise")}, {}, {});
            return;
        }
        bool any = false;
        int withCp = 0;
        for (const DscPeak &p : peaks) any |= std::isfinite(p.enthalpy);
        for (const GlassTransition &g : glass) withCp += g.ok && std::isfinite(g.deltaCp);
        any |= withCp > 0;
        const QString quantity = count == 0 ? QStringLiteral("ΔCp") : QStringLiteral("ΔH");
        const bool swapped = run.exoUp != Stated::Unknown && (run.exoUp == Stated::Yes) != st.exoUp;
        if (!any) {   // one cause for all peaks
            for (int k = 0; k < count && swapped; ++k) mark(Mark::Peak, k, Mark::Direction, Level::Check, 1, "sign", QStringLiteral("Type may be wrong: exo %1 is set, not as in the file").arg(exo));
            heat.level = Level::No;
            if (!run.heatFlowUnknownUnit.isEmpty())
                heat.text = QStringLiteral("No %1: the heat flow unit \"%2\" is not known.").arg(quantity, run.heatFlowUnknownUnit), heat.todo = QStringLiteral("Export the heat flow in mW or W/g.");
            else if (run.heatFlowArbitrary)
                heat.text = QStringLiteral("No %1: the heat flow is not calibrated.").arg(quantity), heat.todo = QStringLiteral("Export the calibrated heat flow.");
            else if (!run.hasTime())
                heat.text = QStringLiteral("No %1: the file has no time column.").arg(quantity), heat.todo = QStringLiteral("Export the time too.");
            else if (!(run.sampleMass > 0))
                heat.text = QStringLiteral("No %1 per gram: the sample mass is not known.").arg(quantity), heat.todo = QStringLiteral("Enter the sample mass.");
            else
                heat.text = QStringLiteral("No %1 could be calculated.").arg(quantity), heat.todo = QStringLiteral("Choose a wider window.");
        } else {
            QStringList what;
            if (count) what << QStringLiteral("ΔH of %1 peak%2").arg(count).arg(count > 1 ? QStringLiteral("s") : QString());
            if (withCp) what << QStringLiteral("ΔCp of %1 glass transition%2").arg(withCp).arg(withCp > 1 ? QStringLiteral("s") : QString());
            heat.text = andList(what) + QLatin1Char('.');
            if (run.exoUp == Stated::Unknown) heat.text += QStringLiteral(" The file does not say which way is exothermic; %1 is used.").arg(exo);
            QVector<Cause> why;
            if (swapped)
                why << Cause{1, QStringLiteral("The file says exo %1, but exo %2 is set: all signs are swapped.").arg(st.exoUp ? QStringLiteral("down") : QStringLiteral("up"), exo),
                             QStringLiteral("Set the exothermic direction to exo %1.").arg(st.exoUp ? QStringLiteral("down") : QStringLiteral("up"))};
            const double weighing = kWeighingMg / run.sampleMass;
            const bool light = weighing > kWeighingMatters - 1e-9;   // false when the mass is not known (heat flow in W/g)
            if (light)
                why << Cause{weighing, QStringLiteral("A weighing error of %1 mg changes every %2 by %3 %.").arg(kWeighingMg).arg(quantity, f(100 * weighing, 0)), QStringLiteral("Use more sample.")};
            for (int k = 0; k < count; ++k) {
                const DscPeak &p = peaks[k];
                const double doubt = heatDoubt(p);
                if (!std::isfinite(p.enthalpy) || doubt < kBaselineMatters) continue;
                const bool linear = st.baseline == BaselineKind::Linear;
                const QString says = std::max({p.edgeShare, p.endShare[0], p.endShare[1]}) < doubt ? QStringLiteral("ΔH depends on the baseline: %1 J/g with a %2 one").arg(f(p.otherEnthalpy, 1), baselineName(linear ? BaselineKind::Sigmoidal : BaselineKind::Linear))
                                                         : QStringLiteral("ΔH uncertain by about %1 %: no straight baseline beside the peak").arg(f(100 * doubt, 0));
                mark(Mark::Peak, k, Mark::Heat, Level::Check, doubt, "baseline", says);
                why << Cause{doubt, QStringLiteral("Peak %1: ").arg(k + 1) + says + QLatin1Char('.'), QStringLiteral("Choose a window whose ends lie on straight baseline.")};
            }
            for (int k = 0; k < glass.size(); ++k) {   // ΔCp is calculated with the mean rate of the segment
                const GlassTransition &gt = glass[k];
                if (!gt.ok) continue;
                if (!std::isfinite(gt.deltaCp)) { mark(Mark::Glass, k, Mark::Heat, Level::No, 1, "glass", QStringLiteral("No ΔCp: heating rate not known")); continue; }
                const double mean = run.segments[gt.window.segment].rate, here = rateBetween(run, localRates(run, gt.window.segment), gt.window.segment, gt.onset, gt.endset);
                if (swapped) mark(Mark::Glass, k, Mark::Heat, Level::Check, 1, "sign", QStringLiteral("Sign of ΔCp may be wrong"));
                if (!rateOff(here, mean)) continue;
                const double off = share(here - mean, mean);
                const QString by = QStringLiteral("%1 % too %2").arg(f(100 * off, 0), std::abs(here) > std::abs(mean) ? QStringLiteral("high") : QStringLiteral("low"));
                mark(Mark::Glass, k, Mark::Heat, Level::Check, off, "rate", QStringLiteral("ΔCp about ") + by);
                why << Cause{off, QStringLiteral("ΔCp is about %1, because it is calculated with the mean heating rate.").arg(by), QStringLiteral("Repeat the run at a constant rate.")};
            }
            fill(&heat, why);
            for (int k = 0; k < count; ++k) {
                if (swapped) mark(Mark::Peak, k, Mark::Heat | Mark::Direction, Level::Check, 1, "sign", QStringLiteral("Sign of ΔH and type may be wrong"));
                if (light) mark(Mark::Peak, k, Mark::Heat, Level::Check, weighing, "mass", QStringLiteral("ΔH ± %1 % of its value from weighing").arg(f(100 * weighing, 0)));
            }
            for (int k = 0; k < glass.size(); ++k)
                if (light && glass[k].ok) mark(Mark::Glass, k, Mark::Heat, Level::Check, weighing, "mass", QStringLiteral("ΔCp ± %1 % of its value from weighing").arg(f(100 * weighing, 0)));
        }

        for (int k = 0; k < count; ++k)   // true of the numbers as they stand: a remark
            if (peaks[k].overlapping) mark(Mark::Peak, k, 0, Level::Ok, 0, "overlap", QStringLiteral("Overlapping peaks: onset of the first, endset of the last, ΔH of all"));

        QVector<Cause> why;
        QVector<QVector<Cell>> rows;
        auto rate = [&](Mark::Row row, int k, const QString &name, int segment, double from, double to) {
            const double mean = run.segments[segment].rate, here = rateBetween(run, localRates(run, segment), segment, from, to);
            const bool bad = rateOff(here, mean);
            rows << QVector<Cell>{c(upper(name)), c(segmentTypeName(run.segments[segment].type)), n(f(mean, 1)), n(f(here, 1), bad ? Level::Check : Level::Ok)};
            if (!bad) return;
            mark(row, k, Mark::Temps, Level::Check, share(here - mean, mean), "rate", QStringLiteral("Temperatures are for %1 K/min").arg(f(here, 1)));
            why << Cause{share(here - mean, mean), QStringLiteral("The heating rate at %1 was %2 K/min, not %3.").arg(name, f(here, 1), f(mean, 1)), QStringLiteral("Give this rate with its temperatures.")};
        };
        for (int k = 0; k < count; ++k) rate(Mark::Peak, k, QStringLiteral("peak %1").arg(k + 1), peaks[k].window.segment, peaks[k].onset, peaks[k].endset);
        for (int k = 0; k < glass.size(); ++k)
            if (glass[k].ok) rate(Mark::Glass, k, glass.size() > 1 ? QStringLiteral("glass transition %1").arg(k + 1) : QStringLiteral("the glass transition"), glass[k].window.segment, glass[k].onset, glass[k].endset);
        temps.text = run.hasTime() ? QStringLiteral("Extrapolated onset and endset of %1 event%2, with the peak or midpoint.").arg(events).arg(events > 1 ? QStringLiteral("s") : QString())
                                   : QStringLiteral("Found, but the heating rate is not known.");
        fill(&temps, why);
        a.answers << heat << temps;
        QStringList did{QStringLiteral("exothermic direction"), QStringLiteral("heat-flow unit"), QStringLiteral("weighing error")}, not_, open;
        if (!(run.sampleMass > 0)) not_ << did.takeLast();
        (run.hasTime() ? did : not_) << QStringLiteral("heating rate");
        if (run.exoUp == Stated::Unknown) open << QStringLiteral("exothermic direction"), did.removeFirst();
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
                b.a.answers << Answer{dsc, name, Level::No, stop->text + QStringLiteral(" No numbers are shown."), stop->advice.section(QLatin1Char(';'), 0, 0) + (stop->advice.contains(QLatin1Char(';')) ? QStringLiteral(".") : QString())};
        }
        QVector<QVector<Cell>> rows;
        for (const Finding &x : fs)
            if (x.level == Finding::Stop) rows << QVector<Cell>{{x.text, Level::No}, {x.advice}};
        b.part(QStringLiteral("Why there is no result"), QString(), {{QStringLiteral("What")}, {QStringLiteral("What to do")}}, rows);
    } else {
        if (run.hasMass() && tga.ok) b.tga(tga, ts);
        if (run.hasHeatFlow()) b.dsc(peaks, glass, ds);
        b.settle();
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
        marks.append(QJsonObject{{"at", rows[m.row]}, {"index", m.index + 1}, {"concerns", what}, {"text", m.text}, {"topic", m.topic}});
    }
    return QJsonObject{{"answers", answers}, {"marks", marks}, {"checked", QJsonObject{{"TGA", a.checkedTga}, {"DSC", a.checkedDsc}}}};
}

}  // namespace thermal
