#include "core/runfile.h"
#include "core/checks.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

namespace thermal {

namespace {

QJsonArray arr(const QVector<double> &v) {
    QJsonArray a;
    for (double x : v) a.append(std::isfinite(x) ? QJsonValue(x) : QJsonValue());
    return a;
}

QVector<double> vec(const QJsonValue &v) {
    QVector<double> out;
    for (const QJsonValue &x : v.toArray()) out << (x.isDouble() ? x.toDouble() : NAN);
    return out;
}

QJsonValue numv(double x) { return std::isfinite(x) ? QJsonValue(x) : QJsonValue(); }
double numf(const QJsonValue &v) { return v.isDouble() ? v.toDouble() : NAN; }

QString stated(Stated s) { return s == Stated::Yes ? "yes" : s == Stated::No ? "no" : "unknown"; }
Stated stated(const QString &s) { return s == "yes" ? Stated::Yes : s == "no" ? Stated::No : Stated::Unknown; }

QString typeName(SegmentType t) { return segmentTypeName(t); }
SegmentType typeFrom(const QString &s) {
    return s == "cooling" ? SegmentType::Cooling : s == "isothermal" ? SegmentType::Isothermal : SegmentType::Heating;
}

QJsonObject window(const Window &w) { return {{"segment", w.segment + 1}, {"from", numv(w.from)}, {"to", numv(w.to)}}; }
Window window(const QJsonValue &v) {
    const QJsonObject o = v.toObject();
    return Window{o["segment"].toInt() - 1, numf(o["from"]), numf(o["to"])};
}

}  // namespace

QByteArray runToJson(const Run &run, const Settings &s, const Analysis &a) {
    QJsonObject data{{"temperature_C", arr(run.temp)}};
    if (run.hasTime()) data["time_s"] = arr(run.time);
    if (run.hasMass()) data["mass"] = arr(run.mass), data["massUnit"] = run.massPercent ? "%" : "mg";
    if (run.hasHeatFlow())
        data["heatFlow"] = arr(run.heatFlow),
        data["heatFlowUnit"] = run.heatFlowArbitrary ? "arbitrary" : run.heatFlowPerGram ? "W/g" : "mW";
    if (run.hasHeatFlow() && !run.heatFlowUnknownUnit.isEmpty()) data["heatFlowUnitInFile"] = run.heatFlowUnknownUnit;
    QJsonArray segs;
    for (const Segment &g : run.segments)
        segs.append(QJsonObject{{"begin", g.begin}, {"end", g.end}, {"type", typeName(g.type)}, {"rate_K_min", numv(g.rate)},
                                {"atmosphere", g.atmosphere == Atmosphere::Unknown ? QString("unknown") : atmosphereName(g.atmosphere)}});
    QJsonArray pw, gw;
    for (const Window &w : s.peakWindows) pw.append(window(w));
    for (const Window &w : s.glassWindows) gw.append(window(w));
    const QJsonObject settings{
        {"tga", QJsonObject{{"reference", s.tga.refAtEnd ? "final" : !s.tga.refAtTemperature ? "initial" : std::isfinite(s.tga.refTemp) ? "temperature" : "dry"}, {"referenceTemp_C", std::isfinite(s.tga.refTemp) ? s.tga.refTemp : 120},
                            {"dtgWindow_K", s.tga.dtgWindowK}, {"dtgOrder", s.tga.dtgOrder}, {"minStep_pct", s.tga.minStepPct},
                            {"minSampleMass_mg", s.tga.minSampleMg}, {"driftLimit_pct", s.tga.driftLimitPct}}},
        {"dsc", QJsonObject{{"exoUp", s.dsc.exoUp}, {"baseline", baselineName(s.dsc.baseline)}, {"minSampleMass_mg", s.dsc.minSampleMg},
                            {"autoPeaks", s.autoPeaks}, {"peakWindows", pw}, {"glassWindows", gw},
                            {"crystallinity", QJsonObject{{"polymer", s.crystal.polymer}, {"dH100_J_g", numv(s.crystal.dH100)},
                                                          {"polymerFraction", s.crystal.fraction}}}}}};

    QJsonArray steps, holds, peaks, glass, findings;
    for (const Step &st : a.tga.steps)
        steps.append(QJsonObject{{"onset_C", numv(st.onset)}, {"peak_C", numv(st.peakT)}, {"endset_C", numv(st.endset)},
                                 {"massLoss_pct", numv(st.lossPct)}, {"residue_pct", numv(st.residuePct)},
                                 {"dtgPeak_pct_per_C", numv(st.dtgPeak)}, {"atmosphere", atmosphereName(st.atmosphere)}});
    for (const HoldLoss &h : a.tga.holds)
        holds.append(QJsonObject{{"segment", h.segment + 1}, {"temperature_C", numv(h.temp)}, {"massLoss_pct", numv(h.lossPct)},
                                 {"residue_pct", numv(h.residuePct)}, {"atmosphere", atmosphereName(h.atmosphere)},
                                 {"changedFromInertToAir", h.gasToAir}});
    for (const DscPeak &p : a.peaks)
        if (p.ok)
            peaks.append(QJsonObject{{"segment", p.window.segment + 1}, {"endothermic", p.endothermic}, {"onset_C", numv(p.onset)},
                                     {"peak_C", numv(p.peakT)}, {"endset_C", numv(p.endset)}, {"enthalpy_J_g", numv(p.enthalpy)}});
    for (const GlassTransition &g : a.glass)
        if (!g.ok)   // kept, so that the marks' index fits
            glass.append(QJsonObject{{"from_C", numv(g.window.from)}, {"to_C", numv(g.window.to)}, {"error", g.error}});
        else
            glass.append(QJsonObject{{"segment", g.window.segment + 1}, {"onset_C", numv(g.onset)}, {"midpoint_C", numv(g.midpoint)},
                                     {"endset_C", numv(g.endset)}, {"deltaCp_J_gK", numv(g.deltaCp)}});
    for (const Finding &f : a.findings)
        findings.append(QJsonObject{{"level", levelName(f.level)}, {"text", f.text}, {"advice", f.advice}});
    QJsonObject results{{"steps", steps}, {"holds", holds}, {"peaks", peaks}, {"glassTransitions", glass}, {"findings", findings}};
    if (!s.crystal.polymer.isEmpty() && !blocks(a.findings)) {
        QVector<int> saved(a.peaks.size(), 0);   // a peak's number in "peaks" above (only the peaks that could be measured are there)
        for (int k = 0, n = 0; k < a.peaks.size(); ++k) saved[k] = a.peaks[k].ok ? ++n : 0;
        QJsonArray cold;
        for (int k : a.crystal.cold) cold.append(saved[k]);
        results["crystallinity"] = a.crystal.ok
            ? QJsonObject{{"percent", numv(a.crystal.percent)}, {"polymer", a.crystal.polymer}, {"dHm_J_g", numv(a.crystal.dHm)},
                          {"dHcc_J_g", numv(a.crystal.dHcc)}, {"dH100_J_g", numv(a.crystal.dH100)}, {"dH100_source", a.crystal.source},
                          {"polymerFraction", a.crystal.fraction}, {"meltingPeak", saved[a.crystal.melt]}, {"coldCrystallizationPeaks", cold},
                          {"text", crystallinityText(a.crystal)}}
            : QJsonObject{{"error", a.crystal.error}};
    }
    results["assessment"] = toJson(a.assessment);   // the answers and marks as in the window and the report
    if (a.tga.ok)
        results["tga"] = QJsonObject{{"residue_pct", numv(a.tga.residuePct)}, {"dtg", a.tga.smoothing()},
                                     {"referenceMass", numv(a.tga.refMass)}};

    const QJsonObject root{{"format", kRunFileFormat},
                           {"version", kRunFileVersion},
                           {"program", QStringLiteral("LibreThermal")},
                           {"name", run.name},
                           {"source", run.path},
                           {"sourceFormat", run.format},
                           {"sample", run.sample},
                           {"instrument", run.instrument},
                           {"method", run.method},
                           {"measured", run.measured},
                           {"purgeGas", run.purgeGas},
                           {"sampleMass_mg", numv(run.sampleMass)},
                           {"blankSubtracted", stated(run.blankCorrected)},
                           {"exoUpInFile", stated(run.exoUp)},
                           {"notes", QJsonArray::fromStringList(run.notes)},
                           {"data", data},
                           {"segments", segs},
                           {"segmentsFromFile", run.segmentsFromFile},
                           {"settings", settings},
                           {"results", results}};
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

bool runFromJson(const QByteArray &json, Run *run, Settings *s, QString *error) {
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    const QJsonObject o = doc.object();
    if (doc.isNull() || o["format"].toString() != kRunFileFormat) {
        if (error) *error = QStringLiteral("Not a LibreThermal run file.");
        return false;
    }
    if (o["version"].toInt() > kRunFileVersion) {
        if (error) *error = QStringLiteral("Written by a newer LibreThermal (file version %1).").arg(o["version"].toInt());
        return false;
    }
    *run = Run{};
    run->name = o["name"].toString();
    run->path = o["source"].toString();
    run->format = o["sourceFormat"].toString();
    run->sample = o["sample"].toString();
    run->instrument = o["instrument"].toString();
    run->method = o["method"].toString();
    run->measured = o["measured"].toString();
    run->purgeGas = o["purgeGas"].toString();
    run->sampleMass = numf(o["sampleMass_mg"]);
    run->blankCorrected = stated(o["blankSubtracted"].toString());
    run->exoUp = stated(o["exoUpInFile"].toString());
    for (const QJsonValue &n : o["notes"].toArray()) run->notes << n.toString();
    const QJsonObject d = o["data"].toObject();
    run->temp = vec(d["temperature_C"]);
    run->time = vec(d["time_s"]);
    run->mass = vec(d["mass"]);
    run->massPercent = d["massUnit"].toString() == "%";
    run->heatFlow = vec(d["heatFlow"]);
    run->heatFlowPerGram = d["heatFlowUnit"].toString() == "W/g";
    run->heatFlowArbitrary = d["heatFlowUnit"].toString() == "arbitrary";
    run->heatFlowUnknownUnit = d["heatFlowUnitInFile"].toString();
    const int n = run->size();
    if (n == 0 || (!run->time.isEmpty() && run->time.size() != n) || (!run->mass.isEmpty() && run->mass.size() != n) ||
        (!run->heatFlow.isEmpty() && run->heatFlow.size() != n) || (run->mass.isEmpty() && run->heatFlow.isEmpty())) {
        if (error) *error = QStringLiteral("The run file's data columns are missing or of different lengths.");
        return false;
    }
    for (const QJsonValue &v : o["segments"].toArray()) {
        const QJsonObject g = v.toObject();
        Segment seg;
        seg.begin = g["begin"].toInt(), seg.end = g["end"].toInt();
        if (seg.begin < 0 || seg.end > n || seg.end <= seg.begin) {
            if (error) *error = QStringLiteral("The run file's segments do not fit its data.");
            return false;
        }
        seg.type = typeFrom(g["type"].toString());
        seg.rate = numf(g["rate_K_min"]);
        seg.atmosphere = atmosphereFromName(g["atmosphere"].toString());
        seg.tStart = run->temp[seg.begin], seg.tEnd = run->temp[seg.end - 1];
        run->segments << seg;
    }
    run->segmentsFromFile = o["segmentsFromFile"].toBool();
    if (run->segments.isEmpty()) detectSegments(run);
    const QJsonObject st = o["settings"].toObject(), t = st["tga"].toObject(), c = st["dsc"].toObject();
    *s = Settings{};
    const QString basis = t["reference"].toString();
    s->tga.refAtEnd = basis == "final";
    s->tga.refAtTemperature = basis == "temperature" || basis == "dry";
    s->tga.refTemp = basis == "dry" ? NAN : t["referenceTemp_C"].toDouble(120);
    s->tga.dtgWindowK = t["dtgWindow_K"].toDouble(s->tga.dtgWindowK);
    s->tga.dtgOrder = t["dtgOrder"].toInt(s->tga.dtgOrder);
    s->tga.minStepPct = t["minStep_pct"].toDouble(s->tga.minStepPct);
    s->tga.minSampleMg = t["minSampleMass_mg"].toDouble(s->tga.minSampleMg);
    s->tga.driftLimitPct = t["driftLimit_pct"].toDouble(s->tga.driftLimitPct);
    s->dsc.exoUp = c["exoUp"].toBool(true);
    s->dsc.baseline = c["baseline"].toString() == "sigmoidal" ? BaselineKind::Sigmoidal : BaselineKind::Linear;
    s->dsc.minSampleMg = c["minSampleMass_mg"].toDouble(s->dsc.minSampleMg);
    s->autoPeaks = c["autoPeaks"].toBool(true);
    for (const QJsonValue &w : c["peakWindows"].toArray()) s->peakWindows << window(w);
    for (const QJsonValue &w : c["glassWindows"].toArray()) s->glassWindows << window(w);
    const QJsonObject x = c["crystallinity"].toObject();
    s->crystal.polymer = x["polymer"].toString();
    s->crystal.dH100 = x["dH100_J_g"].isDouble() ? x["dH100_J_g"].toDouble() : NAN;
    s->crystal.fraction = x["polymerFraction"].toDouble(1);
    return true;
}

bool writeRunFile(const QString &path, const Run &run, const Settings &s, const Analysis &a, QString *error) {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(runToJson(run, s, a)) < 0 || !f.commit()) {
        if (error) *error = QStringLiteral("Cannot write %1: %2").arg(QFileInfo(path).fileName(), f.errorString());
        return false;
    }
    return true;
}

bool readRunFile(const QString &path, Run *run, Settings *s, QString *error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("Cannot open %1: %2").arg(QFileInfo(path).fileName(), f.errorString());
        return false;
    }
    if (!runFromJson(f.readAll(), run, s, error)) return false;
    return true;
}

bool isRunFile(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QByteArray all = f.readAll();   // keys are written in alphabetical order: "format" comes after the data
    return all.trimmed().startsWith('{') && all.contains(QByteArray("\"format\": \"") + kRunFileFormat + '"');
}

}  // namespace thermal
