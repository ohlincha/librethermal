#include "core/ta_trios.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QtEndian>
#include <cstring>

namespace thermal {

namespace {

constexpr int kFileVersion = 14;
constexpr int kHeadBytes = 7;             // of a chunk: tag (2), version (1), length (4)
constexpr qsizetype kFileTailBytes = 16;  // after the outermost chunk
constexpr quint32 kMaxHeaderTexts = 1000, kMaxSignals = 64, kMaxSteps = 1000, kMaxProperties = 1000;
constexpr int kMaxShown = 500;            // characters of a header text that are kept
constexpr double kKgToMg = 1e6;           // the file names no unit for its arrays; see docs/ta-trios.md
constexpr double kMinMass = 1e-3, kMaxMass = 2000;  // mg: outside this the unit is not kg (the balance of a TGA carries about 1 g)
constexpr double kLargeMass = 200;        // mg: 0.2 mg and more in a file in g would look like this: mentioned
constexpr double kMassFactor = 2;         // first weight against the stated sample mass: refused beyond this,
constexpr double kMassTolerance = 0.05;   // mentioned beyond this
constexpr double kOvershoot = 100;        // °C above the end of a ramp
constexpr double kReached = 20;           // °C: a ramp that ends this close to its target confirms the unit
constexpr double kWarmStart = 250;        // °C: a run that begins above this may be one in kelvin from room temperature
constexpr double kKelvinMatch = 10;       // °C around the difference of 273.15
constexpr qsizetype kMaxSignalText = 10000, kMaxMethodText = 1000000;   // characters
constexpr double kRateTolerance = 0.2;    // measured heating rate against the method's

enum Tag : quint16 {
    TagHeaderList = 0x2014, TagHeader = 0x2508, TagFile = 0x2500, TagContent = 0x35f1, TagData = 0x2102, TagSteps = 0x2108,
    TagStep = 0x2103, TagArrays = 0x2104, TagSignal = 0x2100, TagInfo = 0x21f2, TagEmpty = 0x2110,
    TagProperties = 0x2011, TagPropertyList = 0x2010, TagProperty = 0x2002, TagValue = 0x2007, TagTyped = 0x2006
};

// properties of a step, by their identifiers
const char kStepName[] = "caab67d4c226fa4a8ce723e95909709d";
const char kSampleMass[] = "b96e4b2ca7fdaa4f802e465430223da1";
const char kStepStart[] = "a460953bb92a0c4ea7a9260d925b0417";

struct Bad {   // thrown inside this file only
    QString what;
};

// A bounded part of the file. Every read is checked against its end.
struct Part {
    const char *p = nullptr, *end = nullptr;
    int version = 0;

    qsizetype left() const { return end - p; }
    const char *take(qsizetype n) {
        if (n < 0 || n > left()) throw Bad{QStringLiteral("a length goes beyond the part it belongs to")};
        const char *q = p;
        p += n;
        return q;
    }
    quint8 u8() { return quint8(*take(1)); }
    quint32 u32() { return qFromLittleEndian<quint32>(take(4)); }
    QByteArray id() { return QByteArray(take(16), 16).toHex(); }
    QString text() {   // length in groups of 7 bits, then UTF-8
        quint32 n = 0;
        for (int shift = 0;; shift += 7) {
            if (shift > 21) throw Bad{QStringLiteral("a text has an impossible length")};
            const quint8 c = u8();
            n |= quint32(c & 0x7f) << shift;
            if (c < 0x80) break;
        }
        const char *q = take(n);
        return QString::fromUtf8(q, n);
    }
    void zeros(qsizetype n) {
        for (const char *q = take(n); n > 0; --n, ++q)
            if (*q != 0) throw Bad{QStringLiteral("a value that was always zero is not")};
    }
    bool at(Tag tag) const {   // a whole chunk with this tag starts here
        if (left() < kHeadBytes + 2 || qFromLittleEndian<quint16>(p) != tag) return false;
        const quint32 n = qFromLittleEndian<quint32>(p + 3);
        return n <= quint64(left() - kHeadBytes - 2) && p[kHeadBytes + n] == 1 && p[kHeadBytes + n + 1] == 0;
    }
    Part chunk(Tag tag, int version) {
        if (!at(tag)) throw Bad{QStringLiteral("part %1 is not where it belongs").arg(int(tag), 4, 16, QLatin1Char('0'))};
        const int v = quint8(p[2]);
        if (v != version) throw Bad{QStringLiteral("part %1 has version %2, not %3").arg(int(tag), 4, 16, QLatin1Char('0')).arg(v).arg(version)};
        const qsizetype n = qFromLittleEndian<quint32>(p + 3);
        Part c{p + kHeadBytes, p + kHeadBytes + n, v};
        p += kHeadBytes + n + 2;
        return c;
    }
    void finished() const {
        if (p != end) throw Bad{QStringLiteral("a part holds more than is known")};
    }
};

struct Array {
    QByteArray id;
    bool measured = false;   // not a derived signal
    quint32 count = 0;
    const char *values = nullptr;   // count float32, or null
    double at(quint32 i) const {
        const quint32 u = qFromLittleEndian<quint32>(values + 4 * qsizetype(i));
        float v;
        std::memcpy(&v, &u, sizeof v);
        return v;
    }
};

struct Step {
    QString name;
    double sampleMass = NAN, start = NAN;   // kg, s
    QVector<Array> arrays;                  // the measured signals, in the file's order
};

Array readSignal(Part s) {
    Array a;
    a.id = s.id();
    if (s.u32() != 1 || s.u8() != 1) throw Bad{QStringLiteral("a signal of an unknown kind")};
    a.measured = s.u32() == 0;
    if (!a.measured) return a;   // the place of a calculated signal, without values
    s.chunk(TagInfo, 1);
    a.count = s.u32();
    const int stored = s.u8();
    if (stored == 1) {
        s.chunk(TagEmpty, 1);
        if (s.u32() != a.count) throw Bad{QStringLiteral("a signal gives two numbers of points")};
        if (a.count > quint64(s.left() / 4)) throw Bad{QStringLiteral("a signal has more points than fit into the file")};
        a.values = s.take(qsizetype(a.count) * 4);
    } else if (stored != 0) {
        throw Bad{QStringLiteral("a signal of an unknown kind")};
    }
    const int calculated = s.u8();   // 1: calculated from the others (the derivative of the weight)
    if (calculated > 1) throw Bad{QStringLiteral("a signal of an unknown kind")};
    a.measured = calculated == 0;
    s.zeros(2);
    s.finished();
    return a;
}

void readProperties(Part outer, Step *step) {
    Part list = outer.chunk(TagPropertyList, 1);
    list.id();
    const quint32 n = list.u32();
    if (n > kMaxProperties) throw Bad{QStringLiteral("an impossible number of properties")};
    for (quint32 i = 0; i < n; ++i) {
        Part prop = list.chunk(TagProperty, 4);
        const QByteArray id = prop.id();
        if (id != kStepName && id != kSampleMass && id != kStepStart) continue;
        prop.take(32);
        if (prop.u8() != 1) continue;   // no value
        Part value = prop.chunk(TagValue, 1);
        value.zeros(1);
        Part typed = value.chunk(TagTyped, 1);
        const quint32 type = typed.u32();
        typed.u32();
        if (id == kStepName && type == 4) {
            step->name = typed.text().left(kMaxShown);
        } else if (id != kStepName && type == 2) {
            const quint64 u = qFromLittleEndian<quint64>(typed.take(8));
            double v;
            std::memcpy(&v, &u, sizeof v);
            (id == kSampleMass ? step->sampleMass : step->start) = v;
        } else {
            throw Bad{QStringLiteral("a property of an unknown type")};
        }
    }
}

Step readStep(Part s) {
    Step step;
    s.id();
    s.zeros(16);
    s.chunk(TagInfo, 1);
    readProperties(s.chunk(TagProperties, 2), &step);
    s.chunk(Tag(0x21f3), 1);
    Part arrays = s.chunk(TagArrays, 4);
    arrays.take(32);
    const quint32 n = arrays.u32();
    if (n > kMaxSignals) throw Bad{QStringLiteral("an impossible number of signals")};
    for (quint32 i = 0; i < n; ++i)
        if (const Array a = readSignal(arrays.chunk(TagSignal, 6)); a.measured) step.arrays << a;
    arrays.chunk(Tag(0x2109), 1);   // it follows the last signal; the rest of the set is not used
    s.zeros(3);
    const int more = s.u8();   // a second set (derived values), not used
    if (more == 1) s.chunk(TagArrays, 4);
    else if (more != 0) throw Bad{QStringLiteral("a method step of an unknown kind")};
    s.zeros(2);
    s.finished();
    return step;
}

double number(const QString &s) { return QString(s).replace(u',', u'.').toDouble(); }

// a ramp as the method states it, in °C/min and °C
bool rampOf(const QString &step, double *rate, double *target) {
    static const QRegularExpression ramp(QStringLiteral(R"(^Ramp\s+([0-9]+(?:[.,][0-9]+)?)\s*(°C|°F|K)/min\s+to\s+(-?[0-9]+(?:[.,][0-9]+)?)\s*(°C|°F|K)$)"),
                                         QRegularExpression::CaseInsensitiveOption);
    const auto r = ramp.match(step);
    if (!r.hasMatch()) return false;
    const QString rateUnit = r.captured(2).toUpper(), unit = r.captured(4).toUpper();
    *rate = number(r.captured(1)) / (rateUnit == QStringLiteral("°F") ? 1.8 : 1);
    const double x = number(r.captured(3));
    *target = unit == QStringLiteral("K") ? x - 273.15 : unit == QStringLiteral("°F") ? (x - 32) / 1.8 : x;
    return true;
}

// the slope of the middle half of a step, K/min
double middleRate(const Array &t, const Array &T) {
    const quint32 a = t.count / 4, b = t.count - 1 - t.count / 4;
    return b > a && t.at(b) > t.at(a) ? (T.at(b) - T.at(a)) / (t.at(b) - t.at(a)) * 60 : NAN;
}

// The gases the method names for its channels. A step that changes the gas in a way we do not know gives an empty name.
QStringList gasesNamed(const QStringList &method) {
    static const QRegularExpression channel(QStringLiteral(R"(\bchannel\s+\w+\s*\(([^()]*)\))"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression mention(QStringLiteral(R"(\b(gas|channel|blend)\b)"), QRegularExpression::CaseInsensitiveOption);
    QStringList gases;
    for (const QString &s : method) {
        int named = 0;
        for (auto it = channel.globalMatch(s); it.hasNext(); ++named) gases << it.next().captured(1).trimmed();
        // besides those named, another gas or channel without a name
        static const QRegularExpression other(QStringLiteral(R"(\b(gas|channel)\b)"), QRegularExpression::CaseInsensitiveOption);
        if (named == 0 ? mention.match(s).hasMatch() : QString(s).remove(channel).contains(other)) gases << QString();
    }
    gases.removeDuplicates();
    return gases;
}

}  // namespace

QStringList triosGases(const QString &step) {
    static const QRegularExpression blend(QStringLiteral(R"(^\s*Blend\s+Channel\s+\w+\s*\(([^()]*)\)\s+at\s+([0-9]+(?:[.,][0-9]+)?)\s*%\s+with\s+Channel\s+\w+\s*\(([^()]*)\)\s*$)"),
                                          QRegularExpression::CaseInsensitiveOption);
    if (const auto m = blend.match(step); m.hasMatch()) {
        const double percent = number(m.captured(2));
        if (percent == 0) return {m.captured(3).trimmed()};
        if (percent == 100) return {m.captured(1).trimmed()};
    }
    return gasesNamed({step});
}

bool isTaTrios(const QByteArray &b) {
    if (b.size() < 3 * kHeadBytes) return false;
    auto tag = [&](qsizetype p) { return qFromLittleEndian<quint16>(b.constData() + p); };
    return tag(0) == TagFile && tag(kHeadBytes) == TagHeader && tag(2 * kHeadBytes) == TagHeaderList;
}

bool readTaTrios(const QByteArray &bytes, const QString &name, Run *run, QString *error) {
    *run = Run{};
    auto fail = [&](const QString &why) {
        *run = Run{};
        if (error) *error = why;
        return false;
    };
    auto damaged = [&](const QString &what) {
        return fail(QStringLiteral("%1 is damaged or has an unknown layout: %2.").arg(name, what));
    };
    if (!isTaTrios(bytes)) return fail(QStringLiteral("%1 is not a TA Instruments TRIOS data file.").arg(name));
    if (const int v = quint8(bytes[2]); v != kFileVersion)
        return fail(QStringLiteral("%1 is a TRIOS file of a version that cannot be read (%2; only %3 is known); export it as text from TRIOS.").arg(name).arg(v).arg(kFileVersion));
    const qint64 expected = qint64(qFromLittleEndian<quint32>(bytes.constData() + 3)) + kHeadBytes + 2 + kFileTailBytes;
    if (bytes.size() < expected) return fail(QStringLiteral("%1 is incomplete: %2 of %3 bytes.").arg(name).arg(bytes.size()).arg(expected));
    if (bytes.size() > expected) return damaged(QStringLiteral("it is longer than its header says"));

    QHash<QString, QString> header;
    QVector<Step> steps;
    try {
        Part all{bytes.constData(), bytes.constData() + bytes.size()};
        Part file = all.chunk(TagFile, kFileVersion);
        Part head = file.chunk(TagHeader, 2);
        Part list = head.chunk(TagHeaderList, 1);
        const quint32 n = list.u32();
        if (n > kMaxHeaderTexts) throw Bad{QStringLiteral("an impossible number of header texts")};
        for (quint32 i = 0; i < n; ++i) {
            const QString key = list.text().toLower();
            header.insert(key, list.text().trimmed());
        }
        list.finished();
        // a preview picture follows in head: not read
        if (file.u8() != 1) throw Bad{QStringLiteral("it holds no measurement")};
        Part content = file.chunk(TagContent, 6);
        Part data = content.chunk(TagData, 3);
        data.id();
        data.chunk(TagInfo, 1);
        data.chunk(TagProperties, 2);
        data.chunk(Tag(0x21f3), 1);
        if (data.u8() != 1) throw Bad{QStringLiteral("a measurement of an unknown kind")};
        data.chunk(Tag(0x3050), 1);
        data.zeros(3);
        Part stepList = data.chunk(TagSteps, 1);
        const quint32 stepCount = stepList.u32();
        if (stepCount > kMaxSteps) throw Bad{QStringLiteral("an impossible number of method steps")};
        for (quint32 i = 0; i < stepCount; ++i) steps << readStep(stepList.chunk(TagStep, 6));
        stepList.finished();
    } catch (const Bad &bad) {
        return damaged(bad.what);
    }

    // the signals: the header names them in the order of the arrays
    if (header.value(QStringLiteral("proceduresignals")).size() > kMaxSignalText || header.value(QStringLiteral("proceduresegments")).size() > kMaxMethodText)
        return damaged(QStringLiteral("a header text is impossibly long"));
    QStringList names = header.value(QStringLiteral("proceduresignals")).split(u';', Qt::SkipEmptyParts);
    for (QString &s : names) s = s.trimmed().toLower();
    if (names.isEmpty()) return damaged(QStringLiteral("the header names no signals"));
    const int iTime = int(names.indexOf(QStringLiteral("time"))), iTemp = int(names.indexOf(QStringLiteral("temperature"))),
              iMass = int(names.indexOf(QStringLiteral("weight")));
    if (iTime < 0) return fail(QStringLiteral("%1 has no time signal.").arg(name));
    if (iTemp < 0) return fail(QStringLiteral("%1 has no temperature signal.").arg(name));
    if (iMass < 0) return fail(QStringLiteral("%1 has no weight signal; of the TRIOS files only those of a TGA can be read.").arg(name));

    for (int i : {iTime, iTemp, iMass})   // other names do repeat
        if (names.count(names[i]) > 1) return fail(QStringLiteral("%1 has more than one signal named \"%2\"; which one to use is not known.").arg(name, names[i]));

    QVector<int> ids;
    double previous = 0;
    bool unitConfirmed = false, likeKelvin = false;
    for (int k = 0; k < steps.size(); ++k) {
        const Step &s = steps[k];
        const QString which = QStringLiteral("method step %1").arg(k + 1);
        if (s.arrays.size() != names.size())
            return damaged(QStringLiteral("the header names %1 signals, %2 has %3").arg(names.size()).arg(which).arg(s.arrays.size()));
        const Array &t = s.arrays[iTime], &T = s.arrays[iTemp], &m = s.arrays[iMass];
        for (const Array &a : s.arrays) {
            if (a.id != steps[0].arrays[&a - s.arrays.constData()].id) return damaged(QStringLiteral("the signals of %1 are in another order").arg(which));
            if (a.count != t.count || (a.count > 0 && !a.values)) return damaged(QStringLiteral("the signals of %1 have different lengths").arg(which));
        }
        if (t.count == 0) continue;   // nothing was stored in this step
        for (quint32 i = 0; i < t.count; ++i) {
            const double x = t.at(i), y = T.at(i), z = m.at(i) * kKgToMg;
            const QString where = QStringLiteral("point %1 of %2").arg(i + 1).arg(which);
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return damaged(where + QStringLiteral(" is not a number"));
            if (x < previous) return damaged(where + QStringLiteral(" goes back in time"));
            if (y < -273.15 || y > 3000) return damaged(where + QStringLiteral(" has an impossible temperature"));
            if (std::abs(z) > kMaxMass) return damaged(where + QStringLiteral(" has an impossible weight"));
            previous = x;
            run->time << x;
            run->temp << y;
            run->mass << z;
            ids << k;
        }
        // the file names no units: what it says about the step has to agree with them
        const double interval = t.count > 1 ? (t.at(t.count - 1) - t.at(0)) / (t.count - 1) : 0;
        if (std::isfinite(s.start) && std::abs(t.at(0) - s.start) > std::max(1.0, 1.5 * interval))
            return damaged(QStringLiteral("the time of %1 does not begin at the stated start").arg(which));
        if (double stated = 0, target = 0; rampOf(s.name, &stated, &target)) {
            const double first = T.at(0), last = T.at(t.count - 1), rate = std::abs(middleRate(t, T));
            const bool cooling = target < first;
            // a fast ramp lags behind its programme, and a furnace cools slower than stated as it nears room temperature
            const bool fits = std::abs(rate - stated) <= kRateTolerance * stated || (cooling && rate < stated);
            if (t.count >= 20 && stated > 0 && stated <= 50 && !fits)
                return damaged(QStringLiteral("the temperature of %1 changes by %2 °C/min, not by the stated %3").arg(which).arg(rate, 0, 'g', 3).arg(stated, 0, 'g', 3));
            // kelvin would end 273 degrees too high
            if (last > std::max(target, first) + kOvershoot) return damaged(QStringLiteral("the temperature of %1 goes far beyond the stated %2 °C").arg(which).arg(target));
            if (std::abs(last - target) <= kReached && run->temp.first() < kWarmStart) unitConfirmed = true;
            if (std::abs(last - target - 273.15) <= kKelvinMatch) likeKelvin = true;   // or stopped early: decided below
        }
        if (!(run->sampleMass > 0) && s.sampleMass > 0) run->sampleMass = s.sampleMass * kKgToMg;
    }
    if (run->size() < 5) return fail(QStringLiteral("%1 holds fewer than five measured points.").arg(name));

    if (!unitConfirmed && likeKelvin) return damaged(QStringLiteral("a ramp ends 273 degrees above its stated temperature, as if the unit were kelvin"));
    if (!unitConfirmed)
        run->notes << QStringLiteral("The file does not name the temperature unit; °C is assumed. The ramps of the method could not confirm it.");

    const double m0 = run->mass.first();
    if (!(m0 >= kMinMass)) return damaged(QStringLiteral("the first weight is %1 mg").arg(m0, 0, 'g', 3));
    if (m0 > kLargeMass) run->notes << QStringLiteral("The first weight is %1 mg, much for a TGA. The file does not name the unit; kg is assumed.").arg(m0, 0, 'f', 1);
    if (!(run->sampleMass > 0)) {
        run->sampleMass = m0;
        run->notes << QStringLiteral("Sample mass not in the file; the first weight (%1 mg) used.").arg(m0, 0, 'f', 3);
    } else if (m0 > kMassFactor * run->sampleMass || m0 * kMassFactor < run->sampleMass) {
        return damaged(QStringLiteral("the first weight (%1 mg) does not fit the sample mass (%2 mg)").arg(m0, 0, 'g', 4).arg(run->sampleMass, 0, 'g', 4));
    } else if (std::abs(m0 - run->sampleMass) > kMassTolerance * run->sampleMass) {
        run->notes << QStringLiteral("The file gives a sample mass of %1 mg, the first weight is %2 mg.").arg(run->sampleMass, 0, 'f', 3).arg(m0, 0, 'f', 3);
    }

    // what the header states
    const auto text = [&](const char *key) { return header.value(QLatin1String(key)).left(kMaxShown); };
    run->name = name;
    run->format = QStringLiteral("TA Instruments TRIOS");
    run->sample = text("samplename");
    run->instrument = text("instrumenttype");
    const QString method = header.value(QStringLiteral("proceduresegments"));
    run->method = method.isEmpty() ? text("procedurename") : method.left(4 * kMaxShown);
    run->measured = text("rundate");
    if (names.contains(QStringLiteral("heat flow"))) run->notes << QStringLiteral("The heat flow is left out: its unit in TRIOS files is not known.");

    // the purge gas, only as the method names it; the atmosphere only when every channel it names has the same kind
    QStringList gases = gasesNamed(method.split(u';'));
    QSet<Atmosphere> kinds;
    for (QString &g : gases) {
        kinds.insert(atmosphereFromName(g));
        if (g.isEmpty()) g = QStringLiteral("a gas that is not named");
    }
    run->purgeGas = gases.join(QStringLiteral(" and "));
    if (kinds.size() > 1) run->notes << QStringLiteral("The method names more than one purge gas (%1); enter the atmosphere of each segment.").arg(run->purgeGas);
    detectSegments(run, ids);
    for (Segment &s : run->segments)   // a hold as the method states it, though the furnace still settles
        if (steps[ids[s.begin]].name.startsWith(QStringLiteral("Isothermal"), Qt::CaseInsensitive)) s.type = SegmentType::Isothermal, s.rate = 0;
    if (kinds.size() == 1)
        for (Segment &s : run->segments) s.atmosphere = *kinds.begin();
    return true;
}

}  // namespace thermal
