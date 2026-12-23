#pragma once
// TA Instruments TRIOS data files (.tri) of a TGA: nested chunks, a list of header texts, then float32 arrays per
// method step. Our own description, and what is established or only inferred: docs/ta-trios.md.
#include "core/run.h"

namespace thermal {

// The start of a TRIOS file, whatever its version.
bool isTaTrios(const QByteArray &bytes);

// Refuses (with a reason) a damaged or shortened file, another version, a file without weight, and an unknown layout.
bool readTaTrios(const QByteArray &bytes, const QString &name, Run *run, QString *error);

// The purge gas that a step of a TRIOS method leaves in force: empty when the step does not concern the gas, an empty name
// for one that is not named. A channel at 0 % of a blend does not count. Used for the Excel exports (core/ta_trios_xls.h).
QStringList triosGases(const QString &step);

}  // namespace thermal
