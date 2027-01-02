#pragma once
// TA Instruments "Thermal Advantage" data files of the Q series (.001, .002 ...): a UTF-16 header, then float32 rows
// with the columns the header lists. The layout, and what of it is established or inferred: docs/ta-q-series.md.
#include "core/run.h"

namespace thermal {

// By content, not by name. A text export of the same software (it has a StartOfData line) is not one of these.
bool isTaQSeries(const QByteArray &bytes);

// Returns false with one sentence saying why; the run is then empty.
bool readTaQSeries(const QByteArray &bytes, const QString &name, Run *run, QString *error);

// The text export of the same software (decoded text): the header as Key<tab>value lines, StartOfData, then one row
// of numbers per line, tab-separated, in the order Sig1 ... SigN; rows with a negative whole number as time and zeros
// after the second column mark events (-3 gas selected, -1 storage off) and are left out.
bool isTaQText(const QString &text);
bool readTaQText(const QString &text, const QString &name, Run *run, QString *error);

}  // namespace thermal
