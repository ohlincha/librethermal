#include "core/run.h"
#include "core/ta_qseries.h"
#include "core/ta_trios.h"
#include "core/ta_trios_xls.h"
#include "core/xls.h"

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QStringDecoder>
#include <algorithm>
#include <map>

namespace thermal {

QString segmentTypeName(SegmentType t) {
    switch (t) {
    case SegmentType::Heating: return QStringLiteral("heating");
    case SegmentType::Cooling: return QStringLiteral("cooling");
    case SegmentType::Isothermal: return QStringLiteral("isothermal");
    }
    return {};
}

QString atmosphereName(Atmosphere a) {
    switch (a) {
    case Atmosphere::Inert: return QStringLiteral("inert");
    case Atmosphere::Air: return QStringLiteral("air");
    case Atmosphere::Unknown: break;
    }
    return QStringLiteral("not stated");
}

Atmosphere atmosphereFromName(const QString &s0) {
    const QString s = s0.toLower();
    static const QRegularExpression air(QStringLiteral(R"(\b(air|luft|oxygen|o2|synthetic air|synth\. air|oxidi[sz]ing)\b)"));
    static const QRegularExpression inert(
        QStringLiteral(R"(\b(inert|nitrogen|n2|argon|ar|helium|he|stickstoff|vacuum)\b)"));
    // a gas that reacts otherwise ("Co." is a company): not inert, also when diluted with nitrogen ("5% H2 in N2")
    static const QRegularExpression reactive(
        QStringLiteral(R"(\b(h2|hydrogen|wasserstoff|forming gas|formiergas|co(?!\.)|co2|carbon (mon|di)oxide|ch4|methane|nh3|ammonia|h2o|steam)\b(?![- ]?free))"));
    if (air.match(s).hasMatch()) return Atmosphere::Air;
    if (reactive.match(s).hasMatch()) return Atmosphere::Unknown;
    if (inert.match(s).hasMatch()) return Atmosphere::Inert;
    return Atmosphere::Unknown;
}

QString Run::kindName() const {
    if (hasMass() && hasHeatFlow()) return QStringLiteral("TGA + DSC");
    if (hasMass()) return QStringLiteral("TGA");
    if (hasHeatFlow()) return QStringLiteral("DSC");
    return QStringLiteral("no data");
}

namespace {

QString decode(const QByteArray &bytes) {
    if (auto enc = QStringConverter::encodingForData(bytes)) {
        QStringDecoder d(*enc);
        return d(bytes);
    }
    // UTF-16 without a byte order mark: text of ASCII characters has a zero in every other byte
    if (bytes.size() >= 4) {
        qsizetype zeroEven = 0, zeroOdd = 0;
        const qsizetype n = std::min<qsizetype>(bytes.size() & ~qsizetype(1), 4096);
        for (qsizetype i = 0; i < n; i += 2) zeroEven += bytes[i] == 0, zeroOdd += bytes[i + 1] == 0;
        // a few characters beyond U+00FF (U+0100 is 00 01) put a zero on the other side, too
        if (zeroOdd > n / 4 && zeroEven * 8 < zeroOdd) return QStringDecoder(QStringConverter::Utf16LE)(bytes);
        if (zeroEven > n / 4 && zeroOdd * 8 < zeroEven) return QStringDecoder(QStringConverter::Utf16BE)(bytes);
    }
    QStringDecoder utf8(QStringDecoder::Utf8);
    QString s = utf8(bytes);
    if (!utf8.hasError()) return s;
    return QString::fromLatin1(bytes);   // Windows exports: Latin-1 / cp1252
}

// splits one line; quotes protect separators; ' ' means any run of whitespace
QStringList split(const QString &line, QChar sep, int *rawFields = nullptr) {
    QStringList out;
    if (sep == u' ') {
        static const QRegularExpression ws(QStringLiteral("\\s+"));
        out = line.trimmed().split(ws, Qt::SkipEmptyParts);
    } else {
        QString cur;
        bool quoted = false;
        for (QChar c : line) {
            if (c == u'"') quoted = !quoted;
            else if (c == sep && !quoted) out << cur, cur.clear();
            else cur += c;
        }
        out << cur;
    }
    for (QString &f : out) f = f.trimmed();
    if (rawFields) *rawFields = int(out.size());   // before the trailing empty cells are dropped
    while (!out.isEmpty() && out.last().isEmpty()) out.removeLast();
    return out;
}

bool number(QString f, bool decComma, double *v) {
    if (f.isEmpty()) return false;
    if (decComma) f.replace(u',', u'.');
    bool ok = false;
    *v = f.toDouble(&ok);
    return ok && std::isfinite(*v);
}

bool numericFields(const QStringList &fields, bool decComma, QVector<double> *vals = nullptr) {
    if (fields.size() < 2) return false;
    if (vals) vals->clear();
    for (const QString &f : fields) {
        double v;
        if (!number(f, decComma, &v)) return false;
        if (vals) *vals << v;
    }
    return true;
}

struct Format {
    QChar sep;
    bool decComma;
    int fields = 0, lines = 0;
};

bool missingCell(const QString &f) {
    static const QRegularExpression missing(QStringLiteral(R"(^(|[-+]?nan|[-+]?inf(inity)?|n/?a|#n/a|-{1,3})$)"), QRegularExpression::CaseInsensitiveOption);
    return missing.match(f).hasMatch();
}

// A data row with a value missing (an empty cell, "NaN", "-"): 1 with NaN in its place (the trailing empty cells the
// split drops are added), 0 when it is no such row. It must have all the table's cells: a shorter row ("2,5", a block's
// number and size; a whitespace-separated row, whose columns shift) ends a block.
int gappedRow(const QStringList &fields, int rawFields, const Format &fmt, QVector<double> *vals) {
    if (rawFields != fmt.fields || fields.size() > fmt.fields) return 0;
    vals->clear();
    int numbers = 0;
    for (const QString &f : fields) {
        double v;
        if (number(f, fmt.decComma, &v)) *vals << v, ++numbers;
        else if (missingCell(f)) *vals << NAN;
        else return 0;
    }
    if (numbers < 1) return 0;
    while (vals->size() < fmt.fields) *vals << NAN;
    return numbers == fmt.fields ? 0 : 1;
}

// the separator and decimal mark under which most lines are rows of numbers with one common number of fields
Format guessFormat(const QStringList &lines) {
    const Format candidates[] = {{u'\t', false}, {u';', false}, {u',', false}, {u' ', false},
                                 {u'\t', true},  {u';', true},  {u' ', true}};
    Format best{u',', false};
    for (Format f : candidates) {
        std::map<int, int> count;
        for (const QString &l : lines) {
            const QStringList fl = split(l, f.sep);
            if (numericFields(fl, f.decComma)) ++count[int(fl.size())];
        }
        for (auto [n, c] : count)
            if (c > f.lines || (c == f.lines && n > f.fields)) f.lines = c, f.fields = n;
        if (f.lines > best.lines) best = f;
    }
    if (best.lines >= 5) return best;
    // too few complete rows: rows with a value missing ("NaN" in a column that is never filled) count, too
    for (Format f : candidates) {
        f.fields = f.lines = 0;
        std::map<int, int> count;
        for (const QString &l : lines) {
            int raw = 0, numbers = 0;
            const QStringList fl = split(l, f.sep, &raw);
            if (raw < 2) continue;
            bool cells = true;
            for (const QString &x : fl) {
                double v;
                if (number(x, f.decComma, &v)) ++numbers;
                else if (!missingCell(x)) cells = false;
            }
            if (cells && numbers >= 2) ++count[raw];
        }
        for (auto [n, c] : count)
            if (c > f.lines || (c == f.lines && n > f.fields)) f.lines = c, f.fields = n;
        if (f.lines > best.lines) best = f;
    }
    return best;
}

QString unitCode(QString u);
bool knownUnit(const QString &code) {
    static const QStringList known{"C", "K", "F", "s", "min", "h", "ms", "mg", "g", "ug", "%", "mW", "W", "W/g", "mW/g", "uV", "rate", "dtg"};
    return known.contains(code);
}

// the unit from the first bracket group that holds a known unit, its parts split at commas ("Heat Flow (W/g, exo up)",
// "Heat Flow (mW) (exo up)", "Time (min) (elapsed)"); otherwise the first group's first part; the name is the text
// before the first bracket
QString unitOf(QString name, QString *bare) {
    name = name.trimmed();
    QString unit;
    QStringList groups;
    int first = -1;
    for (int i = 0; i < name.size(); ++i) {
        const QChar c = name[i];
        if (c != u'(' && c != u'[') continue;
        const QChar close = c == u'(' ? u')' : u']';
        int depth = 0, j = i;
        for (; j < name.size(); ++j) {
            if (name[j] == c) ++depth;
            else if (name[j] == close && --depth == 0) break;
        }
        if (j >= name.size()) break;   // unbalanced: not a unit
        if (first < 0) first = i;
        groups << name.mid(i + 1, j - i - 1);
        i = j;
    }
    if (!groups.isEmpty()) {
        for (const QString &g : groups) {
            for (const QString &part : g.split(u',')) {
                if (knownUnit(unitCode(part))) {
                    unit = part;
                    break;
                }
            }
            if (!unit.isEmpty()) break;
        }
        if (unit.isEmpty()) unit = groups.first().section(u',', 0, 0);
        name = name.left(first).trimmed();
        if (name.endsWith(u'/')) name.chop(1);
    } else if (const int k = name.indexOf(u'/'); k > 0) {   // "Temp./°C", "Mass/%"
        unit = name.mid(k + 1);
        name = name.left(k);
    }
    *bare = name.trimmed().toLower();
    return unit.trimmed();
}

// a unit as a short code: C, K, s, min, h, ms, mg, g, ug, %, mW, W, W/g, uV, rate (K/min), dtg (%/min, mg/min, %/°C)
QString unitCode(QString u) {
    u = u.toLower().remove(u' ').remove(u'"');
    u.replace(QStringLiteral("µ"), QStringLiteral("u")).replace(QStringLiteral("μ"), QStringLiteral("u"));
    u.replace(QStringLiteral("â°"), QStringLiteral("°")).replace(QStringLiteral("deg"), QStringLiteral("°"))
        .replace(QStringLiteral("celsius"), QStringLiteral("°c"));
    if (u.isEmpty()) return {};
    if (u.contains(u'/')) {
        const QString a = u.section(u'/', 0, 0), b = u.section(u'/', 1);
        const QString bt = unitCode(b);
        const bool perTime = bt == QStringLiteral("min") || bt == QStringLiteral("s") || bt == QStringLiteral("h");
        if ((a == QStringLiteral("°c") || a == QStringLiteral("k") || a == QStringLiteral("c") || a == QStringLiteral("°f")) && perTime) return QStringLiteral("rate");
        if (a == QStringLiteral("%") || a == QStringLiteral("mg") || a == QStringLiteral("ug") || a == QStringLiteral("g"))
            if (perTime || b == QStringLiteral("°c") || b == QStringLiteral("c") || b == QStringLiteral("k")) return QStringLiteral("dtg");
        if ((a == QStringLiteral("w") && b == QStringLiteral("g")) || (a == QStringLiteral("mw") && b == QStringLiteral("mg")))
            return QStringLiteral("W/g");
        if (a == QStringLiteral("mw") && b == QStringLiteral("g")) return QStringLiteral("mW/g");
        if (a == QStringLiteral("uv") && b == QStringLiteral("mg")) return QStringLiteral("uV");
        return u;
    }
    if (u.endsWith(u'.')) u.chop(1);   // "min.", "sec."
    if (u == QStringLiteral("°c") || u == QStringLiteral("c") || u == QStringLiteral("°")) return QStringLiteral("C");
    if (u == QStringLiteral("k") || u == QStringLiteral("kelvin")) return QStringLiteral("K");
    if (u == QStringLiteral("°f") || u == QStringLiteral("fahrenheit")) return QStringLiteral("F");
    if (u == QStringLiteral("s") || u == QStringLiteral("sec") || u == QStringLiteral("secs") || u == QStringLiteral("second") ||
        u == QStringLiteral("seconds"))
        return QStringLiteral("s");
    if (u == QStringLiteral("min") || u == QStringLiteral("mins") || u == QStringLiteral("minute") || u == QStringLiteral("minutes"))
        return QStringLiteral("min");
    if (u == QStringLiteral("h") || u == QStringLiteral("hr") || u == QStringLiteral("hrs") || u == QStringLiteral("hour") ||
        u == QStringLiteral("hours"))
        return QStringLiteral("h");
    if (u == QStringLiteral("ms")) return QStringLiteral("ms");
    if (u == QStringLiteral("mg")) return QStringLiteral("mg");
    if (u == QStringLiteral("g")) return QStringLiteral("g");
    if (u == QStringLiteral("ug")) return QStringLiteral("ug");
    if (u == QStringLiteral("%") || u == QStringLiteral("wt%")) return QStringLiteral("%");
    if (u == QStringLiteral("mw")) return QStringLiteral("mW");
    if (u == QStringLiteral("w")) return QStringLiteral("W");
    if (u == QStringLiteral("uv")) return QStringLiteral("uV");
    return u;
}

enum class Role { None, Time, Temp, Mass, HeatFlow, Dtg, Rate, Segment };

bool has(const QString &s, std::initializer_list<const char *> words) {
    for (const char *w : words)
        if (s.contains(QLatin1String(w))) return true;
    return false;
}

bool isDifference(const QString &name) {
    static const QRegularExpression difference(QStringLiteral(R"(differen|\bdelta\b|δ)"));
    return difference.match(name).hasMatch();
}

Role roleOf(const QString &name, const QString &unit) {
    if (has(name, {"seg"})) return Role::Segment;
    // whole words: "Calibrated Mass" is no rate, "Heater Power" and "Heat Capacity" no heat flow
    static const QRegularExpression rateName(QStringLiteral(R"(\brate\b|heizrate)"));
    if (unit == QStringLiteral("rate") || rateName.match(name).hasMatch()) return Role::Rate;
    if (unit == QStringLiteral("dtg") || has(name, {"dtg", "deriv", "d(", "dm/dt", "dtga"})) return Role::Dtg;
    // a temperature difference (SDT, DTA: "Temperature Difference (°C/mg)") is not the temperature
    const bool tempLike = unit == QStringLiteral("C") || unit == QStringLiteral("K") || unit == QStringLiteral("F") || has(name, {"temp"});
    if (tempLike && isDifference(name)) return Role::None;
    if (unit == QStringLiteral("C") || unit == QStringLiteral("K") || unit == QStringLiteral("F")) return Role::Temp;
    if (unit == QStringLiteral("s") || unit == QStringLiteral("min") || unit == QStringLiteral("h") || unit == QStringLiteral("ms"))
        return Role::Time;
    if (unit == QStringLiteral("mW") || unit == QStringLiteral("W") || unit == QStringLiteral("W/g") || unit == QStringLiteral("mW/g") ||
        unit == QStringLiteral("uV"))
        return Role::HeatFlow;
    static const QRegularExpression hfName(QStringLiteral(R"(\bheat ?flow\b|\bdsc\b|wärmestrom|^hf$|^heat$)"));
    if (hfName.match(name).hasMatch()) return Role::HeatFlow;
    // humidity, purge gas and flows are never the sample's mass, whatever their unit (Humidity (%), Purge (%))
    static const QRegularExpression notMass(QStringLiteral(R"(humid|feucht|\brh\b|r\.h\.|purge|spül|gas|flow|fluss|durchfluss|pressure|druck)"));
    if (notMass.match(name).hasMatch()) return Role::None;
    if (unit == QStringLiteral("mg") || unit == QStringLiteral("g") || unit == QStringLiteral("ug")) return Role::Mass;
    // mass by its name only (a % column alone may be anything)
    static const QRegularExpression massName(QStringLiteral(R"(mass|weight|masse|gewicht|tga|\btg\b|\bwt\b)"));
    if (massName.match(name).hasMatch()) return Role::Mass;
    if (has(name, {"temp", "°c"}) || name == QStringLiteral("ts") || name == QStringLiteral("tr")) return Role::Temp;
    if (has(name, {"time", "zeit"}) || name == QStringLiteral("t")) return Role::Time;
    return Role::None;
}

bool isDelta(const QString &name) { return has(name, {"change", "loss", "verlust", "änderung", "delta"}); }

// absolute mass before a change or loss column; then mg before %
int massRank(const QString &name, const QString &code) { return (isDelta(name) ? 0 : 2) + (code == QStringLiteral("%") ? 0 : 1); }

// calibrated heat flow before µV, before no or an unknown unit
int hfRank(const QString &code) {
    if (code == QStringLiteral("mW") || code == QStringLiteral("W") || code == QStringLiteral("W/g") || code == QStringLiteral("mW/g")) return 2;
    return code == QStringLiteral("uV") ? 1 : 0;
}

int tempPreference(const QString &name) {
    if (has(name, {"program", "set", "reference", "furnace", "ofen", "tr"}) && !has(name, {"sample", "probe"})) return 0;
    if (has(name, {"sample", "probe", "ts"})) return 2;
    return 1;
}

void readMeta(const QString &line0, Run *run, Atmosphere *atm) {
    QString line = line0.trimmed();
    while (line.startsWith(u'#') || line.startsWith(u'"')) line.remove(0, 1);
    line = line.trimmed();
    const QString low = line.toLower();
    if (low.isEmpty()) return;
    if (low.contains(QStringLiteral("exo up")) || low.contains(QStringLiteral("endo down"))) run->exoUp = Stated::Yes;
    if (low.contains(QStringLiteral("exo down")) || low.contains(QStringLiteral("endo up"))) run->exoUp = Stated::No;
    static const QRegularExpression keySplit(QStringLiteral(R"(^([^:;=\t,]+?)\s*[:;=\t,]\s*(.*)$)"));
    static const QRegularExpression keyNum(QStringLiteral(R"(^([A-Za-z][A-Za-z ._/]*?)\s+(-?[0-9].*)$)"));
    QString key, value;
    if (auto m = keySplit.match(line); m.hasMatch()) key = m.captured(1).toLower(), value = m.captured(2);
    else if (auto n = keyNum.match(line); n.hasMatch()) key = n.captured(1).toLower(), value = n.captured(2);
    else return;
    const QString v = value.toLower();
    if (has(key, {"atmos", "gas", "purge", "spülgas", "atmosph"})) {
        if (const Atmosphere a = atmosphereFromName(value); a != Atmosphere::Unknown) *atm = a;
    } else if (has(key, {"blank", "buoyancy", "auftrieb", "leerkurve", "korrektur", "correction", "baseline"})) {
        // only an explicit yes or no (a number such as "Baseline: 0.05 mW" or "Temperature correction: 0.2 K" says nothing)
        static const QRegularExpression yes(QStringLiteral(R"(^[\s:;=,"]*(yes|on|true|subtracted|applied|corrected|ja)\b)")),
            no(QStringLiteral(R"(^[\s:;=,"]*(no|off|none|false|nein|not (subtracted|applied|corrected))\b)"));
        if (no.match(v).hasMatch()) run->blankCorrected = Stated::No;
        else if (yes.match(v).hasMatch()) run->blankCorrected = Stated::Yes;
    } else if (has(key, {"sample mass", "sample weight", "initial mass", "einwaage", "probenmasse"}) ||
               key == QStringLiteral("mass") || key == QStringLiteral("weight") || key == QStringLiteral("sample")) {
        // a mass unit is required, in the value or in the key ("SAMPLE MASS /mg")
        static const QRegularExpression num(QStringLiteral(R"(^[\s:;=,"]*(-?[0-9]+(?:[.,][0-9]+)?)\s*(mg|g|µg|ug)?[\s";,]*$)"));
        if (auto m = num.match(value); m.hasMatch()) {
            double x = m.captured(1).replace(u',', u'.').toDouble();
            QString bare;
            const QString unit = m.captured(2).isEmpty() ? unitCode(unitOf(key, &bare)) : unitCode(m.captured(2));
            if (unit != QStringLiteral("mg") && unit != QStringLiteral("g") && unit != QStringLiteral("ug")) return;
            if (unit == QStringLiteral("g")) x *= 1000;
            else if (unit == QStringLiteral("ug")) x /= 1000;
            if (x > 0) run->sampleMass = x;
        }
    }
}

}  // namespace

bool readText(const QString &path, Run *run, QString *error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("Cannot open %1: %2").arg(QFileInfo(path).fileName(), f.errorString());
        return false;
    }
    const QByteArray bytes = f.readAll();
    const QString name = QFileInfo(path).completeBaseName();
    bool ok;
    if (isTaQSeries(bytes)) {
        ok = readTaQSeries(bytes, name, run, error);
        // no binary data after the header: it may be a text table that only begins like such a file
        const qsizetype feed = bytes.indexOf('\f');
        if (!ok && (feed < 0 || bytes.indexOf('\0', feed) < 0)) {
            ok = readTextData(bytes, name, run, nullptr);
            if (ok && error) error->clear();
        }
        if (!ok) *run = Run{};
    } else if (isTaTrios(bytes)) {
        ok = readTaTrios(bytes, name, run, error);
    } else if (isXls(bytes)) {
        ok = readTaTriosXls(bytes, name, run, error);
    } else {
        ok = readTextData(bytes, name, run, error);
    }
    if (ok) run->path = path;
    return ok;
}

bool readTextData(const QByteArray &bytes, const QString &name, Run *run, QString *error) {
    *run = Run{};
    run->name = name;
    run->format = QStringLiteral("text");
    const QString text = decode(bytes);
    if (isTaQSeriesText(text)) return readTaQSeriesText(text, name, run, error);
    const QStringList lines = text.split(QRegularExpression(QStringLiteral("\r\n|\r|\n")));
    const Format fmt = guessFormat(lines);
    auto fail = [&](const QString &why) {
        if (error) *error = why;
        return false;
    };
    if (fmt.lines < 5) return fail(QStringLiteral("No table of numbers found in %1.").arg(name));

    // data rows, the header above the first one, and the lines before it (metadata)
    int first = -1;
    QVector<QVector<double>> rows;
    QVector<int> block;   // a block of rows ends at a line that is not a row (repeated header, "Segment 2", ...)
    int blockNo = 0;
    bool inData = false;
    QVector<double> vals;
    Atmosphere atm = Atmosphere::Unknown;
    // 2: a complete row of numbers, 1: a row with a value missing, 0: no data row
    auto rowAt = [&](int i, QVector<double> *v) {
        int raw = 0;
        const QStringList fl = split(lines[i], fmt.sep, &raw);
        if (fl.size() == fmt.fields && numericFields(fl, fmt.decComma, v)) return 2;
        return gappedRow(fl, raw, fmt, v);
    };
    QVector<double> next;
    for (int i = 0; i < lines.size(); ++i) {
        const int kind = rowAt(i, &vals);
        bool gapped = kind == 1 && inData;
        if (kind == 1 && !inData) {   // the first row of a block may lack a value (a derivative): the next line is a row
            int j = i + 1;
            while (j < lines.size() && lines[j].trimmed().isEmpty()) ++j;
            gapped = j < lines.size() && rowAt(j, &next) > 0;
        }
        if (kind == 2 || gapped) {
            // a row with an empty cell or "NaN" is not the end of a block; kept with NaN where the value is missing
            if (first < 0) first = i;
            rows << vals;
            block << blockNo;
            inData = true;
        } else {
            if (inData && !lines[i].trimmed().isEmpty()) ++blockNo, inData = false;

        }
    }
    // the header: the nearest line above with as many fields (a units row may sit between it and the data)
    QStringList names(fmt.fields), units(fmt.fields);
    int headerStart = first;   // the first line of the header (names, units): metadata lies above it
    {
        QStringList h1, h0;
        int k = first - 1;
        while (k >= 0 && lines[k].trimmed().isEmpty()) --k;
        if (k >= 0) h1 = split(lines[k], fmt.sep);
        if (k >= 0 && fmt.sep == u' ' && h1.size() != fmt.fields)   // names with spaces: columns apart by 2+ spaces or tabs
            h1 = lines[k].trimmed().split(QRegularExpression(QStringLiteral("\\s{2,}|\\t")), Qt::SkipEmptyParts);
        int k0 = k - 1;
        while (k0 >= 0 && lines[k0].trimmed().isEmpty()) --k0;
        if (k0 >= 0) h0 = split(lines[k0], fmt.sep);
        auto looksLikeUnits = [](const QStringList &l) {
            for (const QString &s : l) {
                const QString c = unitCode(QString(s).remove(u'[').remove(u']').remove(u'(').remove(u')'));
                if (!s.isEmpty() && c.isEmpty()) return false;
                if (!s.isEmpty() && !QStringList{"C", "K", "F", "s", "min", "h", "ms", "mg", "g", "ug", "%", "mW", "W", "W/g", "mW/g", "uV",
                                                 "rate", "dtg"}.contains(c)) return false;
            }
            return !l.isEmpty();
        };
        if (h1.size() == fmt.fields && looksLikeUnits(h1) && h0.size() == fmt.fields) {
            names = h0;
            for (int c = 0; c < fmt.fields; ++c) units[c] = QString(h1[c]).remove(u'[').remove(u']').remove(u'(').remove(u')');
            headerStart = k0;
        } else if (h1.size() == fmt.fields) {
            names = h1;
            headerStart = k;
        } else {
            return fail(QStringLiteral("The columns of %1 have no names: time, temperature, mass or heat flow cannot be told apart.").arg(name));
        }
    }
    for (int i = 0; i < headerStart; ++i) readMeta(lines[i], run, &atm);   // not the header itself ("T1 (°C)" is no mass)

    // roles
    QVector<Role> role(fmt.fields, Role::None);
    QStringList bare(fmt.fields), code(fmt.fields), raw(fmt.fields);
    int iT = -1, iTime = -1, iMass = -1, iHf = -1, iDtg = -1, iSeg = -1;
    for (int c = 0; c < fmt.fields; ++c) {
        const QString u = units[c].isEmpty() ? unitOf(names[c], &bare[c]) : (unitOf(names[c], &bare[c]), units[c]);
        raw[c] = u;
        code[c] = unitCode(u);
        role[c] = roleOf(bare[c], code[c]);
        // "Temperature (Difference) (°C)": the qualifier in brackets is not in the bare name
        if (role[c] == Role::Temp && isDifference(names[c].toLower())) role[c] = Role::None;
        // a time unit written out ("hr", "mins") makes a time column only under a time name ("Hold Duration (hr)" is none)
        if (role[c] == Role::Time && !has(bare[c], {"time", "zeit"}) && bare[c] != QStringLiteral("t")) {
            QString u0 = u.toLower().remove(u' ');
            if (u0.endsWith(u'.')) u0.chop(1);
            if (!QStringList{"s", "sec", "min", "h", "ms"}.contains(u0)) role[c] = Role::None;
        }
        switch (role[c]) {
        case Role::Temp:
            if (iT < 0 || tempPreference(bare[c]) > tempPreference(bare[iT])) iT = c;
            break;
        case Role::Time: if (iTime < 0) iTime = c; break;
        case Role::Mass:
            if (iMass < 0 || massRank(bare[c], code[c]) > massRank(bare[iMass], code[iMass])) iMass = c;
            break;
        case Role::HeatFlow:
            if (iHf < 0 || hfRank(code[c]) > hfRank(code[iHf])) iHf = c;
            break;
        case Role::Dtg: if (iDtg < 0) iDtg = c; break;
        case Role::Segment: if (iSeg < 0) iSeg = c; break;
        case Role::Rate: run->notes << QStringLiteral("Column \"%1\" (heating rate) not used: the rate is computed from time and temperature.").arg(names[c]); break;
        case Role::None: run->notes << QStringLiteral("Column \"%1\" not recognised; left out.").arg(names[c]); break;
        }
    }
    if (iT < 0) return fail(QStringLiteral("No temperature column found in %1 (looked for \"temp\", °C, K).").arg(name));
    if (iMass < 0 && iHf < 0) return fail(QStringLiteral("No mass or heat flow column found in %1.").arg(name));

    const double tOff = code[iT] == QStringLiteral("K") ? -273.15 : code[iT] == QStringLiteral("F") ? -32 : 0;
    const double tScale = code[iT] == QStringLiteral("F") ? 1 / 1.8 : 1;
    if (code[iT].isEmpty()) run->notes << QStringLiteral("Temperature unit not given; °C assumed.");
    double timeScale = 1;
    if (iTime >= 0) {
        const QString u = code[iTime];
        timeScale = u == QStringLiteral("min") ? 60 : u == QStringLiteral("h") ? 3600 : u == QStringLiteral("ms") ? 1e-3 : 1;
        if (u.isEmpty()) {
            timeScale = 60;
            run->notes << QStringLiteral("Time unit not given; minutes assumed.");
        }
    }
    // a row that is left out below (a value missing in a column used) says nothing about the mass convention either
    auto complete = [&](const QVector<double> &v) {
        for (int c : {iT, iTime, iMass, iHf, iSeg})
            if (c >= 0 && !std::isfinite(v[c])) return false;
        return true;
    };
    double massScale = 1, massOffset = 0, massSign = 1;
    if (iMass >= 0) {
        const QString u = code[iMass];
        run->massPercent = u == QStringLiteral("%");
        massScale = u == QStringLiteral("g") ? 1000 : u == QStringLiteral("ug") ? 1e-3 : 1;
        if (u.isEmpty()) {
            run->notes << QStringLiteral("Mass unit not given; mg assumed.");
        }
        if (run->massPercent && has(bare[iMass], {"loss", "verlust"})) {
            // a cumulative loss counts up from 0: mass = 100 − loss (a signed column, going negative, is a change)
            double last = 0;
            for (const QVector<double> &v : rows) if (complete(v)) last = v[iMass];
            if (last < 0) {
                massOffset = 100;
                run->notes << QStringLiteral("Mass loss in % given with a sign (negative = loss); 100 % added.");
            } else {
                massOffset = 100, massSign = -1;
                run->notes << QStringLiteral("Mass given as a loss in %; mass = 100 % − loss.");
            }
        } else if (run->massPercent && isDelta(bare[iMass])) {
            massOffset = 100;   // signed: negative = loss
            run->notes << QStringLiteral("Mass given as a change in %; mass = 100 % + change.");
        } else if (!run->massPercent && isDelta(bare[iMass])) {
            // a change or loss in mg: the mass needs the sample mass from the header
            const bool loss = has(bare[iMass], {"loss", "verlust"});
            double last = 0;
            for (const QVector<double> &v : rows) if (complete(v)) last = v[iMass];
            if (run->sampleMass > 0) {
                massOffset = run->sampleMass;
                massSign = loss && last >= 0 ? -1 : 1;
                run->notes << QStringLiteral("Mass given as a %1 in mg; added to the sample mass (%2 mg).")
                                  .arg(loss ? QStringLiteral("loss") : QStringLiteral("change")).arg(run->sampleMass, 0, 'f', 3);
            } else {
                run->notes << QStringLiteral("Column \"%1\" is a mass change, but the sample mass is not in the header; left out.").arg(names[iMass]);
                iMass = -1;
                if (iHf < 0) return fail(QStringLiteral("%1 gives the mass only as a change, without the sample mass.").arg(name));
            }
        }
    }
    double hfScale = 1;
    if (iHf >= 0) {
        const QString u = code[iHf];
        // normalised to mW (absolute) or W/g (per gram); µV and no unit stay uncalibrated
        const bool known = u == QStringLiteral("mW") || u == QStringLiteral("W") || u == QStringLiteral("W/g") || u == QStringLiteral("mW/g");
        run->heatFlowPerGram = u == QStringLiteral("W/g") || u == QStringLiteral("mW/g");
        run->heatFlowArbitrary = !known;
        if (u == QStringLiteral("W")) hfScale = 1000;
        if (u == QStringLiteral("mW/g")) hfScale = 1e-3;
        if (u.isEmpty() || u == QStringLiteral("uV")) {
            run->notes << QStringLiteral("Heat flow in %1: not calibrated, so no enthalpy.").arg(u.isEmpty() ? QStringLiteral("unknown units") : QStringLiteral("µV"));
        } else if (!known) {
            run->heatFlowUnknownUnit = raw[iHf];
            run->notes << QStringLiteral("Heat flow unit \"%1\" not known: no enthalpy.").arg(run->heatFlowUnknownUnit);
        }
        if (has(names[iHf].toLower(), {"exo up", "endo down"})) run->exoUp = Stated::Yes;
        if (has(names[iHf].toLower(), {"exo down", "endo up"})) run->exoUp = Stated::No;
    }
    if (iDtg >= 0) run->dtgUnit = units[iDtg].isEmpty() ? QString(names[iDtg]).section(u'(', 1).remove(u')') : units[iDtg];

    QVector<int> segIds;
    int gaps = 0;
    for (int r = 0; r < rows.size(); ++r) {
        const QVector<double> &v = rows[r];
        if (!complete(v)) {
            ++gaps;
            continue;
        }
        run->temp << (v[iT] + tOff) * tScale;
        if (iTime >= 0) run->time << v[iTime] * timeScale;
        if (iMass >= 0) run->mass << massSign * v[iMass] * massScale + massOffset;
        if (iHf >= 0) run->heatFlow << v[iHf] * hfScale;
        if (iDtg >= 0) run->dtgFile << v[iDtg];
        segIds << (iSeg >= 0 ? int(v[iSeg]) : block[r]);
    }
    if (gaps > 0) run->notes << QStringLiteral("%1 rows with a value missing left out.").arg(gaps);
    if (run->size() < 5) return fail(QStringLiteral("No table of numbers found in %1.").arg(name));
    if (iMass >= 0 && !run->massPercent && !(run->sampleMass > 0)) {
        run->sampleMass = run->mass.first();
        run->notes << QStringLiteral("Sample mass not in the header; the first mass (%1 mg) used.").arg(run->sampleMass, 0, 'f', 3);
    }
    const bool blocks = std::any_of(segIds.begin(), segIds.end(), [&](int id) { return id != segIds.first(); });
    detectSegments(run, blocks ? segIds : QVector<int>{});
    for (Segment &s : run->segments) s.atmosphere = atm;
    return true;
}

namespace {
// least-squares slope of y against x over [a, b)
double slope(const QVector<double> &x, const QVector<double> &y, int a, int b) {
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    const int n = b - a;
    if (n < 2) return NAN;
    for (int i = a; i < b; ++i) sx += x[i], sy += y[i], sxx += x[i] * x[i], sxy += x[i] * y[i];
    const double d = n * sxx - sx * sx;
    return d != 0 ? (n * sxy - sx * sy) / d : NAN;
}
}  // namespace

void detectSegments(Run *run, const QVector<int> &ids) {
    const int n = run->size();
    const QVector<Segment> old = run->segments;
    run->segments.clear();
    if (n == 0) return;
    QVector<QPair<int, int>> ranges;
    if (ids.size() == n) {
        int a = 0;
        for (int i = 1; i <= n; ++i)
            if (i == n || ids[i] != ids[a]) ranges << qMakePair(a, i), a = i;
    }
    run->segmentsFromFile = !ranges.isEmpty();
    QVector<SegmentType> type;
    if (ranges.isEmpty()) {
        // local rate of the temperature programme, classified; short runs merged into their neighbours
        QVector<double> x(n);
        const bool timed = run->hasTime();
        for (int i = 0; i < n; ++i) x[i] = timed ? run->time[i] / 60 : i;
        int half = 3;
        double tol = 0.1;   // K/min
        if (timed && n > 1) {
            const double dt = (run->time.last() - run->time.first()) / (n - 1);
            half = int(std::clamp(30 / std::max(dt, 1e-9), 2.0, double(std::clamp(n / 20, 2, 1000))));   // the limit keeps very dense data fast
        } else {
            QVector<double> d;
            for (int i = 1; i < n; ++i) d << std::abs(run->temp[i] - run->temp[i - 1]);
            std::sort(d.begin(), d.end());
            tol = d.isEmpty() ? 0 : 0.1 * d[std::min(int(d.size()) - 1, int(d.size() * 0.9))];
        }
        QVector<SegmentType> lab(n);
        for (int i = 0; i < n; ++i) {
            const double r = slope(x, run->temp, std::max(0, i - half), std::min(n, i + half + 1));
            lab[i] = !std::isfinite(r) || std::abs(r) < tol ? SegmentType::Isothermal : r > 0 ? SegmentType::Heating : SegmentType::Cooling;
        }
        const int minLen = std::max(5, timed ? 0 : n / 100);
        QVector<QPair<int, int>> rr;
        QVector<SegmentType> tt;
        for (int a = 0; a < n;) {
            int b = a;
            while (b < n && lab[b] == lab[a]) ++b;
            // a short run is a blip of the rate estimate, unless the temperature really moves (a fast ramp)
            const bool smallSpan = std::abs(run->temp[b - 1] - run->temp[a]) < 2;
            const bool shortRun = smallSpan && ((b - a) < minLen || (timed && run->time[b - 1] - run->time[a] < 60));
            if (shortRun && !rr.isEmpty()) rr.last().second = b;
            else if (!rr.isEmpty() && tt.last() == lab[a]) rr.last().second = b;
            else rr << qMakePair(a, b), tt << lab[a];
            a = b;
        }
        // a short first run merged forward
        if (rr.size() > 1 && rr[0].second - rr[0].first < minLen && std::abs(run->temp[rr[0].second - 1] - run->temp[0]) < 2) {
            rr[1].first = 0;
            rr.removeFirst(), tt.removeFirst();
        }
        ranges = rr;
        type = tt;
    }
    QVector<double> minutes(run->time);
    for (double &t : minutes) t /= 60;
    for (int k = 0; k < ranges.size(); ++k) {
        Segment s;
        s.begin = ranges[k].first, s.end = ranges[k].second;
        s.tStart = run->temp[s.begin], s.tEnd = run->temp[s.end - 1];
        if (run->hasTime()) s.rate = slope(minutes, run->temp, s.begin, s.end);
        if (k < type.size()) s.type = type[k];
        else {   // from the file's segments: by the overall change
            const double dT = s.tEnd - s.tStart, dur = run->hasTime() ? (run->time[s.end - 1] - run->time[s.begin]) / 60 : NAN;
            const bool iso = std::isfinite(s.rate) ? std::abs(s.rate) < 0.1 : std::abs(dT) < 1;
            s.type = iso ? SegmentType::Isothermal : dT > 0 ? SegmentType::Heating : SegmentType::Cooling;
            (void)dur;
        }
        if (s.type == SegmentType::Isothermal && std::isfinite(s.rate)) s.rate = 0;
        if (old.size() == ranges.size()) s.atmosphere = old[k].atmosphere;
        run->segments << s;
    }
}

int mainHeating(const Run &r) {
    int best = -1;
    double span = 0;
    for (int k = 0; k < r.segments.size(); ++k) {
        const Segment &s = r.segments[k];
        if (s.type == SegmentType::Heating && s.tEnd - s.tStart > span) span = s.tEnd - s.tStart, best = k;
    }
    return best;
}

}  // namespace thermal
