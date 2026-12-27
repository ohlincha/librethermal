#pragma once
// The user's reference runs, kept between sessions and saved with a run. The runs themselves are kept, not the places of
// their files: a file that is moved or changed later alters nothing.
#include "core/compose.h"

namespace thermal {

struct SavedComposition { QVector<Reference> refs; ComposeSettings settings; };

QString defaultReferenceFile();                 // in the user's data folder
bool saveReferences(const QString &file, const QVector<Reference> &refs, QString *error);
// No file yet: an empty list. A file that cannot be read is an error, so that it is not overwritten.
bool loadReferences(const QString &file, QVector<Reference> *refs, QString *error);
bool sameReference(const Reference &a, const Reference &b);   // name, content and data

// Of several runs of one material: the same gas as the sample first, then the closest heating rate (within 2 % counts as
// the same), then the one added last. The numbers of the entries used, in the order of the list.
QVector<int> closestReferences(const QVector<Reference> &refs, const Run &sample);
QVector<Reference> pick(const QVector<Reference> &refs, const QVector<int> &which);

// into and out of our own run file; without references nothing is added
QByteArray withComposition(const QByteArray &runJson, const SavedComposition &c);
bool readComposition(const QString &runFile, SavedComposition *c);

}  // namespace thermal
