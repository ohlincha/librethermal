#include "core/references.h"
#include "core/runfile.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <algorithm>

namespace thermal {
namespace {

constexpr const char *kFormat = "librethermal-references";
constexpr int kVersion = 1;

QJsonObject runObject(const Run &r) { return QJsonDocument::fromJson(runToJson(r, Settings{}, Analysis{})).object(); }
bool runFrom(const QJsonValue &v, Run *r, QString *error) {
    Settings s;
    return runFromJson(QJsonDocument(v.toObject()).toJson(), r, &s, error);
}
QJsonArray toArray(const QVector<Reference> &refs) {
    QJsonArray a;
    for (const Reference &r : refs)
        a << QJsonObject{{"name", r.name}, {"content_pct", r.contentPct}, {"activation_kJ_mol", std::isfinite(r.activationKJ) ? QJsonValue(r.activationKJ) : QJsonValue()}, {"run", runObject(r.run)}};
    return a;
}
bool fromArray(const QJsonArray &a, QVector<Reference> *refs, QString *error) {
    QVector<Reference> out;
    for (const QJsonValue &v : a) {
        Reference r;
        r.name = v["name"].toString(), r.contentPct = v["content_pct"].toDouble(100), r.activationKJ = v["activation_kJ_mol"].toDouble(NAN);
        if (!runFrom(v["run"], &r.run, error)) return false;
        out << r;
    }
    *refs = out;
    return true;
}
Atmosphere gasOf(const Run &r) { const int k = mainHeating(r); return k < 0 ? Atmosphere::Unknown : r.segments[k].atmosphere; }
double rateOf(const Run &r) { const int k = mainHeating(r); return k < 0 ? NAN : r.segments[k].rate; }

}  // namespace

QString defaultReferenceFile() { return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/LibreThermal/references.json"); }

bool saveReferences(const QString &file, const QVector<Reference> &refs, QString *error) {
    const QByteArray b = QJsonDocument(QJsonObject{{"format", kFormat}, {"version", kVersion}, {"references", toArray(refs)}}).toJson(QJsonDocument::Compact);
    QDir().mkpath(QFileInfo(file).absolutePath());
    QSaveFile f(file);
    if (f.open(QIODevice::WriteOnly) && f.write(b) == b.size() && f.commit()) return true;
    *error = QStringLiteral("References not kept: %1").arg(f.errorString());
    return false;
}

bool loadReferences(const QString &file, QVector<Reference> *refs, QString *error) {
    refs->clear();
    if (!QFileInfo::exists(file)) return true;
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) { *error = QStringLiteral("References not read: %1").arg(f.errorString()); return false; }
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (o["format"].toString() != QLatin1String(kFormat) || !o["references"].isArray()) { *error = QStringLiteral("References not read: %1 is damaged.").arg(QDir::toNativeSeparators(file)); return false; }
    if (o["version"].toInt() > kVersion) { *error = QStringLiteral("References not read: written by a newer LibreThermal."); return false; }
    return fromArray(o["references"].toArray(), refs, error);
}

bool sameReference(const Reference &a, const Reference &b) {
    if (a.name.compare(b.name, Qt::CaseInsensitive) != 0 || a.contentPct != b.contentPct || a.run.size() != b.run.size()) return false;
    const auto near = [](double x, double y) { return (std::isnan(x) && std::isnan(y)) || std::abs(x - y) <= 1e-6 * std::max(1., std::abs(x)); };
    for (int i = 0; i < a.run.size(); ++i) if (!near(a.run.temp[i], b.run.temp[i]) || (a.run.hasMass() && b.run.hasMass() && !near(a.run.mass[i], b.run.mass[i]))) return false;
    return true;
}

QVector<int> closestReferences(const QVector<Reference> &refs, const Run &sample) {
    const double rate = rateOf(sample);
    const Atmosphere gas = gasOf(sample);
    auto rank = [&](int k) { const Atmosphere g = gasOf(refs[k].run); return gas == Atmosphere::Unknown || g == Atmosphere::Unknown ? 1 : g == gas ? 0 : 2; };
    auto off = [&](int k) { const double r = rateOf(refs[k].run); return r > 0 && rate > 0 ? std::abs(std::log(r / rate)) : 1e9; };
    QVector<int> out;
    for (int k = 0; k < refs.size(); ++k) {
        int same = -1;
        for (int j = 0; j < out.size(); ++j) if (refs[out[j]].name.compare(refs[k].name, Qt::CaseInsensitive) == 0) same = j;
        if (same < 0) { out << k; continue; }
        const int o = out[same];
        if (rank(k) != rank(o) ? rank(k) < rank(o) : off(k) <= off(o) + 0.02) out[same] = k;
    }
    return out;
}
QVector<Reference> pick(const QVector<Reference> &refs, const QVector<int> &which) {
    QVector<Reference> v;
    for (int k : which) v << refs[k];
    return v;
}

QByteArray withComposition(const QByteArray &runJson, const SavedComposition &c) {
    if (c.refs.isEmpty()) return runJson;
    QJsonObject o = QJsonDocument::fromJson(runJson).object();
    const auto num = [](double v) { return std::isfinite(v) ? QJsonValue(v) : QJsonValue(); };
    o["composition"] = QJsonObject{{"references", toArray(c.refs)}, {"shift_K", c.settings.maxShiftK}, {"from_C", num(c.settings.from)}, {"to_C", num(c.settings.to)}};
    return QJsonDocument(o).toJson();
}

bool readComposition(const QString &path, SavedComposition *c) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object()["composition"].toObject();
    QString error;
    if (o.isEmpty() || !fromArray(o["references"].toArray(), &c->refs, &error)) return false;
    c->settings.maxShiftK = o["shift_K"].toDouble(20), c->settings.from = o["from_C"].toDouble(NAN), c->settings.to = o["to_C"].toDouble(NAN);
    return true;
}

}  // namespace thermal
