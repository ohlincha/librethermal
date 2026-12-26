#include "core/checks.h"
#include "core/numeric.h"

#include <algorithm>

namespace thermal {

bool blocks(const Findings &f) {
    return std::any_of(f.begin(), f.end(), [](const Finding &x) { return x.level == Finding::Stop; });
}

QString levelName(Finding::Level l) {
    switch (l) {
    case Finding::Note: return QStringLiteral("Note");
    case Finding::Warning: return QStringLiteral("Warning");
    case Finding::Stop: return QStringLiteral("Not reportable");
    }
    return {};
}

namespace {
Finding make(const char *topic, Finding::Level l, const QString &t, const QString &a = {}) { return Finding{l, t, a, QLatin1String(topic)}; }
QString deg(double t) { return QStringLiteral("%1 °C").arg(t, 0, 'f', 0); }
}  // namespace

QVector<double> localRates(const Run &run, int k) {
    QVector<double> out;
    if (!run.hasTime() || k < 0 || k >= run.segments.size()) return out;
    const Segment &g = run.segments[k];
    const int n = g.end - g.begin;
    if (g.type == SegmentType::Isothermal || n < 20 || !(std::abs(g.rate) > 0)) return out;
    QVector<double> tm(run.time);
    for (double &t : tm) t /= 60;
    out.fill(NAN, n);
    const double dt = (run.time[g.end - 1] - run.time[g.begin]) / (n - 1);
    const int half = std::clamp(int(30 / std::max(dt, 1e-9)), 2, n / 4);
    for (int i = g.begin + half; i < g.end - half; ++i) {
        const Line l = fitLine(tm, run.temp, i - half, i + half + 1);
        if (l.valid()) out[i - g.begin] = l.b;
    }
    return out;
}

Findings checkRun(const Run &run, double minSampleMg) {
    Findings out;
    if (!(run.sampleMass > 0))
        out << make("mass", Finding::Note, QStringLiteral("Sample mass not known."),
                    QStringLiteral("Enter it: enthalpies in J/g and the sample-mass check need it."));
    else if (run.sampleMass < minSampleMg)
        out << make("mass", Finding::Warning,
                    QStringLiteral("Sample mass %1 mg is below %2 mg: small steps and peaks come close to the noise.")
                        .arg(run.sampleMass, 0, 'g', 3).arg(minSampleMg, 0, 'g', 3),
                    QStringLiteral("Use more sample if the material allows, and repeat the run to see the scatter."));

    // TGA steps are looked for on heating; a DSC run may be a cooling scan alone (crystallisation)
    const bool scan = std::any_of(run.segments.begin(), run.segments.end(), [](const Segment &g) { return g.type != SegmentType::Isothermal; });
    if (run.hasMass() && mainHeating(run) < 0)
        out << make("segment", Finding::Stop, QStringLiteral("The run has no heating segment."),
                    QStringLiteral("Open a run with a heating ramp; check that the temperature column is the sample temperature."));
    else if (!run.hasMass() && !scan)
        out << make("segment", Finding::Stop, QStringLiteral("The run has no heating or cooling segment."),
                    QStringLiteral("Open a run with a temperature scan; check that the temperature column is the sample temperature."));

    if (!run.hasTime()) {
        out << make("time", Finding::Note, QStringLiteral("No time column: the heating rate is unknown."),
                    QStringLiteral("Export the time too; enthalpies and ΔCp need it."));
    } else {
        for (int k = 0; k < run.segments.size(); ++k) {
            const Segment &g = run.segments[k];
            int off = 0, counted = 0;
            for (double b : localRates(run, k)) {
                if (!std::isfinite(b)) continue;
                ++counted;
                if (std::abs(b - g.rate) > kRateTolerance * std::abs(g.rate)) ++off;
            }
            if (counted > 0 && off > 0.05 * counted)
                out << make("rate", Finding::Warning,
                            QStringLiteral("Heating rate not constant in segment %1 (%2, mean %3 K/min): %4 % of the points differ by more than %5 %.")
                                .arg(k + 1).arg(segmentTypeName(g.type)).arg(g.rate, 0, 'f', 1)
                                .arg(100.0 * off / counted, 0, 'f', 0).arg(kRateTolerance * 100, 0, 'f', 0),
                            QStringLiteral("Check the programme and the furnace control; onsets and DTG peaks shift with the rate."));
        }
    }
    if (run.hasMass()) {
        for (int k = 0; k < run.segments.size(); ++k) {
            const Segment &g = run.segments[k];
            if (g.type == SegmentType::Heating && g.atmosphere == Atmosphere::Unknown) {
                out << make("atmosphere", Finding::Note, QStringLiteral("Atmosphere not stated for segment %1.").arg(k + 1),
                            QStringLiteral("Enter it: a step's meaning depends on it (carbon burns only in air)."));
                break;
            }
        }
    }
    return out;
}

Findings checkTga(const Run &run, const TgaResult &r, const TgaSettings &s) {
    Findings out;
    if (!r.ok) {
        out << make("result", Finding::Stop, r.error, QStringLiteral("Open a TGA run with a mass column and a heating segment."));
        return out;
    }
    const QString blankAdvice = QStringLiteral("Run a blank crucible with the same programme and subtract it.");
    if (run.blankCorrected == Stated::Unknown)
        out << make("blank", Finding::Warning, QStringLiteral("No blank (buoyancy) correction stated."), blankAdvice + QStringLiteral(" Then set Blank subtracted."));
    else if (run.blankCorrected == Stated::No)
        out << make("blank", Finding::Warning, QStringLiteral("No blank (buoyancy) correction applied: apparent mass changes of the crucible are in the result."),
                    blankAdvice);
    if (std::abs(r.driftPct) > s.driftLimitPct)
        out << make("drift", Finding::Warning,
                    QStringLiteral("Mass changes by %1 % from %2 to %3, before the first step: drift or buoyancy.")
                        .arg(r.driftPct, 0, 'f', 2).arg(deg(r.driftFromT), deg(r.driftToT)),
                    QStringLiteral("Subtract a blank run, and let the balance settle under the purge gas before heating."));
    if (r.steps.isEmpty())
        out << make("nosteps", Finding::Note, QStringLiteral("No mass-loss step above %1 %.").arg(s.minStepPct, 0, 'g', 2),
                    QStringLiteral("Lower the smallest step, or check that the sample decomposes in this range."));
    for (int k = 0; k < r.steps.size(); ++k) {
        const Step &st = r.steps[k];
        if (st.overlapsPrevious && k > 0)
            out << make("overlap", Finding::Warning,
                        QStringLiteral("Steps %1 and %2 overlap (DTG does not return to its low level between them): the mass loss is split at the DTG minimum, %3.")
                            .arg(k).arg(k + 1).arg(deg(st.fromT)),
                        QStringLiteral("Use a slower heating rate or a smaller sample to separate them, or report the combined loss."));
        if (st.peakToNoise < kMinPeakToNoise)
            out << make("noise", Finding::Warning,
                        QStringLiteral("Step %1 (%2): its DTG peak is only %3 times the DTG noise; it may be noise.")
                            .arg(k + 1).arg(deg(st.peakT)).arg(st.peakToNoise, 0, 'f', 1),
                        QStringLiteral("Use a wider DTG window, more sample, or repeat the run."));
    }
    const QString reference = s.refAtTemperature ? QStringLiteral("the mass at %1").arg(deg(s.refTemp)) : QStringLiteral("the initial mass");
    const double refMg = run.massPercent ? run.sampleMass * r.refMass / 100 : r.refMass;
    for (const HoldLoss &h : r.holds) {
        if (std::abs(h.earlyPct) >= kEarlyLossPct && h.segment == r.segment + 1)
            out << make("early", Finding::Note,
                        QStringLiteral("The hold at %1 begins in the last points of the ramp: the residue at the end of the ramp is already %2 % (of %3) %4 for that reason.")
                            .arg(deg(h.temp)).arg(std::abs(h.earlyPct), 0, 'f', 2).arg(reference, h.earlyPct > 0 ? QStringLiteral("lower") : QStringLiteral("higher")),
                        QStringLiteral("Use the loss and the residue of the hold; their sum is the residue before the hold."));
        if (!h.gasToAir) continue;
        const QString lost = QStringLiteral("Loss after the change to air at %1 (%2 % of %3)").arg(deg(h.temp)).arg(h.lossPct, 0, 'f', 2).arg(reference);
        if (refMg > 0 ? h.lossPct / 100 * refMg < kGasChangeMg : h.lossPct < kGasChangePct)
            out << make("gas", Finding::Note, lost + QStringLiteral(": too small to be read as carbon; the change of gas alone can shift the balance reading."),
                        QStringLiteral("Subtract a blank run with the same gas change, or use more sample."));
        else
            out << make("carbon", Finding::Note,
                        lost + (h.temp < kOrganicsGoneC ? QStringLiteral(": carbon or organic matter") : QStringLiteral(": mostly carbon")) +
                            QStringLiteral(" left after the inert ramp. The residue (%1 % of %2) is ash or oxide if the mass is constant at the end of the hold.").arg(h.residuePct, 0, 'f', 2).arg(reference),
                        QStringLiteral("Metals or metal compounds that gain mass on oxidation make the carbon too low; a compound still decomposing at the end of the ramp makes it too high."));
    }
    return out;
}

Findings checkDsc(const Run &run, const QVector<DscPeak> &peaks, const QVector<GlassTransition> &glass, const DscSettings &s) {
    Findings out;
    if (!run.hasHeatFlow()) return out;
    if (run.exoUp == Stated::Unknown)
        out << make("sign", Finding::Note, QStringLiteral("The file does not state the sign convention; exo %1 is used.").arg(s.exoUp ? "up" : "down"),
                    QStringLiteral("Check it on a melting peak (endothermic) and switch Exo up / Exo down if needed."));
    else if ((run.exoUp == Stated::Yes) != s.exoUp)
        out << make("sign", Finding::Warning,
                    QStringLiteral("The file says exo %1, but exo %2 is used: endothermic and exothermic are swapped.")
                        .arg(run.exoUp == Stated::Yes ? "up" : "down", s.exoUp ? "up" : "down"),
                    QStringLiteral("Use the file's convention unless you know it is wrong."));
    if (!run.heatFlowUnknownUnit.isEmpty())
        out << make("unit", Finding::Warning, QStringLiteral("Heat flow unit \"%1\" not known: temperatures only, no enthalpy.").arg(run.heatFlowUnknownUnit),
                    QStringLiteral("Export the heat flow in mW, W, mW/mg, mW/g or W/g."));
    else if (run.heatFlowArbitrary)
        out << make("unit", Finding::Note, QStringLiteral("The heat flow is not calibrated (µV or no unit): temperatures only, no enthalpy."),
                    QStringLiteral("Export the calibrated heat flow (mW or W/g)."));
    for (const DscPeak &p : peaks) {
        const QString where = QStringLiteral("%1–%2").arg(p.window.from, 0, 'f', 0).arg(deg(p.window.to));
        if (!p.ok) out << make("peak", Finding::Stop, QStringLiteral("Peak %1: %2").arg(where, p.error), QStringLiteral("Choose a wider window."));
        else if (!p.error.isEmpty()) out << make("peak", Finding::Note, QStringLiteral("Peak %1: %2").arg(where, p.error));
        if (p.ok && p.tangentLeftOut)
            out << make("peak", Finding::Note, QStringLiteral("Peak %1: no straight baseline beside it, for example because of another peak.").arg(where),
                        QStringLiteral("Compare its enthalpy with the linear baseline."));
        if (p.ok && p.overlapping)
            out << make("peak", Finding::Note, QStringLiteral("Peak %1: two or more overlapping peaks. The onset is that of the first, the endset that of the last, the enthalpy that of all.").arg(where),
                        QStringLiteral("For each peak alone, choose a window of its own."));
    }
    for (const GlassTransition &g : glass) {
        const QString where = QStringLiteral("%1–%2").arg(g.window.from, 0, 'f', 0).arg(deg(g.window.to));
        if (!g.ok) out << make("glass", Finding::Warning, QStringLiteral("Glass transition %1: %2").arg(where, g.error),
                               QStringLiteral("Choose a window with straight parts before and after the step."));
        else if (!g.error.isEmpty()) out << make("glass", Finding::Note, QStringLiteral("Glass transition %1: %2").arg(where, g.error));
    }
    return out;
}

}  // namespace thermal
