#pragma once
// TA Instruments "Thermal Advantage" data files of the Q series (.001, .002 ...): a UTF-16 header, then float32 rows
// with the columns the header lists. The layout, and what of it is established or inferred: docs/ta-q-series.md.
#include "core/run.h"

namespace thermal {

// By content, not by name. A text export of the same software (it has a StartOfData line) is not one of these.
bool isTaQSeries(const QByteArray &bytes);

// Returns false with one sentence saying why; the run is then empty.
bool readTaQSeries(const QByteArray &bytes, const QString &name, Run *run, QString *error);

// The software's text export of such a file: the same header, a StartOfData line, then a row of numbers per line
// (marker rows included). Given as decoded text.
bool isTaQSeriesText(const QString &text);
bool readTaQSeriesText(const QString &text, const QString &name, Run *run, QString *error);

}  // namespace thermal
