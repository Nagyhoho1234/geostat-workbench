#pragma once
#include "ProgramSchema.h"
#include <QVariantMap>
#include <QString>
#include <optional>

// Writes values (keyed by ParameterField::name, plus RepeatGroup/CountedList
// keys holding QVariantList) to a GSLIB .par file at outPath, walking
// schema.sequence in order. Each Line entry writes one physical line, its
// fields' formatted values followed by a "-label1,label2,..." comment; each
// CountedList entry writes its list's values as one line; each RepeatGroup
// entry writes its item list, once per item, recursively expanding that
// item's own itemSequence (or the flat itemLines shorthand — see
// effectiveItemSequence in ProgramSchema.h) against the item's own QVariantMap.
// Matches the classic GSLIB .par convention: a title line ("Parameters for "
// + schema.title, or values["_title"] if present — see readParFile), a line
// starting with "START" (required — GSLIB executables scan for a line whose
// first 4 characters are "STAR" and ignore everything before it), then the
// sequence-driven body described above.
//
// writeComments (default true, preserving existing behavior for every
// existing call site) controls whether each written Line/CountedList entry
// gets its trailing "    -label1,label2,..." comment. Safe to turn off:
// readParFile's tokenizer only reads as many tokens as the schema expects
// off each line (entry.lineFields.size() for Line, entry.countField's value
// for CountedList) and never looks past them, so a file written with
// writeComments=false round-trips identically either way.
bool writeParFile(const ProgramSchema &schema, const QVariantMap &values,
                   const QString &outPath, QString *errorOut = nullptr,
                   bool writeComments = true);

// Reads a GSLIB .par file: captures everything before the first line whose
// first 4 characters are "STAR" (matching real GSLIB executables' own
// parsing convention) as the file's original title text, stored under the
// reserved "_title" key in the returned QVariantMap (see writeParFile),
// then walks schema.sequence the same way writeParFile does, reading one
// physical line per Line/CountedList entry and, for each RepeatGroup entry,
// repeating its itemSequence/itemLines body countField's-worth of times and
// collecting the results into a QVariantList of per-item QVariantMaps.
// Returns std::nullopt and sets *errorOut if the file is missing, has no
// "START" line, or runs out of lines/tokens before the schema expects.
std::optional<QVariantMap> readParFile(const ProgramSchema &schema, const QString &path,
                                        QString *errorOut = nullptr);
