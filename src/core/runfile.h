#pragma once
// Our own run file (.thermal.json): the data, the settings and the results, read back like a fresh measurement.
#include "core/analysis.h"

#include <QByteArray>

namespace thermal {

constexpr const char *kRunFileFormat = "librethermal-run";
constexpr int kRunFileVersion = 1;

QByteArray runToJson(const Run &run, const Settings &s, const Analysis &a);
// reads the data and settings (results are recomputed by the caller with analyse())
bool runFromJson(const QByteArray &json, Run *run, Settings *s, QString *error);

bool writeRunFile(const QString &path, const Run &run, const Settings &s, const Analysis &a, QString *error);
bool readRunFile(const QString &path, Run *run, Settings *s, QString *error);
bool isRunFile(const QString &path);   // by its content, not its name

}  // namespace thermal
