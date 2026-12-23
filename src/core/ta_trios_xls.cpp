#include "core/ta_trios_xls.h"
#include "core/ta_trios.h"
#include "core/xls.h"

#include <QDateTime>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>
#include <algorithm>

namespace thermal {

namespace {

constexpr int kTitleRow = 0, kNameRow = 1, kUnitRow = 2, kFirstRow = 3;
constexpr int kMaxShown = 500;            // characters of a parameter that are kept
constexpr int kMaxKey = 100;              // characters of a parameter's name; longer ones are not used
constexpr double kMaxHoldSpan = 10;       // K: a step named "Isothermal" that moves more is what the temperature shows
constexpr double kMaxMass = 2000;         // mg: a balance of a TGA carries about 1 g
constexpr double kMassFactor = 2;         // first weight against the stated sample mass: refused beyond this,
constexpr double kReferenceShown = 0.005; // a difference of the two references for weight % is mentioned beyond this

struct Unit {
    double factor = NAN, offset = 0;
    bool known() const { return std::isfinite(factor); }
};

Unit timeUnit(const QString &u) {
    if (u == QStringLiteral("s")) return {1};
    if (u == QStringLiteral("min")) return {60};
    return u == QStringLiteral("h") || u == QStringLiteral("hr") ? Unit{3600} : Unit{};
}

Unit tempUnit(const QString &u) {
    if (u == QStringLiteral("°C")) return {1};
    if (u == QStringLiteral("K")) return {1, -273.15};
    return u == QStringLiteral("°F") ? Unit{1 / 1.8, -32 / 1.8} : Unit{};
}

Unit massUnit(const QString &u) {
    if (u == QStringLiteral("mg")) return {1};
    if (u == QStringLiteral("g")) return {1000};
    return u == QStringLiteral("µg") || u == QStringLiteral("μg") || u == QStringLiteral("ug") ? Unit{1e-3} : Unit{};
}

// "2,620 mg", "2.620 mg", "1 239,534 mg": the last separator is the decimal one. NaN when there is no such mass.
double massOf(QString s) {
    static const QRegularExpression mass(QStringLiteral(R"(^([0-9][0-9.,]*)([a-zµμ]+)$)"));
    s.remove(QRegularExpression(QStringLiteral("\\s")));
    const auto m = mass.match(s);
    if (!m.hasMatch()) return NAN;
    QString x = m.captured(1);
    const qsizetype last = std::max(x.lastIndexOf(u','), x.lastIndexOf(u'.'));
    if (last >= 0) {
        const QString decimals = x.mid(last + 1);
        x = x.left(last).remove(u',').remove(u'.') + u'.' + decimals;
    }
    bool ok = false;
    const double v = x.toDouble(&ok) * massUnit(m.captured(2)).factor;
    return ok && v > 0 && v <= kMaxMass ? v : NAN;
}

// The sheet with the parameters: name and value, under headings in brackets. Keys are "[heading]name" in lower case.
QHash<QString, QString> parameters(const XlsSheet &s) {
    QHash<QString, QString> out;
    QString heading;
    for (int r = 0; r < s.rows; ++r) {
        const QString key = s.text(r, 0).toLower();
        if (key.isEmpty() || key.size() > kMaxKey) continue;
        if (key.startsWith(u'[') && key.endsWith(u']')) heading = key;
        else if (!out.contains(heading + key)) {
            const XlsCell *c = s.cell(r, 1);   // Excel turns a name such as "12" into a number, and a date into days
            const bool number = c && c->isNumber;
            if (number && key.endsWith(QStringLiteral("date")) && c->number > 1 && c->number < 1e5) {
                const QDateTime day0(s.from1904 ? QDate(1904, 1, 1) : QDate(1899, 12, 30), QTime(0, 0), QTimeZone::utc());
                out.insert(heading + key, day0.addSecs(qRound64(c->number * 86400)).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
            } else {
                out.insert(heading + key, number ? QString::number(c->number, 'g', 15) : s.text(r, 1));
            }
        }
    }
    return out;
}

struct Table {
    const XlsSheet *sheet = nullptr;
    QString title, unitTime, unitTemp, unitMass;
    int time = -1, temp = -1, mass = -1, percent = -1, rows = 0;
    bool heatFlow = false;
    Unit t, T, m;

    double at(int row, int column) const {
        const XlsCell *c = sheet->cell(kFirstRow + row, column);
        return c && c->isNumber ? c->number : NAN;
    }
};

// The gas in force during each table (merged: the one table of the whole run). An empty list: the file does not say; placeUnknown: it changes, but not known where.
QVector<QStringList> gasOfTables(const QVector<Table> &tables, const QStringList &method, bool merged, bool *placeUnknown) {
    static const QRegularExpression repeat(QStringLiteral(R"(\brepeat)"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression measures(QStringLiteral("^(ramp|isothermal|equilibrate|jump|heat|cool|step)"), QRegularExpression::CaseInsensitiveOption);
    QVector<QStringList> out;
    QStringList now;
    QVector<QStringList> after;   // the gas in force once each step of the method has begun
    for (const QString &step : method) {
        if (const QStringList g = triosGases(step); !g.isEmpty()) now = g;
        after << now;
    }
    now.clear();
    qsizetype next = 0;   // of the method
    // every table has to be a later step of the method; otherwise (a loop, a changed method, a merged table) its order is not known
    bool follows = !merged && !method.isEmpty() && method.filter(repeat).isEmpty();
    QVector<qsizetype> first, last(tables.size());
    for (const Table &t : tables) {
        const qsizetype k = follows ? method.indexOf(t.title, next) : -1;
        if (k < 0) {
            follows = false;
            break;
        }
        first << k, next = k + 1;
    }
    // a step without data may have the same name: the latest place it can have, and the gas at each place between
    qsizetype end = method.size() - 1;
    for (qsizetype i = tables.size() - 1; follows && i >= 0; --i) {
        last[i] = method.lastIndexOf(tables[i].title, end), end = last[i] - 1;
        for (qsizetype k = first[i]; k <= last[i]; ++k)
            if (method[k] == tables[i].title && after[k] != after[first[i]]) follows = false;
    }
    if (follows) {
        for (const qsizetype k : first) out << after[k];
        return out;
    }
    if (method.isEmpty()) {   // only from the table on that names a gas
        out.clear();
        for (const Table &t : tables) {
            if (const QStringList g = triosGases(t.title); !g.isEmpty()) now = g;
            out << now;
        }
        return out;
    }
    // then only what is the same throughout the method
    QStringList all = method;
    for (const Table &t : tables) all << t.title;
    QSet<QString> gases;
    now.clear();
    for (const QString &step : all)
        if (const QStringList g = triosGases(step); !g.isEmpty()) gases.insert(g.join(QStringLiteral(" and "))), now = g;
    // a gas that is named only after the first measured step was not the gas from the start
    bool late = false;
    for (qsizetype k = 0; k < method.size() && after[k].isEmpty(); ++k) late = late || measures.match(method[k]).hasMatch();
    *placeUnknown = gases.size() > 1 || (late && !gases.isEmpty());
    return QVector<QStringList>(tables.size(), *placeUnknown ? QStringList{} : now);
}

Atmosphere atmosphereOf(const QStringList &gases) {
    QSet<Atmosphere> kinds;
    for (const QString &g : gases) kinds.insert(atmosphereFromName(g));
    return kinds.size() == 1 ? *kinds.begin() : Atmosphere::Unknown;
}

}  // namespace

bool readTaTriosXls(const QByteArray &bytes, const QString &name, Run *run, QString *error) {
    *run = Run{};
    auto fail = [&](const QString &why) {
        *run = Run{};
        if (error) *error = name + u' ' + why;
        return false;
    };
    QVector<XlsSheet> sheets;
    QString why;
    if (!readXls(bytes, &sheets, &why)) return fail(why);

    const XlsSheet *details = nullptr;
    for (const XlsSheet &s : sheets)
        if (s.name == QStringLiteral("Details")) details = &s;
    const QHash<QString, QString> info = details ? parameters(*details) : QHash<QString, QString>{};
    if (!info.contains(QStringLiteral("[file parameters]trios version")))
        return fail(QStringLiteral("is an Excel workbook, but not an export of TA Instruments TRIOS; save the table with the data as text (.csv) and open that."));

    // the tables
    QVector<Table> steps, merged;
    QStringList ignored;
    for (const XlsSheet &s : sheets) {
        if (&s == details || s.rows == 0) continue;
        Table t;
        t.sheet = &s;
        t.title = s.text(kTitleRow, 0);
        bool twice = false;
        auto use = [&](int *column, int c) { twice = twice || *column >= 0, *column = c; };
        for (int c = 0; c < s.columns; ++c) {
            const QString what = s.text(kNameRow, c).toLower(), unit = s.text(kUnitRow, c);
            if (what == QStringLiteral("time")) use(&t.time, c), t.unitTime = unit;
            else if (what == QStringLiteral("temperature")) use(&t.temp, c), t.unitTemp = unit;
            else if (what == QStringLiteral("weight") && unit == QStringLiteral("%")) use(&t.percent, c);
            else if (what == QStringLiteral("weight")) use(&t.mass, c), t.unitMass = unit;
            else if (what.startsWith(QStringLiteral("heat flow"))) t.heatFlow = true;
        }
        const QString sheet = QStringLiteral("(sheet \"%1\")").arg(s.name);
        if (t.time < 0 && t.temp < 0 && t.mass < 0 && t.percent < 0) {
            ignored << s.name;
            continue;
        }
        if (twice) return fail(QStringLiteral("has a table in which time, temperature or weight occurs twice %1; which one to use is not known.").arg(sheet));
        if (t.time < 0 || t.temp < 0) return fail(QStringLiteral("has a table without time or temperature %1; export both from TRIOS.").arg(sheet));
        if (t.mass < 0) return fail(QStringLiteral("has a table without the weight in mg %1; only TGA runs exported with it can be read.").arg(sheet));
        t.t = timeUnit(t.unitTime), t.T = tempUnit(t.unitTemp), t.m = massUnit(t.unitMass);
        if (!t.t.known() || !t.T.known() || !t.m.known())
            return fail(QStringLiteral("has a table with an unknown unit %1: time \"%2\", temperature \"%3\", weight \"%4\".").arg(sheet, t.unitTime, t.unitTemp, t.unitMass));
        t.rows = std::max(0, s.rows - kFirstRow);
        if (t.rows == 0) continue;   // nothing was stored in this step
        (s.name.startsWith(QStringLiteral("Merged")) ? merged : steps) << t;
    }
    const bool fromMerged = steps.isEmpty();
    if (fromMerged && merged.size() > 1) return fail(QStringLiteral("has several merged tables and none for the method steps; which one to use is not known."));
    QVector<Table> &tables = fromMerged ? merged : steps;
    if (tables.isEmpty()) return fail(QStringLiteral("is an export of TRIOS without measured data."));
    for (const Table &t : tables)
        if (!std::isfinite(t.at(0, t.time))) return fail(QStringLiteral("has a table in which a number is missing (sheet \"%1\", row %2).").arg(t.sheet->name).arg(kFirstRow + 1));
    std::stable_sort(tables.begin(), tables.end(), [](const Table &a, const Table &b) { return a.at(0, a.time) * a.t.factor < b.at(0, b.time) * b.t.factor; });

    QVector<int> ids;
    double previous = 0, sumRatio = 0, reference = NAN;
    int ratios = 0;
    for (int k = 0; k < tables.size(); ++k) {
        const Table &t = tables[k];
        for (int i = 0; i < t.rows; ++i) {
            const double x = t.at(i, t.time) * t.t.factor, y = t.at(i, t.temp) * t.T.factor + t.T.offset, z = t.at(i, t.mass) * t.m.factor;
            const QString where = QStringLiteral("(sheet \"%1\", row %2)").arg(t.sheet->name).arg(kFirstRow + i + 1);
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return fail(QStringLiteral("has a table in which a number is missing %1.").arg(where));
            if (x < previous) return fail(QStringLiteral("has tables in which the time goes back %1.").arg(where));
            if (y < -273.15 || y > 3000) return fail(QStringLiteral("has an impossible temperature %1.").arg(where));
            if (std::abs(z) > kMaxMass) return fail(QStringLiteral("has an impossible weight %1.").arg(where));
            previous = x;
            run->time << x;
            run->temp << y;
            run->mass << z;
            ids << k;
            // what the exported weight % refers to: from the points where it is well above the rounding
            if (const double p = t.percent >= 0 ? t.at(i, t.percent) : NAN; p > 50) sumRatio += z / p * 100, ++ratios;
        }
    }
    if (run->size() < 5) return fail(QStringLiteral("holds fewer than five measured points."));
    if (ratios > 0) reference = sumRatio / ratios;

    // the masses: which one is 100 %
    const double m0 = run->mass.first();
    if (!(m0 > 0)) return fail(QStringLiteral("begins with a weight of %1 mg.").arg(m0, 0, 'g', 3));
    run->sampleMass = massOf(info.value(QStringLiteral("[procedure]sample mass")));
    const bool stated = run->sampleMass > 0;
    if (stated && (m0 > kMassFactor * run->sampleMass || m0 * kMassFactor < run->sampleMass))
        return fail(QStringLiteral("begins with a weight of %1 mg, which does not fit its sample mass of %2 mg.").arg(m0, 0, 'g', 4).arg(run->sampleMass, 0, 'g', 4));
    if (!stated) {
        run->sampleMass = m0;
        run->notes << QStringLiteral("Sample mass not in the file; the first weight (%1 mg) used.").arg(m0, 0, 'f', 3);
    }
    const bool otherMass = stated && std::abs(m0 / run->sampleMass - 1) > kReferenceShown, otherReference = std::abs(m0 / reference - 1) > kReferenceShown;
    if (otherMass || otherReference) {
        QString s = QStringLiteral("The first weight is %1 mg").arg(m0, 0, 'f', 3);
        if (stated) s += QStringLiteral(", the stated sample mass %1 mg").arg(run->sampleMass, 0, 'f', 3);
        s += QStringLiteral(". 100 % is the first weight unless a reference temperature is set");
        if (otherReference)
            s += QStringLiteral("; the weight % in the file refers to %1 mg and is %2 times the value relative to the first weight").arg(reference, 0, 'f', 3).arg(m0 / reference, 0, 'f', 3);
        run->notes << s + u'.';
    }

    // what the parameters state; the operator, project, company, address and serial number are not read
    const auto text = [&](const char *key) { return info.value(QLatin1String(key)).left(kMaxShown); };
    run->name = name;
    run->format = QStringLiteral("TA Instruments TRIOS, Excel export");
    run->sample = text("sample name");
    run->instrument = text("[configuration]instrument type");
    const QString program = info.value(QStringLiteral("proceduresegments"));
    run->method = program.isEmpty() ? text("[procedure]procedure name") : program.left(4 * kMaxShown);
    run->measured = text("[file parameters]run date");
    for (const Table &t : tables)
        if (t.heatFlow) {
            run->notes << QStringLiteral("The heat flow is left out: its sign in TRIOS exports is not known.");
            break;
        }
    if (!ignored.isEmpty()) run->notes << QStringLiteral("Sheets without measured data not used: %1.").arg(ignored.join(QStringLiteral(", ")));
    if (!fromMerged && merged.size() == 1 && merged[0].rows != run->size())
        run->notes << QStringLiteral("The tables of the method steps hold %1 points, the merged table %2; the method steps are used.").arg(run->size()).arg(merged[0].rows);

    // the gas in force at each step
    QStringList method = program.split(u';', Qt::SkipEmptyParts);
    for (QString &s : method) s = s.trimmed();
    bool placeUnknown = false;
    const QVector<QStringList> gases = gasOfTables(tables, method, fromMerged, &placeUnknown);
    if (placeUnknown)
        run->notes << QStringLiteral("The purge gas changes during the run, but the file does not show clearly where; enter the atmosphere of each segment.");
    // the few points stored while the gas is switched belong to the step that follows with the same gas
    for (int k = int(tables.size()) - 2; k >= 0; --k)
        if (!triosGases(tables[k].title).isEmpty() && gases[k] == gases[k + 1])
            for (int &id : ids)
                if (id == k) id = k + 1;
    QStringList shown;
    for (int k = 0; k < gases.size(); ++k) {
        QStringList g = gases[k];
        for (QString &s : g)
            if (s.isEmpty()) s = QStringLiteral("a gas that is not named");
        const QString s = g.isEmpty() ? QStringLiteral("not stated") : g.join(QStringLiteral(" and "));
        if (shown.isEmpty() || shown.last() != s) shown << s;
    }
    if (shown != QStringList{QStringLiteral("not stated")}) run->purgeGas = shown.join(QStringLiteral(", then "));

    detectSegments(run, fromMerged ? QVector<int>{} : ids);
    for (int k = 0; k < run->segments.size(); ++k) {
        Segment &s = run->segments[k];
        const int id = fromMerged ? 0 : ids[s.begin];
        // a hold reached slowly at its start is still a hold
        if (!fromMerged && tables[id].title.startsWith(QStringLiteral("Isothermal"), Qt::CaseInsensitive) && std::abs(s.tEnd - s.tStart) < kMaxHoldSpan) s.type = SegmentType::Isothermal, s.rate = 0;
        s.atmosphere = atmosphereOf(gases[id]);
        if (k > 0 && run->segments[k - 1].atmosphere == Atmosphere::Inert && s.atmosphere == Atmosphere::Air)
            run->notes << QStringLiteral("The method switches the gas to %1 at %2 °C (%3 min); the gas in the furnace follows with a delay.")
                              .arg(gases[id].join(QStringLiteral(" and "))).arg(s.tStart, 0, 'f', 0).arg(run->time[s.begin] / 60, 0, 'f', 1);
    }
    return true;
}

}  // namespace thermal
