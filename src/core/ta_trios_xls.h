#pragma once
// Excel exports (.xls) of a TGA run from TA Instruments TRIOS: a sheet with the parameters and one table per method step.
// The layout, and what is established or only inferred: docs/ta-trios.md.
#include "core/run.h"

namespace thermal {

// Any old Excel workbook is taken here (core/xls.h); one that is not such an export is refused with the reason.
bool readTaTriosXls(const QByteArray &bytes, const QString &name, Run *run, QString *error);

}  // namespace thermal
