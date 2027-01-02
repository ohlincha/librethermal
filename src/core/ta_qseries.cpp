#include "core/ta_qseries.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QtEndian>
#include <algorithm>
#include <cstring>

namespace thermal {

namespace {

constexpr qsizetype kMaxHeaderBytes = 1 << 20;
constexpr int kMaxSignals = 64;
constexpr int kStepRecordBytes = 20;     // one record per method step after the data
constexpr double kEndMarker = -100;      // first column of the row that ends the data
constexpr double kGasMarker = -3;        // first column of a row that says which gas was selected
constexpr int kMaxShown = 200;           // characters of a header line that are kept
constexpr double kSizeTolerance = 0.05;  // header size against the first weight, before it is mentioned

float f32(const char *p) {
    const quint32 u = qFromLittleEndian<quint32>(p);
    float v;
    std::memcpy(&v, &u, sizeof v);
    return v;
}

// UTF-16LE, whatever the alignment of p
QString utf16(const char *p, qsizetype bytes) {
    QString s;
    s.reserve(bytes / 2);
    for (qsizetype i = 0; i + 1 < bytes; i += 2) s += QChar(qFromLittleEndian<quint16>(p + i));
    return s;
}

bool hasUtf16Mark(const QByteArray &b) { return b.startsWith("\xff\xfe"); }

// where the header's form feed is (it follows a line end), or -1
qsizetype headerEnd(const QByteArray &b) {
    const qsizetype n = std::min<qsizetype>(b.size(), kMaxHeaderBytes);
    for (qsizetype i = 4; i + 1 < n; i += 2)
        if (b[i] == '\f' && b[i + 1] == 0 && b[i - 2] == '\n' && b[i - 1] == 0) return i;
    return -1;
}

const QRegularExpression &lineEnd() {
    static const QRegularExpression re(QStringLiteral("\r\n|\r|\n"));
    return re;
}

struct Signal {
    QString name, unit;   // lower case name; unit without spaces, "u" for micro, its case kept (mW is not MW)
    QString text;         // as in the file
};

Signal signalOf(const QString &text) {
    Signal s;
    s.text = text;
    static const QRegularExpression re(QStringLiteral(R"(^(.*?)\s*\(([^()]*)\)\s*$)"));
    if (const auto m = re.match(text); m.hasMatch()) s.name = m.captured(1), s.unit = m.captured(2);
    else s.name = text;
    s.name = s.name.simplified().toLower();
    s.unit.remove(u' ');
    s.unit.replace(QChar(0x00b5), u'u').replace(QChar(0x03bc), u'u');
    return s;
}

// factor to mg; 0 when the unit is not a mass
double toMg(const QString &unit) {
    return unit == QStringLiteral("mg") ? 1 : unit == QStringLiteral("ug") ? 1e-3 : unit == QStringLiteral("g") ? 1e3 : 0;
}

struct Header {
    QHash<QString, QString> first;          // key (lower case) -> value of its first line
    QStringList method;                     // the OrgMethod lines, without their numbers
    QHash<int, QString> gas;                // "Xcomment Gas1: Nitrogen 100.0 ml/min"
    QHash<int, QString> signalText;
    int nsig = 0;
    QString problem;

    explicit Header(const QStringList &lines) {
        static const QRegularExpression keyValue(QStringLiteral(R"(^(\S+)\s*(.*)$)"));
        static const QRegularExpression gasLine(QStringLiteral(R"(^gas\s*(\d)\s*:\s*(.*)$)"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression step(QStringLiteral(R"(^\d+\s*:\s*(.*)$)"));
        static const QRegularExpression sig(QStringLiteral(R"(^sig(\d{1,3})$)"));
        for (const QString &line : lines) {
            const auto m = keyValue.match(line.trimmed());
            if (!m.hasMatch()) continue;
            const QString key = m.captured(1).toLower(), value = m.captured(2).trimmed().left(kMaxShown);
            if (key == QStringLiteral("xcomment")) {
                if (const auto g = gasLine.match(value); g.hasMatch()) gas.insert(g.captured(1).toInt(), g.captured(2).trimmed());
            } else if (key == QStringLiteral("orgmethod")) {
                const auto s = step.match(value);
                method << (s.hasMatch() ? s.captured(1) : value);
            } else if (const auto s = sig.match(key); s.hasMatch()) {
                const int k = s.captured(1).toInt();
                if (signalText.contains(k) && signalText[k] != value) problem = QStringLiteral("names signal %1 twice").arg(k);
                signalText.insert(k, value);
            } else if (key == QStringLiteral("nsig")) {
                bool ok = false;
                const int n = value.toInt(&ok);
                if (!ok || n < 1 || n > kMaxSignals || (nsig > 0 && nsig != n)) problem = QStringLiteral("gives no usable number of signals");
                else nsig = n;
            } else if (!first.contains(key)) {
                first.insert(key, value);
            }
        }
        if (!problem.isEmpty()) return;
        if (nsig == 0) problem = QStringLiteral("gives no usable number of signals");
        else if (signalText.size() != nsig) problem = QStringLiteral("announces %1 signals but names %2").arg(nsig).arg(signalText.size());
        else
            for (int k = 1; k <= nsig; ++k)
                if (!signalText.contains(k)) problem = QStringLiteral("does not name signal %1").arg(k);
    }

    // the gases the method selects (else the one set at the start), in order of use (a gas may come again)
    QVector<int> gasesUsed() const { 
        static const QRegularExpression select(QStringLiteral(R"(\bselect\s+gas\s*:?\s*(\d)\b)"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression start(QStringLiteral(R"(\bgas\s*:?\s*(\d)\b)"), QRegularExpression::CaseInsensitiveOption);
        QVector<int> used;
        if (const auto m = start.match(first.value(QStringLiteral("controls"))); m.hasMatch()) used << m.captured(1).toInt();
        // steps that only prepare the run: a gas selected after them still replaces the one in Controls
        static const QRegularExpression prepares(QStringLiteral(R"(^(data storage\s*:?\s*off|mass flow|sampling|select gas)\b)"), QRegularExpression::CaseInsensitiveOption);
        bool started = false;
        for (const QString &s : method) {
            if (const auto m = select.match(s); m.hasMatch()) {
                if (!started) used.clear();
                used << m.captured(1).toInt();
            }
            if (!prepares.match(s).hasMatch()) started = true;
        }
        return used;
    }
};

// the columns a reader uses, from the header's signals; an empty string, or why the file cannot be read
struct Columns {
    QVector<Signal> sig;
    int cols = 0, iTemp = -1, iMass = -1, iHeat = -1;
    QStringList unknownUnits;
    double timeScale = 1, massScale = 1, hfScale = 1;
    bool kelvin = false, fahrenheit = false;
};

QString columnsOf(const Header &h, const QString &name, Columns *out) {
    auto damaged = [&](const QString &what) { return QStringLiteral("%1 is damaged or has an unknown layout: %2.").arg(name, what); };
    Columns &o = *out;
    const int cols = o.cols = h.nsig;
    QVector<Signal> &sig = o.sig;
    for (int k = 1; k <= cols; ++k) sig << signalOf(h.signalText[k]);
    auto column = [&](std::initializer_list<const char *> names) {
        for (const char *n : names)
            for (int c = 0; c < cols; ++c)
                if (sig[c].name == QLatin1String(n)) return c;
        return -1;
    };
    // two weights (mg and %) or two heat flows (mW and W/g): the first listed, unless only a later one has a unit we know
    const int iTemp = o.iTemp = column({"sample temperature", "temperature"});
    int &iMass = o.iMass, &iHeat = o.iHeat;
    auto heatScale = [](const QString &u) {
        return u == QStringLiteral("mW") || u == QStringLiteral("W/g") ? 1.0 : u == QStringLiteral("W") ? 1e3 : u == QStringLiteral("uW") ? 1e-3 : 0.0;
    };
    QStringList &unknownUnits = o.unknownUnits;
    for (int c = 0; c < cols; ++c) {
        if (sig[c].name == QStringLiteral("weight")) {
            if (toMg(sig[c].unit) == 0 && sig[c].unit != QStringLiteral("%")) unknownUnits << sig[c].text;
            else if (iMass < 0) iMass = c;
        } else if (sig[c].name == QStringLiteral("heat flow")) {
            if (heatScale(sig[c].unit) == 0) unknownUnits << sig[c].text;
            else if (iHeat < 0) iHeat = c;
        }
    }
    if (sig[0].name != QStringLiteral("time")) return damaged(QStringLiteral("its first signal is \"%1\", not the time").arg(sig[0].text.left(40)));
    const QString tu = sig[0].unit;
    o.timeScale = tu == QStringLiteral("min") ? 60 : tu == QStringLiteral("s") || tu == QStringLiteral("sec") ? 1 : tu == QStringLiteral("h") || tu == QStringLiteral("hr") ? 3600 : 0;
    if (o.timeScale == 0) return QStringLiteral("The unit of \"%1\" in %2 is not known.").arg(sig[0].text.left(40), name);
    if (iTemp < 0) return QStringLiteral("%1 has no temperature signal.").arg(name);
    const QString Tu = sig[iTemp].unit;
    const bool celsius = Tu == QStringLiteral("°C");
    o.kelvin = Tu == QStringLiteral("K") || Tu == QStringLiteral("°K"), o.fahrenheit = Tu == QStringLiteral("°F");
    if (!celsius && !o.kelvin && !o.fahrenheit) return QStringLiteral("The unit of \"%1\" in %2 is not known.").arg(sig[iTemp].text.left(40), name);
    if (iMass < 0 && iHeat < 0)
        return unknownUnits.isEmpty() ? QStringLiteral("%1 has no weight and no heat flow signal.").arg(name)
                                      : QStringLiteral("The unit of \"%1\" in %2 is not known.").arg(unknownUnits.first().left(40), name);
    o.massScale = iMass >= 0 && sig[iMass].unit != QStringLiteral("%") ? toMg(sig[iMass].unit) : 1;
    o.hfScale = iHeat >= 0 ? heatScale(sig[iHeat].unit) : 1;
    return {};
}

// what the header states, after the rows are read: names, sample mass, exotherm, purge gas, segments
void finish(const Header &h, const Columns &o, int markers, const QVector<int> &gasesMarked, const QString &name, const QString &format, Run *run) {
    const QVector<Signal> &sig = o.sig;
    const int iMass = o.iMass, iHeat = o.iHeat;
    const QStringList &unknownUnits = o.unknownUnits;
    run->name = name;
    run->format = format;
    run->massPercent = iMass >= 0 && sig[iMass].unit == QStringLiteral("%");
    run->heatFlowPerGram = iHeat >= 0 && sig[iHeat].unit == QStringLiteral("W/g");
    run->sample = h.first.value(QStringLiteral("sample"));
    run->instrument = h.first.value(QStringLiteral("instrument"));
    run->method = h.method.isEmpty() ? h.first.value(QStringLiteral("method")) : h.method.join(QStringLiteral("; "));
    run->measured = (h.first.value(QStringLiteral("date")) + u' ' + h.first.value(QStringLiteral("time"))).trimmed();
    for (const QString &s : unknownUnits) run->notes << QStringLiteral("The unit of \"%1\" is not known; left out.").arg(s);
    if (markers > 0) run->notes << QStringLiteral("%1 rows that mark an event, not a measured point, left out.").arg(markers);

    static const QRegularExpression size(QStringLiteral(R"(^([0-9]+(?:[.,][0-9]+)?)\s*(\S+)$)"));
    if (const auto m = size.match(h.first.value(QStringLiteral("size"))); m.hasMatch()) {
        const double x = m.captured(1).replace(u',', u'.').toDouble() * toMg(signalOf(QStringLiteral("size (%1)").arg(m.captured(2))).unit);
        if (x > 0) run->sampleMass = x;
    }
    if (iMass >= 0 && !run->massPercent) {
        const double m0 = run->mass.first();
        if (!(run->sampleMass > 0)) {
            if (m0 > 0) {
                run->sampleMass = m0;
                run->notes << QStringLiteral("Sample mass not in the header; the first weight (%1 mg) used.").arg(m0, 0, 'f', 3);
            }
        } else if (std::abs(m0 - run->sampleMass) > kSizeTolerance * run->sampleMass) {
            run->notes << QStringLiteral("The header gives a sample mass of %1 mg, the first weight is %2 mg.").arg(run->sampleMass, 0, 'f', 3).arg(m0, 0, 'f', 3);
        }
    }
    // the only convention seen is "Exotherm Up"; whether "Down" turns the stored numbers or only the plot is not known
    if (iHeat >= 0) {
        const QString exo = h.first.value(QStringLiteral("exotherm")).toLower();
        if (exo == QStringLiteral("up")) run->exoUp = Stated::Yes;
        else if (!exo.isEmpty()) run->notes << QStringLiteral("The header says \"Exotherm %1\"; whether the stored heat flow follows it has not been checked.").arg(exo);
    }

    // the purge gas, only as the header names it, and the atmosphere only when it is the same for the whole run
    QStringList gases;
    QSet<Atmosphere> kinds;
    QVector<int> used;   // each gas once
    for (const int g : h.gasesUsed() + gasesMarked)   // a gas selected only in the data counts too
        if (!used.contains(g)) used << g;
    for (const int g : used) {
        const QString text = h.gas.value(g);
        const QString label = text.isEmpty() ? QStringLiteral("gas %1 (not named)").arg(g) : text;
        if (!gases.contains(label)) gases << label;   // gas 1 and gas 2 both "Nitrogen": once
        kinds.insert(atmosphereFromName(text));
    }
    run->purgeGas = gases.join(QStringLiteral(" and "));
    if (kinds.size() > 1) run->notes << QStringLiteral("The run uses more than one purge gas (%1); enter the atmosphere of each segment.").arg(run->purgeGas);
    detectSegments(run);
    if (kinds.size() == 1)
        for (Segment &s : run->segments) s.atmosphere = *kinds.begin();
}

}  // namespace

bool isTaQSeries(const QByteArray &bytes) {
    const bool wide = hasUtf16Mark(bytes);
    if (!wide && !bytes.startsWith("CLOSED")) return false;
    const qsizetype end = wide ? headerEnd(bytes) : -1;
    const qsizetype n = end >= 0 ? end : std::min<qsizetype>(bytes.size(), kMaxHeaderBytes);
    const QString head = wide ? utf16(bytes.constData() + 2, n - 2) : QString::fromLatin1(bytes.constData(), n);
    static const QRegularExpression start(QStringLiteral(R"(^[A-Z]+[ \t]*\r?\nVERSION[ \t]+\S)"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression text(QStringLiteral(R"(^StartOfData)"),
                                         QRegularExpression::CaseInsensitiveOption | QRegularExpression::MultilineOption);
    return start.match(head).hasMatch() && !text.match(head).hasMatch();
}

bool readTaQSeries(const QByteArray &bytes, const QString &name, Run *run, QString *error) {
    *run = Run{};
    auto fail = [&](const QString &why) {
        *run = Run{};
        if (error) *error = why;
        return false;
    };
    auto damaged = [&](const QString &what) {
        return fail(QStringLiteral("%1 is damaged or has an unknown layout: %2.").arg(name, what));
    };
    if (!isTaQSeries(bytes)) return fail(QStringLiteral("%1 is not a TA Instruments Q series data file.").arg(name));
    const bool wide = hasUtf16Mark(bytes);
    const qsizetype end = wide ? headerEnd(bytes) : -1;
    const qsizetype headBytes = end >= 0 ? end : std::min<qsizetype>(bytes.size(), kMaxHeaderBytes);
    const QStringList lines = (wide ? utf16(bytes.constData() + 2, headBytes - 2) : QString::fromLatin1(bytes.constData(), headBytes)).split(lineEnd());

    const QString version = lines[1].trimmed().mid(7).trimmed();
    if (!wide) return fail(QStringLiteral("%1 is a TA Instruments data file of a kind that cannot be read (its header is not UTF-16).").arg(name));
    if (version != QStringLiteral("2.0"))
        return fail(QStringLiteral("%1 is a TA Instruments data file of a version that cannot be read (%2; only 2.0 is known).").arg(name, version.left(20)));
    if (lines[0].trimmed() != QStringLiteral("CLOSED"))
        return fail(QStringLiteral("%1 was not closed by the instrument software (its state is \"%2\"), so the run may be incomplete.").arg(name, lines[0].trimmed().left(20)));
    if (end < 0) return fail(QStringLiteral("%1 is incomplete: it ends inside the header.").arg(name));

    const Header h(lines);
    if (!h.problem.isEmpty()) return damaged(QStringLiteral("the header %1").arg(h.problem));

    Columns o;
    if (const QString why = columnsOf(h, name, &o); !why.isEmpty()) return fail(why);
    const int cols = o.cols, iTemp = o.iTemp, iMass = o.iMass, iHeat = o.iHeat;
    const bool kelvin = o.kelvin, fahrenheit = o.fahrenheit;
    const double timeScale = o.timeScale;

    // the data: one byte with the number of columns, then the rows
    const char *data = bytes.constData();
    const qsizetype dataStart = end + 2;
    if (dataStart >= bytes.size()) return fail(QStringLiteral("%1 is incomplete: it holds no data after the header.").arg(name));
    if (const int stored = quint8(data[dataStart]); stored != cols)
        return damaged(QStringLiteral("the header lists %1 signals, the data have %2").arg(cols).arg(stored));
    const qsizetype rowBytes = qsizetype(cols) * 4, rowStart = dataStart + 1, rowCount = (bytes.size() - rowStart) / rowBytes;
    const double massScale = o.massScale, hfScale = o.hfScale;
    auto badRow = [&](qsizetype r, const QString &what) { return damaged(QStringLiteral("row %1").arg(r + 1) + what); };
    bool ended = false;
    qsizetype after = 0;
    int markers = 0;
    QVector<int> gasesMarked;
    double previous = 0;
    for (qsizetype r = 0; r < rowCount && !ended; ++r) {
        const char *p = data + rowStart + r * rowBytes;
        const double t = f32(p);
        bool finite = true, restZero = true;
        for (int c = 0; c < cols; ++c) {
            const float v = f32(p + 4 * c);
            finite = finite && std::isfinite(v);
            if (c >= 2 && v != 0) restZero = false;
        }
        if (!finite) return badRow(r, QStringLiteral(" holds a value that is not a number"));
        if (t < 0) {   // not a measured point: a marker (gas switched, storage off, end of the data)
            if (t != std::floor(t) || !restZero) return badRow(r, QStringLiteral(" has a negative time"));
            const double value = f32(p + 4);
            ended = t == kEndMarker;
            if (ended && value != kStepRecordBytes) return badRow(r, QStringLiteral(" ends the data in an unknown way"));
            if (t == kGasMarker && value >= 1 && value <= 9 && !gasesMarked.contains(int(value))) gasesMarked << int(value);
            after = rowStart + (r + 1) * rowBytes;
            if (!ended) ++markers;
            continue;
        }
        if (t < previous) return badRow(r, QStringLiteral(" goes back in time"));
        previous = t;
        const double raw = f32(p + 4 * iTemp);
        const double T = kelvin ? raw - 273.15 : fahrenheit ? (raw - 32) / 1.8 : raw;
        if (T < -273.15 || T > 3000) return badRow(r, QStringLiteral(" has an impossible temperature"));
        run->time << t * timeScale;
        run->temp << T;
        if (iMass >= 0) run->mass << f32(p + 4 * iMass) * massScale;
        if (iHeat >= 0) run->heatFlow << f32(p + 4 * iHeat) * hfScale;
    }
    if (!ended) return fail(QStringLiteral("%1 is incomplete: the end of the data is missing.").arg(name));
    if ((bytes.size() - after) % kStepRecordBytes != 0)
        return fail(QStringLiteral("%1 is incomplete or damaged: the list of method steps after the data has the wrong length.").arg(name));
    // an end row inside the data would leave measured rows here: the steps start at 1 and end in order (0: no time)
    quint32 lastTime = 0;
    for (qsizetype p = after; p < bytes.size(); p += kStepRecordBytes) {
        const quint32 time = qFromLittleEndian<quint32>(data + p + 16);
        if ((p == after && quint8(data[p]) != 1) || (time != 0 && time < lastTime))
            return damaged(QStringLiteral("the data end before the list of method steps begins"));
        if (time != 0) lastTime = time;
    }
    if (run->size() < 5) return fail(QStringLiteral("%1 holds fewer than five measured points.").arg(name));

    finish(h, o, markers, gasesMarked, name, QStringLiteral("TA Instruments Q series"), run);
    return true;
}

namespace {
bool isStartOfData(const QString &line) { return line.trimmed().compare(QLatin1String("StartOfData"), Qt::CaseInsensitive) == 0; }
}  // namespace

bool isTaQText(const QString &text) {
    static const QRegularExpression start(QStringLiteral(R"(^\x{feff}?[A-Z]+[ \t]*(\r\n|\r|\n)VERSION[ \t]+\S)"), QRegularExpression::CaseInsensitiveOption);
    const QString head = text.left(kMaxHeaderBytes);
    if (!start.match(head).hasMatch()) return false;
    const QStringList l = head.split(lineEnd());
    return std::any_of(l.begin(), l.end(), isStartOfData);
}

bool readTaQText(const QString &text, const QString &name, Run *run, QString *error) {
    *run = Run{};
    auto fail = [&](const QString &why) {
        *run = Run{};
        if (error) *error = why;
        return false;
    };
    auto damaged = [&](const QString &what) {
        return fail(QStringLiteral("%1 is damaged or has an unknown layout: %2.").arg(name, what));
    };
    if (!isTaQText(text)) return fail(QStringLiteral("%1 is not a TA Instruments Q series text export.").arg(name));
    const QStringList all = text.split(lineEnd());
    int startRow = -1;
    for (int i = 0; i < all.size() && startRow < 0; ++i)
        if (isStartOfData(all[i])) startRow = i;
    const QStringList lines = all.mid(0, startRow);
    QString state = lines[0].trimmed();
    if (state.startsWith(QChar(0xfeff))) state.remove(0, 1);
    const QString version = lines[1].trimmed().mid(7).trimmed();
    if (version != QStringLiteral("2.0"))
        return fail(QStringLiteral("%1 is a TA Instruments text export of a version that cannot be read (%2; only 2.0 is known).").arg(name, version.left(20)));
    if (state.compare(QStringLiteral("CLOSED"), Qt::CaseInsensitive) != 0)
        return fail(QStringLiteral("%1 was not closed by the instrument software (its state is \"%2\"), so the run may be incomplete.").arg(name, state.left(20)));

    const Header h(lines);
    if (!h.problem.isEmpty()) return damaged(QStringLiteral("the header %1").arg(h.problem));
    Columns o;
    if (const QString why = columnsOf(h, name, &o); !why.isEmpty()) return fail(why);

    int markers = 0;
    QVector<int> gasesMarked;
    double previous = 0;
    for (int i = startRow + 1; i < all.size(); ++i) {
        const QString line = all[i].trimmed();
        if (line.isEmpty()) continue;
        // one value per tab (an empty cell is an error, not skipped); spaces only when the line has no tab
        const QStringList cells = line.contains(u'\t') ? line.split(u'\t') : line.split(QRegularExpression(QStringLiteral("[ ]+")));
        auto bad = [&](const QString &what) { return damaged(QStringLiteral("line %1%2").arg(i + 1).arg(what)); };
        if (cells.size() != o.cols) return bad(QStringLiteral(" has %1 values, the header lists %2 signals").arg(cells.size()).arg(o.cols));
        QVector<double> v(o.cols);
        bool restZero = true;
        for (int c = 0; c < o.cols; ++c) {
            bool ok = false;
            v[c] = cells[c].trimmed().toDouble(&ok);
            if (!ok || !std::isfinite(v[c])) return bad(QStringLiteral(" holds a value that is not a number"));
            if (c >= 2 && v[c] != 0) restZero = false;
        }
        const double t = v[0];
        if (t < 0) {   // an event, not a measured point
            if (t != std::floor(t) || !restZero) return bad(QStringLiteral(" has a negative time"));
            if (t == kGasMarker && v[1] >= 1 && v[1] <= 9 && !gasesMarked.contains(int(v[1]))) gasesMarked << int(v[1]);
            ++markers;
            continue;
        }
        if (t < previous) return bad(QStringLiteral(" goes back in time"));
        previous = t;
        const double T = o.kelvin ? v[o.iTemp] - 273.15 : o.fahrenheit ? (v[o.iTemp] - 32) / 1.8 : v[o.iTemp];
        if (T < -273.15 || T > 3000) return bad(QStringLiteral(" has an impossible temperature"));
        if (!std::isfinite(t * o.timeScale) || (o.iMass >= 0 && !std::isfinite(v[o.iMass] * o.massScale)) ||
            (o.iHeat >= 0 && !std::isfinite(v[o.iHeat] * o.hfScale)))
            return bad(QStringLiteral(" holds a value out of range"));
        run->time << t * o.timeScale;
        run->temp << T;
        if (o.iMass >= 0) run->mass << v[o.iMass] * o.massScale;
        if (o.iHeat >= 0) run->heatFlow << v[o.iHeat] * o.hfScale;
    }
    if (run->size() < 5) return fail(QStringLiteral("%1 holds fewer than five measured points.").arg(name));
    finish(h, o, markers, gasesMarked, name, QStringLiteral("TA Instruments Q series text export"), run);
    return true;
}

}  // namespace thermal
