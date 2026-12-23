#pragma once
// The cells of an old Excel workbook (.xls, BIFF8 in an OLE compound file): numbers and texts of its worksheets, nothing
// else (no formats, dates, charts or formulas; of a formula the stored result). Every offset, length and chain is checked.
#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVector>

namespace thermal {

struct XlsCell {
    bool isNumber = false;
    double number = 0;
    QString text;
};

struct XlsSheet {
    QString name;
    bool from1904 = false;       // dates are days since 1904-01-01 instead of 1899-12-30
    int rows = 0, columns = 0;   // up to the last cell that holds something
    QHash<quint32, XlsCell> cells;

    const XlsCell *cell(int row, int column) const;   // nullptr when empty
    QString text(int row, int column) const;          // trimmed; empty when the cell is empty or a number
};

// An OLE compound file, or a bare worksheet of an older Excel.
bool isXls(const QByteArray &bytes);

// On failure why is the end of a sentence that begins with the name of the file ("is encrypted ...").
bool readXls(const QByteArray &bytes, QVector<XlsSheet> *sheets, QString *why);

}  // namespace thermal
