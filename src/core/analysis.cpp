#include "core/analysis.h"

#include <QTextStream>

namespace thermal {

Analysis analyse(const Run &run, Settings *s, bool followFile) {
    Analysis a;
    if (followFile && run.exoUp != Stated::Unknown) s->dsc.exoUp = run.exoUp == Stated::Yes;
    a.findings << checkRun(run, run.hasMass() ? s->tga.minSampleMg : s->dsc.minSampleMg);
    if (run.hasMass()) {
        a.tga = analyseTga(run, s->tga);
        a.findings << checkTga(run, a.tga, s->tga);
    }
    if (run.hasHeatFlow()) {
        if (s->autoPeaks) {
            s->peakWindows.clear();
            for (int k = 0; k < run.segments.size(); ++k) s->peakWindows << suggestPeaks(run, k);
        }
        for (const Window &w : s->peakWindows) a.peaks << analysePeak(run, w, s->dsc);
        // a signal that changes at the end of a window because the next peak begins there says nothing against the baseline
        for (DscPeak &p : a.peaks)
            for (const DscPeak &q : a.peaks) {
                if (!p.ok || !q.ok || p.window.segment != q.window.segment) continue;
                const auto beside = [&](int a, int b) { return b <= a || std::abs(run.temp[b] - run.temp[a]) <= 5; };   // the 5 K that are looked at
                if (q.ip > p.ip && beside(p.i1, q.i0)) p.endShare[1] = 0;
                if (q.ip < p.ip && beside(q.i1, p.i0)) p.endShare[0] = 0;
            }
        for (const Window &w : s->glassWindows) a.glass << analyseGlass(run, w, s->dsc);
        a.crystal = crystallinity(run, a.peaks, s->crystal);
        a.findings << checkDsc(run, a.peaks, a.glass, s->dsc);
    }
    // Stop findings first, then warnings, then notes
    std::stable_sort(a.findings.begin(), a.findings.end(), [](const Finding &x, const Finding &y) { return x.level > y.level; });
    a.assessment = assess(run, a.tga, a.peaks, a.glass, a.findings, s->tga, s->dsc);
    return a;
}

namespace {
QString num(double v, int prec) { return std::isfinite(v) ? QString::number(v, 'f', prec) : QStringLiteral("–"); }
}  // namespace

QString reportText(const Run &run, const Settings &s, const Analysis &a) {
    QString out;
    QTextStream t(&out);
    t << "LibreThermal report: " << run.name << " (" << run.kindName() << ")\n";
    if (!run.path.isEmpty()) t << "File: " << run.path << "\n";
    for (const auto &[label, value] : {std::pair{"Sample", run.sample}, {"Instrument", run.instrument}, {"Measured", run.measured},
                                       {"Method", run.method}, {"Purge gas", run.purgeGas}})
        if (!value.isEmpty()) t << label << ": " << value << "\n";
    t << "Sample mass: " << (run.sampleMass > 0 ? num(run.sampleMass, 3) + " mg" : QStringLiteral("not known")) << "\n";
    t << "Segments:\n";
    for (int k = 0; k < run.segments.size(); ++k) {
        const Segment &g = run.segments[k];
        t << "  " << k + 1 << ": " << segmentTypeName(g.type) << ", " << num(g.tStart, 1) << " to " << num(g.tEnd, 1) << " °C";
        if (std::isfinite(g.rate) && g.type != SegmentType::Isothermal) t << ", " << num(g.rate, 2) << " K/min";
        t << ", atmosphere " << atmosphereName(g.atmosphere) << "\n";
    }
    const Assessment &q = a.assessment;
    t << "\n" << answersText(q);
    auto marks = [&](Mark::Row row, int k) {   // one line under the number they concern
        if (const auto m = q.at(row, k); !m.isEmpty()) t << "    " << rowText(m) << "\n";
    };
    const bool blocked = blocks(a.findings);
    if (run.hasMass() && a.tga.ok) {
        const TgaResult &r = a.tga;
        t << "\nTGA (segment " << r.segment + 1 << "), all mass losses and residues in % of " << s.tga.basisName() << ", " << num(r.refMass, 4) << (run.massPercent ? " %" : " mg")
          << " at " << num(r.refT, 1) << " °C\n";
        t << "DTG: " << r.smoothing() << "; DTG noise " << QString::number(r.dtgNoise, 'g', 2) << " %/°C\n";
        if (!blocked) {
            for (int k = 0; k < r.steps.size(); ++k) {
                const Step &st = r.steps[k];
                t << "Step " << k + 1 << ": extrapolated onset " << num(st.onset, 1) << " °C, DTG peak " << num(st.peakT, 1) << " °C, extrapolated endset "
                  << num(st.endset, 1) << " °C, mass loss " << num(st.lossPct, 2) << " %, residue after it " << num(st.residuePct, 2)
                  << " % (" << atmosphereName(st.atmosphere) << ")\n";
                marks(Mark::Step, k);
            }
            t << "Residue at " << num(run.temp[run.segments[r.segment].end - 1], 0) << " °C: " << num(r.residuePct, 2) << " %\n";
            marks(Mark::RampResidue, 0);
            for (int k = 0; k < r.holds.size(); ++k) {
                const HoldLoss &h = r.holds[k];
                t << "Hold at " << num(h.temp, 0) << " °C: mass loss " << num(h.lossPct, 2) << " %, residue after it "
                  << num(h.residuePct, 2) << " % (" << atmosphereName(h.atmosphere) << ")\n";
                marks(Mark::Hold, k);
            }
        }
    }
    if (run.hasHeatFlow() && !blocked) {
        t << "\nDSC (exo " << (s.dsc.exoUp ? "up" : "down") << ", " << baselineName(s.dsc.baseline) << " baseline; ΔH and ΔCp per gram of sample)\n";
        for (int k = 0; k < a.peaks.size(); ++k) {
            const DscPeak &p = a.peaks[k];
            if (!p.ok) continue;
            t << "Peak, segment " << p.window.segment + 1 << " (" << segmentTypeName(run.segments[p.window.segment].type) << "): "
              << (p.endothermic ? "endothermic" : "exothermic") << ", extrapolated onset " << num(p.onset, 1) << " °C, peak " << num(p.peakT, 1)
              << " °C, extrapolated endset " << num(p.endset, 1) << " °C, ΔH " << num(p.enthalpy, 1) << " J/g\n";
            marks(Mark::Peak, k);
        }
        for (int k = 0; k < a.glass.size(); ++k) {
            const GlassTransition &g = a.glass[k];
            if (!g.ok) t << "Glass transition, window " << num(g.window.from, 1) << " to " << num(g.window.to, 1) << " °C:\n";
            else t << "Glass transition: extrapolated onset " << num(g.onset, 1) << " °C, midpoint " << num(g.midpoint, 1) << " °C, extrapolated endset "
              << num(g.endset, 1) << " °C, ΔCp " << num(g.deltaCp, 3) << " J/(g K)\n";
            marks(Mark::Glass, k);
        }
        if (!s.crystal.polymer.isEmpty()) t << crystallinityText(a.crystal) << "\n";
    }
    t << detailsText(q);
    return out;
}

}  // namespace thermal
