#include "core/xls.h"

#include <QSet>
#include <QtEndian>
#include <cmath>
#include <cstring>

namespace thermal {

namespace {

const QByteArray kOleMagic = QByteArray::fromHex("d0cf11e0a1b11ae1");
constexpr int kOleHeader = 512, kDirEntry = 128, kHeaderFats = 109;
constexpr quint32 kLastSector = 0xfffffffa;   // larger numbers mark the end of a chain, a free sector and the like
constexpr quint32 kNoEntry = 0xffffffff;
constexpr int kMaxSheets = 1000;
constexpr qsizetype kMaxCells = 5000000;      // of all sheets together
constexpr quint16 kBiff8 = 0x0600;

enum Record : quint16 {
    RecFormula = 0x0006, RecEof = 0x000a, RecDateMode = 0x0022, RecFilePass = 0x002f, RecContinue = 0x003c, RecBoundSheet = 0x0085, RecMulRk = 0x00bd,
    RecSst = 0x00fc, RecLabelSst = 0x00fd, RecNumber = 0x0203, RecLabel = 0x0204, RecString = 0x0207, RecRk = 0x027e, RecBof = 0x0809
};

struct Bad {   // thrown inside this file only
    QString why;
};

[[noreturn]] void damaged(const char *what) { throw Bad{QStringLiteral("is a damaged Excel workbook: %1.").arg(QLatin1String(what))}; }
[[noreturn]] void incomplete() { throw Bad{QStringLiteral("is an incomplete Excel workbook: a part of the file is missing.")}; }
[[noreturn]] void encrypted() { throw Bad{QStringLiteral("is an encrypted Excel workbook; save it without a password.")}; }
[[noreturn]] void older() { throw Bad{QStringLiteral("is an Excel workbook of an older version than Excel 97, which cannot be read; save it as text (.csv).")}; }

double f64(const char *p) {
    const quint64 u = qFromLittleEndian<quint64>(p);
    double v;
    std::memcpy(&v, &u, sizeof v);
    return v;
}

// a number in 30 bits: an integer or the upper half of a float64, either one possibly times 100
double rkNumber(quint32 rk) {
    double v;
    if (rk & 2) {
        v = qint32(rk) >> 2;
    } else {
        const quint64 u = quint64(rk & 0xfffffffcu) << 32;
        std::memcpy(&v, &u, sizeof v);
    }
    return rk & 1 ? v / 100 : v;
}

// ---- the compound file: sectors chained by a table

class Ole {
public:
    explicit Ole(const QByteArray &b) : b_(b) {
        if (b.size() < kOleHeader) incomplete();
        const int major = u16(26), shift = u16(30);
        if (u16(28) != 0xfffe || !((major == 3 && shift == 9) || (major == 4 && shift == 12))) damaged("its header is not valid");
        size_ = qsizetype(1) << shift;
        count_ = quint32(std::max<qsizetype>(0, b.size() / size_ - 1));
        const quint32 fats = u32(44);
        if (fats > count_) incomplete();
        QVector<quint32> where;
        for (int i = 0; i < kHeaderFats && quint32(where.size()) < fats; ++i) where << u32(76 + 4 * i);
        QSet<quint32> seen;
        for (quint32 s = u32(68); quint32(where.size()) < fats;) {   // the list goes on in sectors of its own
            const qsizetype p = sector(s, &seen);
            for (qsizetype i = 0; i < size_ / 4 - 1 && quint32(where.size()) < fats; ++i) where << u32(p + 4 * i);
            s = u32(p + size_ - 4);
        }
        seen.clear();
        table_.reserve(where.size() * (size_ / 4));
        for (quint32 s : where) {
            const qsizetype p = sector(s, &seen);
            for (qsizetype i = 0; i < size_ / 4; ++i) table_ << u32(p + 4 * i);
        }
    }

    // the stream with the workbook
    QByteArray workbook() const {
        const QByteArray dir = chain(u32(48), -1);
        const quint32 entries = quint32(dir.size() / kDirEntry);
        if (entries == 0) damaged("it has no directory");
        auto at = [&](quint32 e, int offset) { return qFromLittleEndian<quint32>(dir.constData() + qsizetype(e) * kDirEntry + offset); };
        // only what lies at the top: an embedded object may hold a workbook of its own
        QVector<quint32> todo{at(0, 76)};
        QSet<quint32> seen;
        qint64 book = -1;
        bool old = false;
        while (!todo.isEmpty()) {
            const quint32 e = todo.takeLast();
            if (e == kNoEntry) continue;
            if (e >= entries || seen.contains(e)) damaged("its directory is not valid");
            seen.insert(e);
            todo << at(e, 68) << at(e, 72);
            const char *p = dir.constData() + qsizetype(e) * kDirEntry;
            const int bytes = qFromLittleEndian<quint16>(p + 64);
            if (bytes < 2 || bytes > 64) damaged("its directory is not valid");
            QString name;
            for (int i = 0; i + 2 < bytes; i += 2) name += QChar(qFromLittleEndian<quint16>(p + i));
            name = name.toLower();
            if (name == QStringLiteral("encryptedpackage")) encrypted();
            if (p[66] != 2) continue;   // not a stream
            if (name == QStringLiteral("workbook")) book = e;
            if (name == QStringLiteral("book")) old = true;
        }
        if (book < 0 && old) older();
        if (book < 0) throw Bad{QStringLiteral("is not an Excel workbook.")};
        const quint32 bytes = at(quint32(book), 120);
        if (qint64(bytes) > b_.size()) incomplete();
        // a stream below 4096 bytes is stored in another way; a workbook that small holds no measurement
        if (bytes < u32(56)) throw Bad{QStringLiteral("is an Excel workbook without a measurement.")};
        return chain(at(quint32(book), 116), bytes);
    }

private:
    quint16 u16(qsizetype p) const { return qFromLittleEndian<quint16>(b_.constData() + p); }
    quint32 u32(qsizetype p) const { return qFromLittleEndian<quint32>(b_.constData() + p); }

    // the place of a sector; each may be used once in a chain
    qsizetype sector(quint32 s, QSet<quint32> *seen) const {
        if (s >= kLastSector) damaged("a chain of sectors ends too early");
        if (s >= count_) incomplete();
        if (seen->contains(s)) damaged("a chain of sectors runs in a loop");
        seen->insert(s);
        return (qsizetype(s) + 1) * size_;
    }

    QByteArray chain(quint32 s, qint64 bytes) const {   // bytes < 0: to the end of the chain
        QByteArray out;
        QSet<quint32> seen;
        while (bytes < 0 ? s < kLastSector : out.size() < bytes) {
            const qsizetype p = sector(s, &seen);
            out.append(b_.constData() + p, size_);
            if (s >= quint32(table_.size())) damaged("a sector is missing in the table");
            s = table_[s];
        }
        if (bytes >= 0) out.truncate(bytes);
        return out;
    }

    const QByteArray &b_;
    qsizetype size_ = 512;
    quint32 count_ = 0;   // sectors in the file
    QVector<quint32> table_;
};

// ---- the records of the workbook

struct Rec {
    quint16 type = 0;
    const char *p = nullptr;
    int size = 0;

    void need(int n) const {
        if (n > size) damaged("a record is too short");
    }
    quint16 u16(int o) const { return need(o + 2), qFromLittleEndian<quint16>(p + o); }
    quint32 u32(int o) const { return need(o + 4), qFromLittleEndian<quint32>(p + o); }
    double number(int o) const { return need(o + 8), f64(p + o); }
};

struct Records {
    const QByteArray &b;
    qsizetype pos = 0;

    Rec next() {
        if (pos < 0 || pos + 4 > b.size()) damaged("a sheet has no end");
        Rec r{qFromLittleEndian<quint16>(b.constData() + pos), b.constData() + pos + 4, qFromLittleEndian<quint16>(b.constData() + pos + 2)};
        if (pos + 4 + r.size > b.size()) damaged("a record goes beyond the end");
        pos += 4 + r.size;
        return r;
    }
    bool continues() const { return pos + 4 <= b.size() && qFromLittleEndian<quint16>(b.constData() + pos) == RecContinue; }
};

// Bytes of a record and the ones that continue it. A text that is cut there repeats its byte of flags.
class Joined {
public:
    Joined(const Rec &first, Records *more) : r_(first), more_(more) {}

    quint8 u8() { return quint8(*bytes(1)); }
    quint16 u16() { return qFromLittleEndian<quint16>(bytes(2)); }
    quint32 u32() { return qFromLittleEndian<quint32>(bytes(4)); }
    void skip(quint32 n) {
        while (n > 0) {
            if (at_ == r_.size) advance();
            const quint32 k = std::min(n, quint32(r_.size - at_));
            at_ += int(k), n -= k;
        }
    }
    QString text(quint32 length) {   // flags, then characters of one or two bytes
        const quint8 flags = u8();
        const quint32 runs = flags & 8 ? u16() : 0, extra = flags & 4 ? u32() : 0;
        bool wide = flags & 1;
        QString s;
        while (length > 0) {
            if (at_ == r_.size) advance(), wide = u8() & 1;
            const int each = wide ? 2 : 1;
            const quint32 k = std::min(length, quint32(r_.size - at_) / each);
            if (k == 0 && at_ < r_.size) damaged("a character is cut in two");
            for (quint32 i = 0; i < k; ++i, at_ += each) s += wide ? QChar(qFromLittleEndian<quint16>(r_.p + at_)) : QChar(quint8(r_.p[at_]));
            length -= k;
        }
        skip(runs * 4);
        skip(extra);
        return s;
    }

private:
    const char *bytes(int n) {
        if (at_ == r_.size) advance();
        r_.need(at_ + n);
        const char *p = r_.p + at_;
        at_ += n;
        return p;
    }
    void advance() {
        do {
            if (!more_ || !more_->continues()) damaged("a text goes beyond its record");
            r_ = more_->next();
            at_ = 0;
        } while (r_.size == 0);
    }

    Rec r_;
    Records *more_;
    int at_ = 0;
};

void checkVersion(const Rec &bof) {
    if ((bof.type & 0xff) == 0x09 && bof.type != RecBof) older();
    if (bof.type != RecBof) damaged("a sheet has no beginning");
    if (bof.u16(0) < kBiff8) older();
    if (bof.u16(0) > kBiff8) damaged("its version is not known");
}

struct SheetPlace {
    QString name;
    quint32 offset = 0;
};

XlsSheet readSheet(const QByteArray &b, const SheetPlace &place, const QVector<QString> &texts, qsizetype *total, qsizetype *walked) {
    XlsSheet s;
    s.name = place.name;
    Records in{b, qsizetype(place.offset)};
    const Rec bof = in.next();
    checkVersion(bof);
    if (bof.u16(2) != 0x0010) return s;   // a sheet of macros or a chart
    auto put = [&](int row, int column, const XlsCell &c) {
        if (column > 255) damaged("a cell has an impossible place");
        if (++*total > kMaxCells) throw Bad{QStringLiteral("is an Excel workbook with more cells than can be read.")};
        s.cells.insert(quint32(row) << 8 | quint32(column), c);
        s.rows = std::max(s.rows, row + 1), s.columns = std::max(s.columns, column + 1);
    };
    auto number = [](double v) { return XlsCell{true, v, {}}; };
    int depth = 1;             // a chart inside the sheet has records of its own
    qint64 waiting = -1;       // the cell of a formula whose text follows
    while (depth > 0) {
        const Rec r = in.next();
        *walked += 4 + r.size;
        if (*walked > b.size()) damaged("its sheets overlap");   // otherwise a small file could keep the program busy for long
        if (r.type == RecBof) ++depth;
        else if (r.type == RecEof) --depth;
        if (depth != 1) continue;
        switch (r.type) {
        case RecNumber: put(r.u16(0), r.u16(2), number(r.number(6))); break;
        case RecRk: put(r.u16(0), r.u16(2), number(rkNumber(r.u32(6)))); break;
        case RecMulRk: {
            const int first = r.u16(2), n = (r.size - 6) / 6;
            if (n < 1 || r.size != 6 + 6 * n || r.u16(r.size - 2) != first + n - 1) damaged("a row of numbers has an impossible length");
            for (int i = 0; i < n; ++i) put(r.u16(0), first + i, number(rkNumber(r.u32(6 + 6 * i))));
            break;
        }
        case RecLabelSst: {
            const quint32 i = r.u32(6);
            if (i >= quint32(texts.size())) damaged("a cell refers to a text that does not exist");
            put(r.u16(0), r.u16(2), {false, 0, texts[i]});
            break;
        }
        case RecLabel: {
            Joined t(r, &in);
            t.skip(6);
            const quint16 length = t.u16();
            put(r.u16(0), r.u16(2), {false, 0, t.text(length)});
            break;
        }
        case RecFormula:
            waiting = -1;
            r.need(14);
            if (r.u16(12) != 0xffff) put(r.u16(0), r.u16(2), number(r.number(6)));
            else if (r.p[6] == 0) waiting = qint64(r.u16(0)) << 16 | r.u16(2);
            break;   // a truth value, an error or nothing: left empty
        case RecString:
            if (waiting >= 0) {
                Joined t(r, &in);
                const quint16 length = t.u16();
                put(int(waiting >> 16), int(waiting & 0xffff), {false, 0, t.text(length)});
                waiting = -1;
            }
            break;
        default: break;
        }
    }
    return s;
}

}  // namespace

const XlsCell *XlsSheet::cell(int row, int column) const {
    const auto it = cells.constFind(quint32(row) << 8 | quint32(column));
    return it == cells.constEnd() ? nullptr : &*it;
}

QString XlsSheet::text(int row, int column) const {
    const XlsCell *c = cell(row, column);
    return c && !c->isNumber ? c->text.trimmed() : QString();
}

bool isXls(const QByteArray &b) {
    if (b.startsWith(kOleMagic)) return true;
    // before Excel 5 the records were not in a container: a beginning (09, version 0, 2, 4 or 8) of 4 to 16 bytes
    if (b.size() < 8 || b[0] != 0x09 || (b[1] != 0 && b[1] != 2 && b[1] != 4 && b[1] != 8)) return false;
    return b[2] >= 4 && b[2] <= 16 && b[2] != 9 && b[2] != 10 && b[2] != 13 && b[3] == 0;
}

bool readXls(const QByteArray &bytes, QVector<XlsSheet> *sheets, QString *why) {
    sheets->clear();
    try {
        if (!isXls(bytes)) throw Bad{QStringLiteral("is not an Excel workbook.")};
        if (!bytes.startsWith(kOleMagic)) older();
        const QByteArray book = Ole(bytes).workbook();
        Records in{book};
        checkVersion(in.next());
        QVector<SheetPlace> places;
        QSet<quint32> offsets;
        QVector<QString> texts;
        bool from1904 = false;
        for (;;) {
            const Rec r = in.next();
            if (r.type == RecEof) break;
            if (r.type == RecFilePass) encrypted();
            if (r.type == RecDateMode) from1904 = r.u16(0) == 1;
            if (r.type == RecBoundSheet) {
                SheetPlace s;
                s.offset = r.u32(0);
                const int kind = r.u16(4) >> 8;
                Joined t(r, nullptr);
                t.skip(6);
                const quint8 length = t.u8();
                s.name = t.text(length);
                if (offsets.contains(s.offset) || offsets.size() >= kMaxSheets) damaged("its list of sheets is not valid");
                offsets.insert(s.offset);
                if (kind == 0) places << s;
            } else if (r.type == RecSst) {
                Joined t(r, &in);
                t.skip(4);
                const quint32 n = t.u32();
                if (qint64(n) * 3 > book.size()) damaged("an impossible number of texts");
                texts.clear();
                for (quint32 i = 0; i < n; ++i) {
                    const quint16 length = t.u16();
                    texts << t.text(length);
                }
            }
        }
        qsizetype total = 0, walked = 0;
        for (const SheetPlace &p : places) {
            *sheets << readSheet(book, p, texts, &total, &walked);
            sheets->last().from1904 = from1904;
        }
        return true;
    } catch (const Bad &bad) {
        sheets->clear();
        if (why) *why = bad.why;
        return false;
    }
}

}  // namespace thermal
